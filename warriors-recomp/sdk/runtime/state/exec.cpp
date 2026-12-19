#include "state/exec.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "core/log.h"
#include "kernel/kernel.h"

namespace state {

extern "C" X86_HOST_API volatile uint32_t x86_safepoint_flag = 0;

struct HostWorkerStart {
    struct Gate {
        std::mutex mu;
        std::condition_variable cv;
        bool released = false;
        bool cancelled = false;
        bool exited = false;
    };
    std::shared_ptr<Gate> gate;
    std::string name;
    std::function<void(X86Context&)> fn;
};

namespace {

struct RestoreResumeState {
    std::mutex mu;
    std::condition_variable cv;
    bool active = false;
    uint32_t expected = 0;
    uint32_t acked = 0;
    uint32_t failed = 0;
    std::string error;
};
RestoreResumeState g_resume;

struct Barrier {
    std::mutex mu;
    std::condition_variable cv;
    std::atomic<bool> pause{false};
    std::atomic<bool> abort{false};
    uint64_t pause_epoch = 0;
    uint64_t abort_epoch = 0;
    uint64_t next_id = 1;
    uint32_t pending_starts = 0;  // guarded by mu
    std::vector<Participant*> parts;
};

Barrier g_b;

int64_t SteadyNs() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

void UpdateFastFlag() {
    uint32_t pending = (g_b.pause.load(std::memory_order_relaxed) || g_b.abort.load(std::memory_order_relaxed)) ? 1u : 0u;
    __atomic_store_n(&x86_safepoint_flag, pending, __ATOMIC_RELEASE);
}

void RegisterParticipant(ExecState& es, bool guest, const char* name, uint32_t thread_id) {
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        es.part = Participant{};
        es.part.exec = &es;
        es.part.is_guest = guest;
        es.part.active = true;
        es.part.parked = false;
        es.part.kind = ParkKind::None;
        es.part.name = name ? name : "thread";
        es.part.id = thread_id ? thread_id : 0;
        es.thread_id = thread_id;
        if (!thread_id) {
            es.part.id = g_b.next_id++;
            es.thread_id = uint32_t(es.part.id);
        }
        g_b.parts.push_back(&es.part);
    }
    g_b.cv.notify_all();
}

void UnregisterParticipant(ExecState& es) {
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        if (es.part.active) {
            es.part.active = false;
            es.part.parked = false;
            auto& v = g_b.parts;
            v.erase(std::remove(v.begin(), v.end(), &es.part), v.end());
            removed = true;
        }
    }
    if (removed) g_b.cv.notify_all();
}

void Park(ExecState& es, ParkKind kind, bool resumable) {
    if (g_b.abort.load(std::memory_order_acquire)) throw X86LoadAbort{};
    if (!g_b.pause.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(g_b.mu);
    if (g_b.abort.load(std::memory_order_relaxed)) {
        lock.unlock();
        throw X86LoadAbort{};
    }
    if (!g_b.pause.load(std::memory_order_relaxed)) return;
    es.park_kind = kind;
    es.park_resumable = resumable;
    if (es.part.active) {
        es.part.parked = true;
        es.part.kind = kind;
    }
    g_b.cv.notify_all();
    g_b.cv.wait(lock, [] { return !g_b.pause.load(std::memory_order_relaxed) || g_b.abort.load(std::memory_order_relaxed); });
    bool aborted = g_b.abort.load(std::memory_order_relaxed);
    if (es.part.active) {
        es.part.parked = false;
        es.part.kind = ParkKind::None;
    }
    es.park_kind = ParkKind::None;
    es.park_resumable = false;
    lock.unlock();
    g_b.cv.notify_all();
    if (aborted) throw X86LoadAbort{};
}

void Write32(uint8_t* base, uint32_t va, uint32_t v) { std::memcpy(base + va, &v, 4); }

void SanitizeCtx(X86Context& c) {
    c.host = nullptr;
    c.resume_pc = 0;
    constexpr size_t tail = offsetof(X86Context, resume_pc) + sizeof(c.resume_pc);
    if constexpr (tail < sizeof(X86Context)) std::memset(reinterpret_cast<uint8_t*>(&c) + tail, 0, sizeof(X86Context) - tail);
}

struct HostWaitRegistry {
    std::mutex mu;
    std::unordered_map<uint32_t, HostWaitReplayFn> handlers;
};

HostWaitRegistry& HostWaits() {
    static HostWaitRegistry r;
    return r;
}

void BeginHostWait(ExecState& es, X86Context& ctx, uint32_t id, int64_t timeout_ns) {
    HostWaitState& hw = es.host_wait;
    hw = HostWaitState{};
    hw.id = id;
    hw.entry_ctx = ctx;
    hw.entry_ctx.host = nullptr;
    hw.entry_ctx.pc = 0;
    hw.entry_ctx.resume_pc = 0;
    hw.return_pc = (kernel::g_base && ctx.esp) ? kernel::R32(ctx.esp) : 0;
    hw.deadline_ns = SteadyNs() + timeout_ns;  // timeout_ns already normalized to [0, kMaxHostWaitNs]
    hw.active = true;
}

void EndHostWait(ExecState& es) {
    es.host_wait.active = false;
    es.host_wait.id = 0;
    es.host_wait.return_pc = 0;
    es.host_wait.deadline_ns = 0;
}

}  // namespace

ExecState& EnsureExec(X86Context& ctx) {
    if (auto* es = static_cast<ExecState*>(ctx.host)) return *es;
    auto* es = new ExecState();
    es->ctx = &ctx;
    es->part.exec = es;
    ctx.host = es;
    return *es;
}

ExecState* FindExec(X86Context* ctx) { return ctx ? static_cast<ExecState*>(ctx->host) : nullptr; }

void DestroyExecIfUnregistered(X86Context& ctx) {
    auto* es = static_cast<ExecState*>(ctx.host);
    if (es && !es->part.active) {
        delete es;
        ctx.host = nullptr;
    }
}

bool KernelReplaySafe(uint32_t ordinal) {
    switch (ordinal) {
        case 233:  // NtWaitForSingleObject
        case 234:  // NtWaitForSingleObjectEx
        case 235:  // NtWaitForMultipleObjectsEx
        case 159:  // KeWaitForSingleObject
        case 158:  // KeWaitForMultipleObjects
        case 99:   // KeDelayExecutionThread (replays the remaining sleep from its original arguments)
        case 151:  // KeStallExecutionProcessor
        case 238:  // NtYieldExecution
            return true;
        case 277:  // RtlEnterCriticalSection (mutates lock count before waiting)
        case 278:  // RtlEnterCriticalSectionAndRegion
        case 230:  // NtSignalAndWaitForSingleObjectEx (signals before waiting)
        default:
            return false;
    }
}

namespace {
// Number of stack arguments of a replay-safe kernel export (used to bound the committed stack frame check).
uint32_t KernelReplayArgCount(uint32_t ordinal) {
    switch (ordinal) {
        case 233: return 3;  // NtWaitForSingleObject
        case 234: return 4;  // NtWaitForSingleObjectEx
        case 235: return 6;  // NtWaitForMultipleObjectsEx
        case 159: return 5;  // KeWaitForSingleObject
        case 158: return 8;  // KeWaitForMultipleObjects
        case 99: return 3;   // KeDelayExecutionThread
        case 151: return 1;  // KeStallExecutionProcessor
        case 238: return 0;  // NtYieldExecution
        default: return 0;
    }
}
}  // namespace

bool FastPending() {
    return g_b.pause.load(std::memory_order_acquire) || g_b.abort.load(std::memory_order_acquire);
}

uint32_t HostWorkerCount(const char* name) {
    std::lock_guard<std::mutex> lock(g_b.mu);
    uint32_t n = 0;
    for (Participant* p : g_b.parts) {
        if (!p->active || p->is_guest) continue;
        if (name && p->name != name) continue;
        n++;
    }
    return n;
}

bool NestedCallActive(X86Context* ctx) {
    auto* es = FindExec(ctx);
    return es && es->call_defer > 0;
}

bool RequestPause() {
    std::lock_guard<std::mutex> lock(g_b.mu);
    if (g_b.abort.load(std::memory_order_relaxed)) return false;
    if (g_b.pause.load(std::memory_order_relaxed)) return false;
    g_b.pause.store(true, std::memory_order_release);
    g_b.pause_epoch++;
    UpdateFastFlag();
    g_b.cv.notify_all();
    return true;
}

bool WaitQuiesced(uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lock(g_b.mu);
    if (!g_b.pause.load(std::memory_order_relaxed)) return false;
    auto all_parked = [] {
        if (g_b.pending_starts != 0) return false;
        for (Participant* p : g_b.parts)
            if (p->active && !p->parked) return false;
        return true;
    };
    if (!all_parked()) {
        if (!g_b.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), all_parked)) return false;
    }
    return true;
}

void ResumeFromPause() {
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        if (g_b.abort.load(std::memory_order_relaxed)) return;
        if (!g_b.pause.load(std::memory_order_relaxed)) return;
        g_b.pause.store(false, std::memory_order_release);
        UpdateFastFlag();
    }
    g_b.cv.notify_all();
}

void RequestAbort() {
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        if (!g_b.abort.load(std::memory_order_relaxed)) {
            g_b.abort.store(true, std::memory_order_release);
            g_b.abort_epoch++;
            UpdateFastFlag();
        }
    }
    g_b.cv.notify_all();
}

bool WaitUnwound(uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lock(g_b.mu);
    auto empty = [] { return g_b.parts.empty() && g_b.pending_starts == 0; };
    if (empty()) return true;
    return g_b.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), empty);
}

void FinishAbort() {
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        g_b.abort.store(false, std::memory_order_release);
        g_b.pause.store(false, std::memory_order_release);
        UpdateFastFlag();
    }
    g_b.cv.notify_all();
}

void SpawnPendingBegin() {
    std::lock_guard<std::mutex> lock(g_b.mu);
    g_b.pending_starts++;
}

void SpawnPendingEnd() {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(g_b.mu);
        if (g_b.pending_starts > 0) {
            g_b.pending_starts--;
            notify = g_b.pending_starts == 0;
        }
    }
    if (notify) g_b.cv.notify_all();
}

bool PauseRequested() { return g_b.pause.load(std::memory_order_acquire); }
bool AbortRequested() { return g_b.abort.load(std::memory_order_acquire); }
uint64_t PauseEpoch() {
    std::lock_guard<std::mutex> lock(g_b.mu);
    return g_b.pause_epoch;
}
uint64_t AbortEpoch() {
    std::lock_guard<std::mutex> lock(g_b.mu);
    return g_b.abort_epoch;
}

void GuestThreadBegin(X86Context& ctx, const char* name, uint32_t thread_id) {
    if (ctx.host) {
        // a copied or reused context must not retain the old runtime pointer
        if (auto* old = static_cast<ExecState*>(ctx.host); old->part.active) UnregisterParticipant(*old);
        delete static_cast<ExecState*>(ctx.host);
        ctx.host = nullptr;
    }
    auto* es = new ExecState();
    es->ctx = &ctx;
    ctx.host = es;
    ctx.pc = 0;
    ctx.last_ret = 0;
    ctx.resume_pc = 0;
    RegisterParticipant(*es, true, name, thread_id);
}

void GuestThreadEnd(X86Context& ctx) {
    auto* es = static_cast<ExecState*>(ctx.host);
    if (!es) return;
    UnregisterParticipant(*es);
    delete es;
    ctx.host = nullptr;
}

uint32_t RunGuestRoot(X86Context& ctx, uint8_t* base, uint32_t fn, const uint32_t* args, size_t count) {
    ExecState& es = EnsureExec(ctx);
    es.call_defer = 0;  // the thread-root guest call is resumable; nested CallGuest calls defer
    for (size_t i = count; i-- > 0;) {
        ctx.esp -= 4;
        Write32(base, ctx.esp, args[i]);
    }
    ctx.esp -= 4;
    Write32(base, ctx.esp, 0xFFFFFFF0u);
    ctx.resume_pc = 0;
    x86_icall(ctx, base, fn);
    return ctx.eax;
}

void NestedCallEnter(X86Context& ctx) { EnsureExec(ctx).call_defer++; }
void NestedCallLeave(X86Context& ctx) {
    auto* es = static_cast<ExecState*>(ctx.host);
    if (es && es->call_defer > 0) es->call_defer--;
}

void HostWorkerBegin(X86Context& ctx, const char* name) {
    if (ctx.host) {
        if (auto* old = static_cast<ExecState*>(ctx.host); old->part.active) UnregisterParticipant(*old);
        delete static_cast<ExecState*>(ctx.host);
        ctx.host = nullptr;
    }
    auto* es = new ExecState();
    es->ctx = &ctx;
    ctx.host = es;
    RegisterParticipant(*es, false, name, 0);
}

void HostWorkerEnd(X86Context& ctx) {
    auto* es = static_cast<ExecState*>(ctx.host);
    if (!es) return;
    UnregisterParticipant(*es);
    delete es;
    ctx.host = nullptr;
}

void KernelWaitPauseCheck(X86Context* ctxp) {
    if (!FastPending()) return;
    if (!ctxp) {
        std::unique_lock<std::mutex> lock(g_b.mu);
        g_b.cv.wait(lock, [] { return !g_b.pause.load(std::memory_order_relaxed) || g_b.abort.load(std::memory_order_relaxed); });
        if (g_b.abort.load(std::memory_order_relaxed)) throw X86LoadAbort{};
        return;
    }
    ExecState& es = EnsureExec(*ctxp);
    if (g_b.abort.load(std::memory_order_acquire)) throw X86LoadAbort{};
    // A nested host->guest call or host override frame cannot be snapshotted mid-call: defer the pause until the
    // nested frame returns to the outer guest code, but still unwind immediately on load abort.
    if (es.call_defer > 0) return;
    KernelCall* kc = es.current_kernel();
    bool resumable = (kc && kc->safe) || es.host_wait.active;
    Park(es, ParkKind::KernelWait, resumable);
}

void SuspendPauseCheck(X86Context& ctx) {
    if (!FastPending()) return;
    ExecState& es = EnsureExec(ctx);
    if (g_b.abort.load(std::memory_order_acquire)) throw X86LoadAbort{};
    if (es.call_defer > 0) return;
    KernelCall* kc = es.current_kernel();
    bool resumable = (kc && kc->safe) || es.host_wait.active;
    Park(es, ParkKind::Suspend, resumable);
}

void PrestartPauseCheck(X86Context& ctx) {
    if (!FastPending()) return;
    ExecState& es = EnsureExec(ctx);
    Park(es, ParkKind::Prestart, false);
}

void HostPausePoint(X86Context& ctx) {
    if (!FastPending()) return;
    ExecState& es = EnsureExec(ctx);
    Park(es, ParkKind::HostWorker, false);
}

void HostPauseService(X86Context& ctx, const std::function<bool()>& service) {
    if (!FastPending()) return;
    if (g_b.abort.load(std::memory_order_acquire)) throw X86LoadAbort{};
    ExecState& es = EnsureExec(ctx);
    std::unique_lock<std::mutex> lock(g_b.mu);
    if (!g_b.pause.load(std::memory_order_relaxed)) return;
    if (g_b.abort.load(std::memory_order_relaxed)) {
        lock.unlock();
        throw X86LoadAbort{};
    }
    es.park_kind = ParkKind::HostWorker;
    es.park_resumable = false;
    if (es.part.active) {
        es.part.parked = true;
        es.part.kind = ParkKind::HostWorker;
    }
    g_b.cv.notify_all();
    for (;;) {
        if (g_b.abort.load(std::memory_order_relaxed)) {
            if (es.part.active) {
                es.part.parked = false;
                es.part.kind = ParkKind::None;
            }
            es.park_kind = ParkKind::None;
            es.park_resumable = false;
            lock.unlock();
            g_b.cv.notify_all();
            throw X86LoadAbort{};
        }
        if (!g_b.pause.load(std::memory_order_relaxed)) break;
        lock.unlock();
        bool keep = true;
        try {
            keep = service ? service() : true;
        } catch (...) {
            lock.lock();
            if (es.part.active) {
                es.part.parked = false;
                es.part.kind = ParkKind::None;
            }
            es.park_kind = ParkKind::None;
            es.park_resumable = false;
            lock.unlock();
            g_b.cv.notify_all();
            throw;
        }
        lock.lock();
        if (!keep) break;
        if (!g_b.pause.load(std::memory_order_relaxed) || g_b.abort.load(std::memory_order_relaxed)) continue;
        g_b.cv.wait_for(lock, std::chrono::milliseconds(1));
    }
    if (es.part.active) {
        es.part.parked = false;
        es.part.kind = ParkKind::None;
    }
    es.park_kind = ParkKind::None;
    es.park_resumable = false;
    lock.unlock();
    g_b.cv.notify_all();
}

int64_t NormalizeHostWaitTimeout(int64_t timeout_ns) {
    if (timeout_ns < 0) throw std::invalid_argument("negative host wait timeout");
    if (timeout_ns > kMaxHostWaitNs) timeout_ns = kMaxHostWaitNs;
    return timeout_ns;
}

HostWaitScope::HostWaitScope(X86Context& ctx, uint32_t id, int64_t timeout_ns) : es(EnsureExec(ctx)) {
    int64_t normalized = NormalizeHostWaitTimeout(timeout_ns);
    prev = es.host_wait;
    had_prev = prev.active;
    BeginHostWait(es, ctx, id, normalized);
}
HostWaitScope::~HostWaitScope() {
    if (had_prev)
        es.host_wait = prev;
    else
        EndHostWait(es);
}

int64_t HostWaitRemainingNs(X86Context& ctx) {
    ExecState* es = FindExec(&ctx);
    if (!es || !es->host_wait.active) return 0;
    int64_t rem = es->host_wait.deadline_ns - SteadyNs();
    if (rem < 0) return 0;
    if (rem > kMaxHostWaitNs) return kMaxHostWaitNs;
    return rem;
}

bool RegisterHostWaitHandler(uint32_t id, HostWaitReplayFn fn) {
    if (!id || !fn) return false;
    auto& reg = HostWaits();
    std::lock_guard<std::mutex> lock(reg.mu);
    auto [it, fresh] = reg.handlers.emplace(id, fn);
    if (!fresh && it->second != fn) return false;
    return true;
}

bool HasHostWaitHandler(uint32_t id) {
    if (!id) return false;
    auto& reg = HostWaits();
    std::lock_guard<std::mutex> lock(reg.mu);
    return reg.handlers.find(id) != reg.handlers.end();
}

bool ReplayHostWait(uint32_t id, X86Context& ctx, uint8_t* base, int64_t remaining_ns) {
    HostWaitReplayFn fn = nullptr;
    {
        auto& reg = HostWaits();
        std::lock_guard<std::mutex> lock(reg.mu);
        auto it = reg.handlers.find(id);
        if (it != reg.handlers.end()) fn = it->second;
    }
    if (!fn) return false;
    fn(ctx, base, remaining_ns);
    return true;
}

bool PrepareHostWorkerThread(const char* name, std::function<void(X86Context&)> fn,
                             std::shared_ptr<HostWorkerStart>& out) {
    if (AbortRequested()) return false;
    auto start = std::make_shared<HostWorkerStart>();
    start->name = name ? name : "worker";
    start->fn = std::move(fn);
    start->gate = std::make_shared<HostWorkerStart::Gate>();
    SpawnPendingBegin();
    try {
        std::thread([start]() mutable {
            auto gate = start->gate;
            {
                std::unique_lock<std::mutex> lock(gate->mu);
                gate->cv.wait(lock, [&] { return gate->released || gate->cancelled; });
                if (gate->cancelled) {
                    lock.unlock();
                    SpawnPendingEnd();
                    {
                        std::lock_guard<std::mutex> l(gate->mu);
                        gate->exited = true;
                    }
                    gate->cv.notify_all();
                    return;
                }
            }
            X86Context ctx{};
            ctx.fcw = 0x27F;
            ctx.mxcsr = 0x1F80;
            bool registered = false;
            bool pending_done = false;
            try {
                HostWorkerBegin(ctx, start->name.c_str());
                registered = true;
                SpawnPendingEnd();
                pending_done = true;
                start->fn(ctx);
            } catch (const X86LoadAbort&) {
                // load abort: unwind cleanly and unregister below
            } catch (const std::exception& e) {
                LOGE("host worker %s failed: %s", start->name.c_str(), e.what());
            } catch (...) {
                LOGE("host worker %s failed with an unknown exception", start->name.c_str());
            }
            if (!pending_done) SpawnPendingEnd();
            HostWorkerEnd(ctx);
        }).detach();
    } catch (...) {
        SpawnPendingEnd();
        return false;
    }
    out = std::move(start);
    return true;
}

void CommitHostWorkerThread(std::shared_ptr<HostWorkerStart> start) {
    if (!start || !start->gate) return;
    std::lock_guard<std::mutex> lock(start->gate->mu);
    if (!start->gate->released && !start->gate->cancelled) {
        start->gate->released = true;
        start->gate->cv.notify_all();
    }
}

void CancelHostWorkerThread(std::shared_ptr<HostWorkerStart> start) {
    if (!start || !start->gate) return;
    auto gate = start->gate;
    std::unique_lock<std::mutex> lock(gate->mu);
    if (gate->released) return;
    gate->cancelled = true;
    gate->cv.notify_all();
    gate->cv.wait(lock, [&] { return gate->exited; });
}

bool StartHostWorkerThread(const char* name, std::function<void(X86Context&)> fn) {
    std::shared_ptr<HostWorkerStart> start;
    if (!PrepareHostWorkerThread(name, std::move(fn), start)) return false;
    CommitHostWorkerThread(std::move(start));
    return true;
}

KernelWaitDeadlineScope::KernelWaitDeadlineScope(X86Context* ctx, bool timed, int64_t deadline_ns) {
    if (!ctx) return;
    es = FindExec(ctx);
    if (!es) return;
    prev_timed = es->kernel_wait_timed;
    prev_deadline = es->kernel_wait_deadline_ns;
    es->kernel_wait_timed = timed;
    es->kernel_wait_deadline_ns = deadline_ns;
}

KernelWaitDeadlineScope::~KernelWaitDeadlineScope() {
    if (!es) return;
    es->kernel_wait_timed = prev_timed;
    es->kernel_wait_deadline_ns = prev_deadline;
}

bool KernelWaitReplayRemaining(X86Context& ctx, int64_t& remaining_ns) {
    ExecState* es = FindExec(&ctx);
    if (!es || !es->kernel_wait_replay_override) return false;
    remaining_ns = es->kernel_wait_replay_remaining_ns;
    return true;
}

void BeginRestoreResume(uint32_t expected_threads) {
    {
        std::lock_guard<std::mutex> lock(g_resume.mu);
        g_resume.active = true;
        g_resume.expected = expected_threads;
        g_resume.acked = 0;
        g_resume.failed = 0;
        g_resume.error.clear();
    }
    // Force generated safepoints to call x86_safepoint during the handshake so resumed bodies acknowledge once they
    // reach a safepoint (and a body that throws before that is reported as a resume failure).
    __atomic_store_n(&x86_safepoint_flag, 1u, __ATOMIC_RELEASE);
}

void RestoreResumeBegin(X86Context& ctx) {
    ExecState* es = FindExec(&ctx);
    if (!es) return;
    std::lock_guard<std::mutex> lock(g_resume.mu);
    if (g_resume.active) es->restore_resume_pending = true;
}

void RestoreResumeAck(X86Context& ctx) {
    ExecState* es = FindExec(&ctx);
    if (!es || !es->restore_resume_pending) return;
    es->restore_resume_pending = false;
    std::lock_guard<std::mutex> lock(g_resume.mu);
    if (!g_resume.active) return;
    g_resume.acked++;
    g_resume.cv.notify_all();
}

void RestoreResumeBlocked(X86Context& ctx) { RestoreResumeAck(ctx); }

void RestoreResumeFail(X86Context& ctx, const std::string& error) {
    ExecState* es = FindExec(&ctx);
    if (es) es->restore_resume_pending = false;
    std::lock_guard<std::mutex> lock(g_resume.mu);
    if (!g_resume.active) return;
    g_resume.failed++;
    if (g_resume.error.empty()) g_resume.error = error.empty() ? "restored thread failed to resume" : error;
    g_resume.cv.notify_all();
}

void RestoreResumeFailGlobal(const std::string& error) {
    std::lock_guard<std::mutex> lock(g_resume.mu);
    if (!g_resume.active) return;
    g_resume.failed++;
    if (g_resume.error.empty()) g_resume.error = error.empty() ? "restored thread failed to resume" : error;
    g_resume.cv.notify_all();
}

bool WaitRestoreResume(uint32_t timeout_ms, std::string* error) {
    std::unique_lock<std::mutex> lock(g_resume.mu);
    if (!g_resume.active) {
        UpdateFastFlag();
        return true;
    }
    auto done = [] { return g_resume.failed > 0 || g_resume.acked >= g_resume.expected; };
    if (!g_resume.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), done)) {
        if (error) *error = "restored threads did not acknowledge initial resume";
        g_resume.active = false;
        UpdateFastFlag();
        return false;
    }
    if (g_resume.failed > 0) {
        if (error) *error = g_resume.error.empty() ? "restored thread failed to resume" : g_resume.error;
        g_resume.active = false;
        UpdateFastFlag();
        return false;
    }
    if (g_resume.acked < g_resume.expected) {
        if (error) *error = "restored threads did not acknowledge initial resume";
        g_resume.active = false;
        UpdateFastFlag();
        return false;
    }
    g_resume.active = false;
    UpdateFastFlag();
    return true;
}

void CancelRestoreResume() {
    std::lock_guard<std::mutex> lock(g_resume.mu);
    g_resume.active = false;
    UpdateFastFlag();
    g_resume.cv.notify_all();
}

bool CollectGuestStates(std::vector<SavedGuestState>& out, std::string* error) {
    auto fail = [&](const std::string& s) {
        if (error) *error = s;
        return false;
    };
    std::vector<SavedGuestState> result;
    std::lock_guard<std::mutex> lock(g_b.mu);
    if (!g_b.pause.load(std::memory_order_relaxed)) return fail("snapshot requested while not paused");
    if (g_b.pending_starts != 0) return fail("snapshot requested while a thread spawn is pending");
    for (Participant* p : g_b.parts) {
        if (!p->active) continue;
        auto* es = static_cast<ExecState*>(p->exec);
        if (!es || !es->ctx) return fail("thread '" + p->name + "' has no execution context");
        if (!p->parked) return fail("thread '" + p->name + "' is not parked at a safepoint");
        if (!p->is_guest) {
            // Non-guest host workers are omitted from guest state, but only when parked at a clean host pause point.
            if (p->kind != ParkKind::HostWorker)
                return fail("host worker '" + p->name + "' is parked in an unexpected state");
            if (es->call_defer > 0 || !es->kernel_stack.empty())
                return fail("host worker '" + p->name + "' is parked with an in-flight nested CallGuest/kernel call");
            continue;
        }
        SavedGuestState s;
        s.name = p->name;
        s.thread_id = es->thread_id;
        if (p->kind == ParkKind::GuestSafepoint) {
            const X86Context& c = *es->ctx;
            if (!c.pc) return fail("guest thread '" + p->name + "' parked without a resume pc");
            bool found = es->park_function ? dispatch::FindResumeOwner(c.pc, es->park_function) != nullptr
                                           : dispatch::FindResumeBody(c.pc) != nullptr;
            if (!found) return fail("guest thread '" + p->name + "' parked at non-resume point");
            s.kind = uint32_t(SavedGuestKind::GuestSafepoint);
            s.ctx = c;
            SanitizeCtx(s.ctx);
            s.pending_kernel = 0;
            s.pending_host_call = 0;
            s.resume_function = es->park_function;
            s.seh = es->seh_stack;
        } else if (p->kind == ParkKind::KernelWait || p->kind == ParkKind::Suspend) {
            if (es->call_defer != 0)
                return fail("guest thread '" + p->name + "' is parked inside a nested host call");
            if (es->host_wait.active) {
                if (!HasHostWaitHandler(es->host_wait.id))
                    return fail("guest thread '" + p->name + "' is blocked in an unrecorded host wait");
                if (!es->park_resumable)
                    return fail("guest thread '" + p->name + "' is suspended in a non-replayable host wait");
                s.kind = uint32_t(SavedGuestKind::HostWait);
                s.ctx = es->host_wait.entry_ctx;
                SanitizeCtx(s.ctx);
                s.ctx.pc = 0;
                s.pending_kernel = 0;
                s.pending_host_call = es->host_wait.id;
                s.host_wait_return_pc = es->host_wait.return_pc;
                int64_t rem = HostWaitRemainingNs(*es->ctx);
                s.host_wait_remaining_ns = rem < 0 ? 0 : rem;
                s.resume_function = 0;
                s.seh = es->seh_stack;
            } else {
                KernelCall* kc = es->current_kernel();
                if (!es->park_resumable || !kc || !kc->safe) {
                    return fail("guest thread '" + p->name + "' is blocked in a non-replayable kernel wait" +
                                (kc ? " (ordinal " + std::to_string(kc->ordinal) + ")" : " (host wait)"));
                }
                const X86Context& c = *es->ctx;
                if (c.pc) return fail("kernel-wait thread '" + p->name + "' has a stale resume pc");
                s.kind = uint32_t(SavedGuestKind::KernelWait);
                s.ctx = c;
                SanitizeCtx(s.ctx);
                s.pending_kernel = kc->ordinal;
                s.pending_kernel_return_pc = (kernel::g_base && c.esp) ? kernel::R32(c.esp) : 0;
                if (es->kernel_wait_timed) {
                    int64_t rem = es->kernel_wait_deadline_ns - SteadyNs();
                    if (rem < 0) rem = 0;
                    if (rem > kMaxKernelWaitRemainingNs) rem = kMaxKernelWaitRemainingNs;
                    s.pending_kernel_remaining_ns = rem;
                } else {
                    s.pending_kernel_remaining_ns = -1;
                }
                s.pending_host_call = 0;
                s.resume_function = 0;
                s.seh = es->seh_stack;
            }
        } else if (p->kind == ParkKind::Prestart) {
            const X86Context& c = *es->ctx;
            if (c.pc) return fail("prestart thread '" + p->name + "' has a stale resume pc");
            s.kind = uint32_t(SavedGuestKind::Prestart);
            s.ctx = c;
            SanitizeCtx(s.ctx);
            s.ctx.pc = 0;
            s.pending_kernel = 0;
            s.pending_host_call = 0;
            s.resume_function = 0;
            s.seh = es->seh_stack;
        } else {
            return fail("guest thread '" + p->name + "' is parked in a non-resumable state");
        }
        result.push_back(std::move(s));
    }
    out = std::move(result);
    return true;
}

void PrepareGuestContext(X86Context& dst, const SavedGuestState& saved) {
    X86Context copy = saved.ctx;
    copy.host = nullptr;
    copy.resume_pc = 0;
    copy.pc = 0;
    // ctx.last_ret is an output of the return path being re-entered (generated ret / kernel Return / hook exit).
    // The snapshot preserves the saved value for context fidelity, but it must not be mistaken for a fresh return
    // address if the resumed path exits without producing one.
    copy.last_ret = 0;
    dst = copy;
}

uint32_t RunSavedGuest(X86Context& ctx, uint8_t* base, const SavedGuestState& saved) {
    ExecState& es = EnsureExec(ctx);
    RestoreResumeBegin(ctx);
    es.resume_seh = saved.seh;
    es.resume_active = true;
    SavedGuestKind kind = SavedGuestKind(saved.kind);
    if (kind == SavedGuestKind::Prestart) throw std::runtime_error("savestate: prestart thread cannot run saved guest code");
    uint32_t next = saved.ctx.pc;
    uint32_t next_owner = saved.resume_function;
    uint32_t kernel = saved.pending_kernel;
    uint32_t kernel_return = saved.pending_kernel_return_pc;
    uint32_t host_call = saved.pending_host_call;
    int64_t host_remaining = saved.host_wait_remaining_ns;
    uint32_t host_return = saved.host_wait_return_pc;
    bool continuation = false;
    if (kind == SavedGuestKind::HostWait) {
        if (!host_call) throw std::runtime_error("savestate: host-wait state has no host call id");
        kernel = 0;
        next = 0;
    } else if (kind == SavedGuestKind::KernelWait) {
        if (!kernel) throw std::runtime_error("savestate: kernel-wait state has no kernel ordinal");
        host_call = 0;
        next = 0;
    } else if (kind == SavedGuestKind::GuestSafepoint) {
        if (!next) throw std::runtime_error("savestate: empty resume point");
        kernel = 0;
        host_call = 0;
    } else {
        throw std::runtime_error("savestate: unknown saved guest state kind");
    }

    for (;;) {
        if (g_b.abort.load(std::memory_order_acquire)) throw X86LoadAbort{};
        try {
            if (host_call) {
                uint32_t id = host_call;
                host_call = 0;
                int64_t rem = host_remaining;
                host_remaining = 0;
                ctx.resume_pc = 0;
                ctx.pc = 0;
                if (host_return && kernel::R32(ctx.esp) != host_return)
                    throw std::runtime_error("savestate: host wait entry stack does not match its return address");
                if (!ReplayHostWait(id, ctx, base, rem))
                    throw std::runtime_error("savestate: host wait has no replay handler");
                if (host_return && ctx.last_ret != host_return)
                    throw std::runtime_error("savestate: host wait replay returned to an unexpected guest address");
                RestoreResumeAck(ctx);
            } else if (kernel) {
                uint32_t ord = kernel;
                kernel = 0;
                ctx.resume_pc = 0;
                ctx.pc = 0;
                if (kernel_return && kernel::R32(ctx.esp) != kernel_return)
                    throw std::runtime_error("savestate: kernel wait entry stack does not match its return address");
                bool prev_override = es.kernel_wait_replay_override;
                int64_t prev_rem = es.kernel_wait_replay_remaining_ns;
                if (saved.pending_kernel_remaining_ns >= 0) {
                    es.kernel_wait_replay_override = true;
                    es.kernel_wait_replay_remaining_ns = saved.pending_kernel_remaining_ns;
                }
                struct ClearReplayOverride {
                    ExecState& es;
                    bool prev_override;
                    int64_t prev_rem;
                    ~ClearReplayOverride() {
                        es.kernel_wait_replay_override = prev_override;
                        es.kernel_wait_replay_remaining_ns = prev_rem;
                    }
                } clear{es, prev_override, prev_rem};
                x86_kernel(ctx, base, ord);
                if (kernel_return && ctx.last_ret != kernel_return)
                    throw std::runtime_error("savestate: kernel wait replay returned to an unexpected guest address");
                kernel_return = 0;
                RestoreResumeAck(ctx);
            } else if (continuation) {
                continuation = false;
                X86Func* cont = dispatch::FindResumeOwner(next, 0);
                if (!cont) cont = dispatch::Find(next);
                if (!cont) throw std::runtime_error("savestate: continuation target has no generated body");
                SuppressAdopt suppress(es);
                es.adopt_fn = 0;
                ctx.resume_pc = 0;
                ctx.pc = 0;
                cont(ctx, base);
                RestoreResumeAck(ctx);
            } else {
                if (!next) throw std::runtime_error("savestate: empty resume point");
                X86Func* body = nullptr;
                uint32_t fn = next_owner;
                if (fn) {
                    body = dispatch::FindResumeOwner(next, fn);
                    if (!body) fn = 0;
                }
                if (!body) {
                    X86Func* canonical = nullptr;
                    if (dispatch::FindResume(next, fn, canonical)) body = canonical;
                }
                if (!body) throw std::runtime_error("savestate: resume point has no owning generated function");
                es.adopt_fn = fn;
                ctx.resume_pc = next;
                ctx.pc = 0;
                body(ctx, base);
                RestoreResumeAck(ctx);
            }
        } catch (const X86Resume& r) {
            // An X86Resume raised before the outer active SEH functions have been re-entered on the host stack:
            // emulate the generated catch chain with the saved frame bases (handle innermost frame with frame > r.esp).
            int handler = -1;
            for (int i = int(es.resume_seh.size()) - 1; i >= 0; --i) {
                if (r.esp < es.resume_seh[size_t(i)].frame) {
                    handler = i;
                    break;
                }
            }
            if (handler < 0) {
                LOGE("savestate: X86Resume target %08X esp %08X has no active SEH frame", r.target, r.esp);
                throw;
            }
            es.resume_seh.resize(size_t(handler));  // drop the handler (its catch ran) and all inner frames
            ctx.esp = r.esp;
            next = r.target;
            next_owner = 0;
            kernel = 0;
            host_call = 0;
            continuation = true;
            continue;
        }
        uint32_t ret = ctx.last_ret;
        if (ret == 0xFFFFFFF0u) return ctx.eax;
        if (!ret) throw std::runtime_error("savestate: resumed function returned without a guest return address");
        // Pick the owning generated body for the return address. Overlapping function bodies can share a resume VA;
        // an innermost active SEH frame that owns the point identifies the caller, and frames inner to it belonged to
        // bypassed tail-call wrappers they could never re-enter.
        uint32_t owner = 0;
        int hit = -1;
        for (int i = int(es.resume_seh.size()) - 1; i >= 0; --i) {
            uint32_t fn = es.resume_seh[size_t(i)].function;
            if (dispatch::FindResumeOwner(ret, fn)) {
                owner = fn;
                hit = i;
                break;
            }
        }
        if (hit >= 0 && size_t(hit + 1) < es.resume_seh.size()) es.resume_seh.resize(size_t(hit + 1));
        next = ret;
        next_owner = owner;
        kernel = 0;
        host_call = 0;
        continuation = false;
    }
}

uint32_t ResumeSaved(X86Context& ctx, uint8_t* base, const SavedGuestState& saved) {
    PrepareGuestContext(ctx, saved);
    GuestThreadBegin(ctx, saved.name.empty() ? "resumed" : saved.name.c_str(), saved.thread_id);
    struct Scope {
        X86Context& ctx;
        ~Scope() { GuestThreadEnd(ctx); }
    } scope{ctx};
    return RunSavedGuest(ctx, base, saved);
}

namespace {

constexpr uint32_t kGuestStateFormat = 3;
constexpr uint32_t kMaxSavedThreads = 65536;
constexpr uint32_t kMaxSehFrames = 4096;

bool ParseGuestStates(SnapshotReader& r, std::vector<SavedGuestState>* out, std::string* error,
                      const mem::GuestMemoryMap* map) {
    auto fail = [&](const std::string& s) {
        if (error) *error = s;
        return false;
    };
    auto committed = [&](uint32_t va, uint32_t size) {
        return map ? mem::IsRangeCommitted(*map, va, size) : mem::IsRangeCommitted(va, size);
    };
    auto read_u32 = [&](uint32_t va, uint32_t& out) {
        if (map) return mem::ReadU32(*map, va, out);
        if (!kernel::g_base || !mem::IsRangeCommitted(va, 4)) return false;
        out = kernel::R32(va);
        return true;
    };
    auto valid_return_pc = [&](uint32_t pc) {
        return pc == 0xFFFFFFF0u || dispatch::FindResumeBody(pc) != nullptr || dispatch::Find(pc) != nullptr;
    };
    try {
        uint32_t version = r.U32();
        if (version != kGuestStateFormat) return fail("unsupported guest-state chunk version " + std::to_string(version));
        uint32_t count = r.U32();
        if (count > kMaxSavedThreads) return fail("guest-state thread count exceeds limit");
        std::vector<SavedGuestState> result;
        result.reserve(count);
        std::unordered_set<uint32_t> ids;
        for (uint32_t i = 0; i < count; i++) {
            SavedGuestState s;
            s.name = r.Str();
            s.thread_id = r.U32();
            s.kind = r.U32();
            s.pending_kernel = r.U32();
            s.pending_kernel_return_pc = r.U32();
            s.pending_kernel_remaining_ns = int64_t(r.U64());
            s.resume_function = r.U32();
            s.pending_host_call = r.U32();
            s.host_wait_remaining_ns = int64_t(r.U64());
            s.host_wait_return_pc = r.U32();
            r.Raw(&s.ctx, sizeof(X86Context));
            if (s.ctx.host != nullptr) return fail("guest-state context has a non-null host pointer");
            if (s.ctx.resume_pc != 0) return fail("guest-state context has a stale resume_pc");
            uint32_t seh_count = r.U32();
            if (seh_count > kMaxSehFrames) return fail("guest-state SEH frame count exceeds limit");
            s.seh.resize(seh_count);
            for (uint32_t k = 0; k < seh_count; k++) {
                s.seh[k].function = r.U32();
                s.seh[k].frame = r.U32();
                if (!s.seh[k].function) return fail("guest-state SEH frame has a zero function");
                if (!dispatch::InCode(s.seh[k].function)) return fail("guest-state SEH function is outside code range");
                if (!s.seh[k].frame || (s.seh[k].frame & 3) || s.seh[k].frame > 0xFFFFFFF0u ||
                    !committed(s.seh[k].frame, 4))
                    return fail("guest-state SEH frame base is not a committed aligned guest address");
            }
            if (s.thread_id == 0) return fail("guest-state thread has id 0");
            if (s.name.empty()) return fail("guest-state thread has an empty name");
            if (!ids.insert(s.thread_id).second) return fail("duplicate guest-state thread id " + std::to_string(s.thread_id));
            if (s.kind > uint32_t(SavedGuestKind::Prestart)) return fail("unknown guest-state kind");
            if (!s.ctx.esp || (s.ctx.esp & 3) || s.ctx.esp > 0xFFFFFFF0u)
                return fail("guest-state context has an invalid esp");
            if (!committed(s.ctx.esp, 4)) return fail("guest-state context esp is not in committed guest memory");
            if (s.ctx.fs_base && ((s.ctx.fs_base & 3) || !committed(s.ctx.fs_base, 4)))
                return fail("guest-state context fs_base is not a committed aligned guest address");
            SavedGuestKind kind = SavedGuestKind(s.kind);
            if (kind == SavedGuestKind::GuestSafepoint) {
                if (!s.ctx.pc) return fail("guest safepoint state has no resume pc");
                if (s.pending_kernel || s.pending_kernel_return_pc || s.pending_kernel_remaining_ns ||
                    s.pending_host_call || s.host_wait_remaining_ns || s.host_wait_return_pc)
                    return fail("guest safepoint state has a pending wait");
                bool found = s.resume_function ? dispatch::FindResumeOwner(s.ctx.pc, s.resume_function) != nullptr
                                               : dispatch::FindResumeBody(s.ctx.pc) != nullptr;
                if (!found) return fail("guest safepoint state is not at a known resume point");
            } else if (kind == SavedGuestKind::KernelWait) {
                if (s.ctx.pc || s.pending_host_call || s.host_wait_remaining_ns || s.host_wait_return_pc || s.resume_function)
                    return fail("invalid kernel-wait state");
                if (!s.pending_kernel || !KernelReplaySafe(s.pending_kernel))
                    return fail("kernel-wait state has a non-replayable kernel ordinal");
                if (!s.pending_kernel_return_pc || !valid_return_pc(s.pending_kernel_return_pc))
                    return fail("kernel-wait state has an invalid return address");
                if (s.pending_kernel_remaining_ns < -1 || s.pending_kernel_remaining_ns > kMaxKernelWaitRemainingNs)
                    return fail("kernel-wait state has an invalid remaining timeout");
                if (!committed(s.ctx.esp, 4 + 4 * KernelReplayArgCount(s.pending_kernel)))
                    return fail("kernel-wait state stack frame is not committed");
                uint32_t stack_ret = 0;
                if (!read_u32(s.ctx.esp, stack_ret) || stack_ret != s.pending_kernel_return_pc)
                    return fail("kernel-wait state stack return address does not match its return_pc");
            } else if (kind == SavedGuestKind::HostWait) {
                if (s.ctx.pc || s.pending_kernel || s.pending_kernel_return_pc || s.pending_kernel_remaining_ns ||
                    s.resume_function)
                    return fail("invalid host-wait state");
                if (!s.pending_host_call || !HasHostWaitHandler(s.pending_host_call))
                    return fail("host-wait state has an unknown host wait id");
                if (s.host_wait_remaining_ns < 0 || s.host_wait_remaining_ns > kMaxHostWaitNs)
                    return fail("host-wait state has an invalid timeout");
                if (!s.host_wait_return_pc || !valid_return_pc(s.host_wait_return_pc))
                    return fail("host-wait state has an invalid return address");
                uint32_t stack_ret = 0;
                if (!read_u32(s.ctx.esp, stack_ret) || stack_ret != s.host_wait_return_pc)
                    return fail("host-wait state stack return address does not match its return_pc");
            } else if (kind == SavedGuestKind::Prestart) {
                if (s.ctx.pc || s.pending_kernel || s.pending_kernel_return_pc || s.pending_kernel_remaining_ns ||
                    s.pending_host_call || s.resume_function || s.host_wait_remaining_ns || s.host_wait_return_pc ||
                    !s.seh.empty())
                    return fail("invalid prestart state");
            }
            result.push_back(std::move(s));
        }
        if (!r.AtEnd()) return fail("guest-state chunk has trailing bytes");
        if (out) *out = std::move(result);
        return true;
    } catch (const SnapshotError& e) {
        return fail(std::string("guest-state chunk: ") + e.what());
    }
}

}  // namespace

void WriteGuestStates(SnapshotWriter& w, const std::vector<SavedGuestState>& states) {
    w.U32(kGuestStateFormat);
    w.U32(uint32_t(states.size()));
    for (const auto& s : states) {
        w.Str(s.name);
        w.U32(s.thread_id);
        w.U32(s.kind);
        w.U32(s.pending_kernel);
        w.U32(s.pending_kernel_return_pc);
        w.U64(uint64_t(s.pending_kernel_remaining_ns));
        w.U32(s.resume_function);
        w.U32(s.pending_host_call);
        w.U64(uint64_t(s.host_wait_remaining_ns));
        w.U32(s.host_wait_return_pc);
        X86Context c = s.ctx;
        SanitizeCtx(c);
        w.Raw(&c, sizeof(X86Context));
        w.U32(uint32_t(s.seh.size()));
        for (const auto& f : s.seh) {
            w.U32(f.function);
            w.U32(f.frame);
        }
    }
}

bool ValidateGuestStates(SnapshotReader& r, std::string* error, const mem::GuestMemoryMap* map) {
    return ParseGuestStates(r, nullptr, error, map);
}

bool ReadGuestStates(SnapshotReader& r, std::vector<SavedGuestState>& out, std::string* error,
                     const mem::GuestMemoryMap* map) {
    return ParseGuestStates(r, &out, error, map);
}

}  // namespace state

// Generated-code SEH guard and safepoint entry points (exported to the game code DLL).
uint32_t x86_seh_enter(X86Context& ctx, uint32_t fn) {
    state::ExecState& es = state::EnsureExec(ctx);
    uint32_t frame;
    bool adopt = !es.suppress_adopt && es.adopt_fn == fn && !es.resume_seh.empty() &&
                 es.resume_seh.back().function == fn;
    es.adopt_fn = 0;
    if (adopt) {
        frame = es.resume_seh.back().frame;
        es.resume_seh.pop_back();
    } else {
        frame = ctx.esp;
    }
    es.seh_stack.push_back(state::SehFrame{fn, frame});
    return frame;
}

void x86_seh_leave(X86Context& ctx) noexcept {
    auto* es = static_cast<state::ExecState*>(ctx.host);
    if (!es) return;
    if (!es->seh_stack.empty()) es->seh_stack.pop_back();
}

void x86_safepoint(X86Context& ctx, uint8_t*, uint32_t va, uint32_t function) {
    state::RestoreResumeBlocked(ctx);
    if (!state::FastPending()) return;
    state::ExecState& es = state::EnsureExec(ctx);
    if (es.call_defer > 0) {
        // Pause is deferred until the nested host frame returns. A plain CallGuest callback keeps deferring load
        // abort until the outer safepoint (M1 semantics), but a host override wrapper must unwind on abort so its
        // RAII guards run and its remaining post-code is skipped.
        if (es.host_override_depth > 0 && state::AbortRequested()) throw X86LoadAbort{};
        return;
    }
    ctx.pc = va;
    es.park_function = function;
    try {
        state::Park(es, state::ParkKind::GuestSafepoint, true);
    } catch (...) {
        ctx.pc = 0;
        es.park_function = 0;
        throw;
    }
    ctx.pc = 0;
    es.park_function = 0;
}
