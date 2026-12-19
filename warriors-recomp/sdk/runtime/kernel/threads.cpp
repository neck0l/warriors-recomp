#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kernel/kernel.h"
#include "state/exec.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace kernel {

struct HostThreadStart {
    struct Gate {
        std::mutex mu;
        std::condition_variable cv;
        bool released = false;
        bool cancelled = false;
        bool exited = false;
    };
    ThreadRef t;
    std::shared_ptr<Gate> gate;
    std::function<void(X86Context&)> fn;
    std::function<void()> on_exit;
    std::string name;
    bool committed = false;
};

namespace {

thread_local ThreadRef t_current;
bool ThreadFail(std::string* error, const std::string& msg);
std::mutex g_threads_lock;
std::vector<ThreadRef> g_threads;
std::atomic<uint32_t> g_next_id{0x10};

// guest structures per thread
constexpr uint32_t kKpcrSize = 0x400;
constexpr uint32_t kEthreadSize = 0x200;

struct StartInfo {
    uint32_t system_routine, start_routine, start_context;
};
// Heap-allocated so Thread::~Thread can safely erase its start-info entry even during static destruction.
std::mutex& StartLock() {
    static std::mutex* m = new std::mutex();
    return *m;
}
std::unordered_map<uint32_t, StartInfo>& StartMap() {
    static std::unordered_map<uint32_t, StartInfo>* m = new std::unordered_map<uint32_t, StartInfo>();
    return *m;
}

bool SetupGuestBlocks(Thread& t, uint32_t stack_size, uint32_t tls_size) {
    stack_size = std::max<uint32_t>(stack_size, 0x10000);
    if (stack_size > mem::kStackSize - 0x20000) return false;
    if (tls_size > 0x100000) return false;
    tls_size = (tls_size + 3) & ~3u;
    if (uint64_t(stack_size) + tls_size + 0x1000 > mem::kStackSize) return false;
    uint32_t top = mem::AllocStack(stack_size + tls_size + 0x1000);
    if (!top) return false;
    uint32_t kpcr = mem::AllocSystem(kKpcrSize, 64);
    uint32_t ethread = mem::AllocSystem(kEthreadSize, 64);
    if (!kpcr || !ethread) {
        if (kpcr) mem::FreeSystem(kpcr);
        if (ethread) mem::FreeSystem(ethread);
        mem::FreeStack(top);
        return false;
    }
    t.stack_top = top;
    t.stack_size = stack_size;
    t.kpcr = kpcr;
    t.ethread = ethread;
    // TLS sits at the top of the stack: StackBase + tls_index * 4 must equal TlsData
    t.tls = t.stack_top - tls_size;
    uint32_t k = t.kpcr;
    W32(k + 0x00, 0xFFFFFFFF);                  // NtTib.ExceptionList
    W32(k + 0x04, t.stack_top);                 // NtTib.StackBase
    W32(k + 0x08, t.stack_top - stack_size);    // NtTib.StackLimit
    W32(k + 0x18, k);                           // NtTib.Self
    W32(k + 0x1C, k);                           // SelfPcr
    W32(k + 0x20, k + 0x28);                    // Prcb
    G<uint8_t>(k + 0x24) = 0;                   // Irql
    W32(k + 0x28, t.ethread);                   // PrcbData.CurrentThread
    uint32_t e = t.ethread;
    G<uint8_t>(e + 0) = 6;                      // dispatcher type ThreadObject
    G<uint8_t>(e + 2) = uint8_t(kEthreadSize / 4);  // Header.Size in dwords
    W32(e + 0x1C, t.stack_top);                 // KTHREAD.StackBase
    W32(e + 0x20, t.stack_top - stack_size);    // KTHREAD.StackLimit
    W32(e + 0x28, t.tls);                       // KTHREAD.TlsData
    W32(e + 0x12C, t.id);                       // ETHREAD.UniqueThread
    return true;
}

void InitContext(Thread& t, X86Context& ctx) {
    std::memset(&ctx, 0, sizeof(ctx));
    ctx.esp = (t.tls & ~15u) - 16;
    ctx.fs_base = t.kpcr;
    ctx.fcw = 0x27F;  // x87 53 bit precision, exceptions masked
    ctx.mxcsr = 0x1F80;  // SSE exceptions masked, round to nearest
    ctx.thread_handle = 0;
    t.ctx = &ctx;
}

void Register(const ThreadRef& t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.push_back(t);
}

void Unregister(Thread* t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.erase(std::remove_if(g_threads.begin(), g_threads.end(), [t](const ThreadRef& r) { return r.get() == t; }),
                    g_threads.end());
}

void MarkExited(Thread& t, uint32_t code) {
    t.exit_code = code;
    std::lock_guard<std::mutex> lock(DispatchLock());
    SetSignal(t, 1);
    SignalChanged();
}

void NameHostThread(const char* name) {
#ifdef _WIN32
    wchar_t w[64];
    size_t i = 0;
    for (; name[i] && i < 63; i++) w[i] = wchar_t(name[i]);
    w[i] = 0;
    using Fn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static Fn set = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (set) set(GetCurrentThread(), w);
#else
    pthread_setname_np(pthread_self(), name);
#endif
}

// recompiled code nests host frames as deep as the guest's calls, give it room. The caller owns the
// SpawnPendingBegin/End bracket: on failure it cleans up and ends the bracket itself.
bool Spawn(std::function<void()> fn) {
    auto* f = new std::function<void()>(std::move(fn));
#ifdef _WIN32
    auto entry = [](void* p) -> DWORD {
        std::unique_ptr<std::function<void()>> g(static_cast<std::function<void()>*>(p));
        (*g)();
        return 0;
    };
    HANDLE h = ::CreateThread(nullptr, 64u << 20, entry, f, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h) {
        ::CloseHandle(h);
        return true;
    }
    delete f;
    return false;
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t th;
    bool ok = pthread_create(&th, &attr, [](void* p) -> void* {
            std::unique_ptr<std::function<void()>> g(static_cast<std::function<void()>*>(p));
            (*g)();
            return nullptr;
        }, f) == 0;
    if (ok) {
        pthread_detach(th);
    } else {
        delete f;
    }
    pthread_attr_destroy(&attr);
    return ok;
#endif
}

}  // namespace

Thread* Current() { return t_current.get(); }
ThreadRef CurrentRef() { return t_current; }
X86Context& CurrentContext() { return *t_current->ctx; }

std::vector<ThreadRef> Threads() {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    return g_threads;
}

// Keyed by stable thread id, never by raw Thread*: a Thread can be destroyed without StartThread (or discarded by a
// load), and a raw pointer key would dangle. Thread::~Thread and PrepareDiscard erase the entry.
Thread::~Thread() {
    std::lock_guard<std::mutex> lock(StartLock());
    StartMap().erase(id);
}

ThreadRef CreateThread(uint32_t stack_size, uint32_t tls_size, uint32_t system_routine, uint32_t start_routine,
                       uint32_t start_context, bool suspended) {
    try {
        auto t = std::make_shared<Thread>();
        t->id = g_next_id.fetch_add(4);
        if (!SetupGuestBlocks(*t, stack_size, tls_size)) {
            LOGE("CreateThread: guest blocks allocation failed for thread %X", t->id);
            return nullptr;
        }
        Bind(t, t->ethread);
        if (suspended) t->suspend = 1;
        std::lock_guard<std::mutex> lock(StartLock());
        StartMap()[t->id] = {system_routine, start_routine, start_context};
        return t;
    } catch (const std::exception& e) {
        LOGE("CreateThread failed: %s", e.what());
        return nullptr;
    }
}

void StartThread(ThreadRef t) {
    if (!t) return;
    Register(t);
    state::SpawnPendingBegin();
    bool spawned = Spawn([t] {
        t_current = t;
        char name[32];
        std::snprintf(name, sizeof(name), "guest %X", t->id);
        NameHostThread(name);
        X86Context ctx;
        InitContext(*t, ctx);
        t->ctx = &ctx;
        bool registered = false;
        bool pending_done = false;
        uint32_t code = 0xFFFFFFFFu;
        try {
            state::GuestThreadBegin(ctx, name, t->id);
            registered = true;
            state::SpawnPendingEnd();
            pending_done = true;
            {
                std::unique_lock<std::mutex> lock(t->apc_lock);
                while (t->suspend.load() > 0) {
                    if (state::FastPending()) {
                        lock.unlock();
                        state::PrestartPauseCheck(ctx);
                        lock.lock();
                    }
                    t->resume_cv.wait_for(lock, std::chrono::milliseconds(20));
                }
            }
            StartInfo si{};
            {
                std::lock_guard<std::mutex> lock(StartLock());
                auto it = StartMap().find(t->id);
                if (it != StartMap().end()) {
                    si = it->second;
                    StartMap().erase(it);
                } else {
                    throw std::runtime_error("thread has no start info");
                }
            }
            LOGI("thread %X starts at %08X (%08X, %08X)", t->id, si.system_routine ? si.system_routine : si.start_routine,
                 si.start_routine, si.start_context);
            if (si.system_routine) {
                uint32_t args[2] = {si.start_routine, si.start_context};
                code = state::RunGuestRoot(ctx, g_base, si.system_routine, args, 2);
            } else {
                uint32_t arg = si.start_context;
                code = state::RunGuestRoot(ctx, g_base, si.start_routine, &arg, 1);
            }
        } catch (const X86LoadAbort&) {
            code = 0xFFFFFFFFu;
            LOGI("thread %X aborted for load", t->id);
        } catch (const std::exception& e) {
            code = 0xFFFFFFFEu;
            LOGE("thread %X failed: %s", t->id, e.what());
        } catch (...) {
            code = 0xFFFFFFFEu;
            LOGE("thread %X failed with an unknown exception", t->id);
        }
        if (!pending_done) state::SpawnPendingEnd();
        LOGI("thread %X returned %08X", t->id, code);
        // Keep the kernel thread and its participant alive until after MarkExited/Unregister: WaitUnwound cannot
        // observe the participant gone while the thread entry is still being torn down.
        MarkExited(*t, code);
        Unregister(t.get());
        t->ctx = nullptr;
        if (registered) state::GuestThreadEnd(ctx);
        t_current.reset();
    });
    if (!spawned) {
        {
            std::lock_guard<std::mutex> lock(StartLock());
            StartMap().erase(t->id);
        }
        Unregister(t.get());
        MarkExited(*t, 0xFFFFFFFFu);
        ReleaseUnstartedThread(*t);
        state::SpawnPendingEnd();
        LOGE("thread %X could not be spawned", t->id);
    }
}

bool StartHostThread(const char* name, std::function<void(X86Context&)> fn, std::function<void()> on_exit) {
    if (state::AbortRequested()) return false;
    std::string n = name ? name : "worker";
    ThreadRef t;
    bool reused = false;
    try {
        // Reuse a host-worker Thread object restored from the snapshot (its guest blocks are already restored in
        // memory), so repeated save/load cycles keep the object count and guest allocator stable.
        t = TakeRestoredHostWorker(n);
        if (t) {
            reused = true;
            t->suspend.store(0);
            t->exit_code = 0;
            t->priority = 0;
            {
                std::lock_guard<std::mutex> lock(t->apc_lock);
                t->apcs.clear();
            }
            t->ctx = nullptr;
        } else {
            t = std::make_shared<Thread>();
            t->id = g_next_id.fetch_add(4);
            if (!SetupGuestBlocks(*t, 0x20000, 0x100)) {
                LOGE("host thread %s: guest blocks allocation failed", n.c_str());
                return false;
            }
            t->host_worker = true;
            t->host_worker_claimed = true;
            t->name = n;
            Bind(t, t->ethread);
        }
    } catch (const std::exception& e) {
        LOGE("host thread %s setup failed: %s", n.c_str(), e.what());
        if (t && !reused) ReleaseUnstartedThread(*t);
        if (t && reused) t->host_worker_claimed = false;
        return false;
    }
    state::SpawnPendingBegin();
    bool spawned = Spawn([t, fn, n, reused, on_exit = std::move(on_exit)] {
        struct ExitGuard {
            std::function<void()> f;
            void run() {
                if (f) {
                    auto g = std::move(f);
                    g();
                }
            }
            ~ExitGuard() { run(); }
        } exit_guard{on_exit};
        t_current = t;
        NameHostThread(n.c_str());
        X86Context ctx;
        InitContext(*t, ctx);
        t->ctx = &ctx;
        bool registered = false;
        bool pending_done = false;
        try {
            state::HostWorkerBegin(ctx, n.c_str());
            registered = true;
            state::SpawnPendingEnd();
            pending_done = true;
            state::HostPausePoint(ctx);
            fn(ctx);
        } catch (const X86LoadAbort&) {
            LOGI("host thread %s stopped for load", n.c_str());
        } catch (const std::exception& e) {
            LOGE("host thread %s failed: %s", n.c_str(), e.what());
        } catch (...) {
            LOGE("host thread %s failed with an unknown exception", n.c_str());
        }
        if (!pending_done) state::SpawnPendingEnd();
        // Run exit cleanup before unregistering the participant so WaitUnwound guarantees flags are already cleared.
        exit_guard.run();
        t->ctx = nullptr;
        t->host_worker_claimed = false;
        if (registered) state::HostWorkerEnd(ctx);
        // Host workers have no guest handle: drop their pointer binding on exit so repeated load cycles do not
        // accumulate stale host-worker Thread objects in g_by_ptr/snapshots.
        UnbindObject(t.get());
        t_current.reset();
    });
    if (!spawned) {
        MarkExited(*t, 0xFFFFFFFFu);
        t->host_worker_claimed = false;
        if (!reused)
            ReleaseUnstartedThread(*t);
        else
            UnbindObject(t.get());
        state::SpawnPendingEnd();
        LOGE("host thread %s could not be spawned", n.c_str());
        return false;
    }
    return true;
}

bool PrepareHostThread(const char* name, std::function<void(X86Context&)> fn,
                       std::shared_ptr<HostThreadStart>& out, std::string* error, std::function<void()> on_exit) {
    if (state::AbortRequested()) return ThreadFail(error, "abort is still pending");
    std::string n = name ? name : "worker";
    ThreadRef t;
    try {
        t = TakePendingRestoredHostWorker(n);
        if (!t) return ThreadFail(error, "restored host worker '" + n + "' is missing from the snapshot");
    } catch (const std::exception& e) {
        return ThreadFail(error, std::string("host thread setup failed: ") + e.what());
    }
    auto start = std::make_shared<HostThreadStart>();
    start->t = t;
    start->fn = std::move(fn);
    start->on_exit = std::move(on_exit);
    start->name = n;
    start->gate = std::make_shared<HostThreadStart::Gate>();
    state::SpawnPendingBegin();
    bool spawned = Spawn([start] {
        auto gate = start->gate;
        {
            std::unique_lock<std::mutex> lock(gate->mu);
            gate->cv.wait(lock, [&] { return gate->released || gate->cancelled; });
            if (gate->cancelled) {
                lock.unlock();
                state::SpawnPendingEnd();
                start->t->host_worker_claimed = false;
                {
                    std::lock_guard<std::mutex> l(gate->mu);
                    gate->exited = true;
                }
                gate->cv.notify_all();
                return;
            }
        }
        struct ExitGuard {
            std::function<void()> f;
            void run() {
                if (f) {
                    auto g = std::move(f);
                    g();
                }
            }
            ~ExitGuard() { run(); }
        } exit_guard{start->on_exit};
        ThreadRef t = start->t;
        t_current = t;
        NameHostThread(start->name.c_str());
        X86Context ctx;
        InitContext(*t, ctx);
        t->ctx = &ctx;
        bool registered = false;
        bool pending_done = false;
        try {
            state::HostWorkerBegin(ctx, start->name.c_str());
            registered = true;
            state::SpawnPendingEnd();
            pending_done = true;
            state::HostPausePoint(ctx);
            start->fn(ctx);
        } catch (const X86LoadAbort&) {
            LOGI("host thread %s stopped for load", start->name.c_str());
        } catch (const std::exception& e) {
            LOGE("host thread %s failed: %s", start->name.c_str(), e.what());
        } catch (...) {
            LOGE("host thread %s failed with an unknown exception", start->name.c_str());
        }
        if (!pending_done) state::SpawnPendingEnd();
        exit_guard.run();
        t->ctx = nullptr;
        t->host_worker_claimed = false;
        if (registered) state::HostWorkerEnd(ctx);
        UnbindObject(t.get());
        t_current.reset();
    });
    if (!spawned) {
        state::SpawnPendingEnd();
        t->host_worker_claimed = false;
        return ThreadFail(error, "host thread " + n + " could not be spawned");
    }
    out = std::move(start);
    return true;
}

void CommitHostThread(std::shared_ptr<HostThreadStart> start) {
    if (!start || !start->gate) return;
    start->committed = true;
    std::lock_guard<std::mutex> lock(start->gate->mu);
    if (!start->gate->released && !start->gate->cancelled) {
        start->gate->released = true;
        start->gate->cv.notify_all();
    }
}

void CancelHostThread(std::shared_ptr<HostThreadStart> start) {
    if (!start || !start->gate) return;
    auto gate = start->gate;
    std::unique_lock<std::mutex> lock(gate->mu);
    if (gate->released) return;
    gate->cancelled = true;
    gate->cv.notify_all();
    gate->cv.wait(lock, [&] { return gate->exited; });
    if (start->t) start->t->host_worker_claimed = false;
}

void ReleaseUnstartedThread(Thread& t) {
    UnbindObject(&t);
    if (t.stack_top) mem::FreeStack(t.stack_top);
    if (t.kpcr) mem::FreeSystem(t.kpcr);
    if (t.ethread) mem::FreeSystem(t.ethread);
    t.stack_top = t.stack_size = t.kpcr = t.ethread = t.tls = 0;
    t.ctx = nullptr;
}

void ExitThread(uint32_t code) {
    Thread* t = Current();
    if (t) {
        LOGI("thread %X exits with %08X", t->id, code);
        MarkExited(*t, code);
        Unregister(t);
        X86Context* ctx = t->ctx;
        t->ctx = nullptr;
        if (ctx) state::GuestThreadEnd(*ctx);
    }
    t_current.reset();
#ifdef _WIN32
    ::ExitThread(code);
#else
    pthread_exit(nullptr);
#endif
}

void Resume(Thread& t) {
    std::lock_guard<std::mutex> lock(t.apc_lock);
    if (t.suspend > 0) t.suspend--;
    t.resume_cv.notify_all();
}

uint32_t Suspend(Thread& t) {
    uint32_t prev = uint32_t(t.suspend++);
    if (&t == Current()) SuspendPoint();
    return prev;
}

void SuspendPoint() {
    Thread* t = Current();
    if (!t) return;
    if (t->ctx) state::RestoreResumeBlocked(*t->ctx);
    if (t->suspend.load() <= 0) return;
    std::unique_lock<std::mutex> lock(t->apc_lock);
    while (t->suspend.load() > 0) {
        if (state::FastPending()) {
            if (state::AbortRequested()) throw X86LoadAbort{};
            if (t->ctx) {
                X86Context* c = t->ctx;
                lock.unlock();
                state::SuspendPauseCheck(*c);
                lock.lock();
            }
        }
        t->resume_cv.wait_for(lock, std::chrono::milliseconds(20));
    }
}

void QueueApc(Thread& t, uint32_t routine, uint32_t a1, uint32_t a2, uint32_t a3) {
    {
        std::lock_guard<std::mutex> lock(t.apc_lock);
        t.apcs.push_back({routine, a1, a2, a3});
    }
    std::lock_guard<std::mutex> lock(DispatchLock());
    SignalChanged();
}

bool RunApcs(Thread& t) {
    bool ran = false;
    for (;;) {
        std::array<uint32_t, 4> a;
        {
            std::lock_guard<std::mutex> lock(t.apc_lock);
            if (t.apcs.empty()) break;
            a = t.apcs.front();
            t.apcs.pop_front();
        }
        CallGuest(*t.ctx, a[0], {a[1], a[2], a[3]});
        ran = true;
    }
    return ran;
}

// M2 thread object extras and registry savestate ------------------------------------------------------------------

namespace {
constexpr uint32_t kThreadExtraFormat = 2;
constexpr uint32_t kMaxApcs = 65536;

ObjectRef MakeThreadObject() { return std::make_shared<Thread>(); }
const bool kThreadFactoryRegistered = (RegisterObjectFactory(ObjType::Thread, MakeThreadObject), true);
}  // namespace

void Thread::SaveExtra(state::SnapshotWriter& w) const {
    w.U32(kThreadExtraFormat);
    w.U32(id);
    w.U8(host_worker ? 1 : 0);
    w.U32(kpcr);
    w.U32(ethread);
    w.U32(stack_top);
    w.U32(stack_size);
    w.U32(tls);
    w.U32(exit_code);
    w.I32(priority);
    w.I32(suspend.load());
    std::deque<std::array<uint32_t, 4>> copy;
    {
        std::lock_guard<std::mutex> lock(const_cast<Thread*>(this)->apc_lock);
        copy = apcs;
    }
    w.U32(uint32_t(copy.size()));
    for (const auto& a : copy) {
        w.U32(a[0]);
        w.U32(a[1]);
        w.U32(a[2]);
        w.U32(a[3]);
    }
}

void Thread::ValidateExtra(state::SnapshotReader& r, const mem::GuestMemoryMap* map) const {
    auto committed = [&](uint32_t va, uint32_t size) {
        return map ? mem::IsRangeCommitted(*map, va, size) : mem::IsRangeCommitted(va, size);
    };
    uint32_t format = r.U32();
    if (format != kThreadExtraFormat) throw state::SnapshotError("thread object has an unsupported extra format");
    uint32_t tid = r.U32();
    if (!tid) throw state::SnapshotError("thread object has id 0");
    validated_id = tid;
    uint8_t hw = r.U8();
    if (hw > 1) throw state::SnapshotError("thread object has an invalid host_worker flag");
    validated_host_worker = hw != 0;
    if (hw && name.empty()) throw state::SnapshotError("host worker thread object has an empty name");
    uint32_t kpcr_v = r.U32();
    uint32_t ethread_v = r.U32();
    uint32_t stack_top_v = r.U32();
    uint32_t stack_size_v = r.U32();
    uint32_t tls_v = r.U32();
    (void)r.U32();  // exit_code
    (void)r.I32();  // priority
    int32_t suspend_count = r.I32();
    if (suspend_count < 0) throw state::SnapshotError("thread object has a negative suspend count");
    uint32_t apc_count = r.U32();
    if (apc_count > kMaxApcs) throw state::SnapshotError("thread object APC count exceeds limit");
    for (uint32_t i = 0; i < apc_count; i++) {
        uint32_t routine = r.U32();
        (void)r.U32();
        (void)r.U32();
        (void)r.U32();
        if (!routine || !dispatch::Find(routine))
            throw state::SnapshotError("thread object APC routine is not a valid guest function entry");
    }
    if (!kpcr_v || (kpcr_v & 3) || kpcr_v < mem::kSystemBase ||
        uint64_t(kpcr_v) + 0x400 > uint64_t(mem::kSystemBase) + mem::kSystemSize || !committed(kpcr_v, 0x400))
        throw state::SnapshotError("thread object kpcr is not a committed system block");
    if (!ethread_v || (ethread_v & 3) || ethread_v < mem::kSystemBase ||
        uint64_t(ethread_v) + 0x200 > uint64_t(mem::kSystemBase) + mem::kSystemSize || !committed(ethread_v, 0x200))
        throw state::SnapshotError("thread object ethread is not a committed system block");
    if (guest != ethread_v) throw state::SnapshotError("thread object guest field does not match ethread");
    if (stack_size_v < 0x10000 || stack_size_v > mem::kStackSize - 0x20000)
        throw state::SnapshotError("thread object stack_size is out of range");
    if (!stack_top_v || (stack_top_v & 3) || stack_top_v < mem::kStackBase ||
        stack_top_v > mem::kStackBase + mem::kStackSize || stack_top_v < stack_size_v ||
        stack_top_v - stack_size_v < mem::kStackBase)
        throw state::SnapshotError("thread object stack_top is out of range");
    if (!committed(stack_top_v - stack_size_v, stack_size_v))
        throw state::SnapshotError("thread object stack is not in committed memory");
    if (!tls_v || tls_v > stack_top_v || tls_v < mem::kStackBase || stack_top_v - tls_v > 0x100000)
        throw state::SnapshotError("thread object tls pointer is out of range");
    if (tls_v < stack_top_v && !committed(tls_v, stack_top_v - tls_v))
        throw state::SnapshotError("thread object TLS region is not in committed memory");
}

void Thread::LoadExtra(state::SnapshotReader& r) {
    (void)r.U32();  // format
    id = r.U32();
    validated_id = id;
    host_worker = r.U8() != 0;
    host_worker_claimed = false;
    kpcr = r.U32();
    ethread = r.U32();
    stack_top = r.U32();
    stack_size = r.U32();
    tls = r.U32();
    exit_code = r.U32();
    priority = r.I32();
    suspend.store(r.I32());
    uint32_t apc_count = r.U32();
    apcs.clear();
    for (uint32_t i = 0; i < apc_count; i++) {
        std::array<uint32_t, 4> a{};
        a[0] = r.U32();
        a[1] = r.U32();
        a[2] = r.U32();
        a[3] = r.U32();
        apcs.push_back(a);
    }
    ctx = nullptr;
    waiters.clear();
}

void Thread::PrepareDiscard() {
    {
        std::lock_guard<std::mutex> lock(StartLock());
        StartMap().erase(id);
    }
    ctx = nullptr;
    waiters.clear();
}

namespace {

constexpr uint32_t kThreadRegistryFormat = 1;
constexpr uint32_t kMaxThreads = 65536;

bool ThreadFail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

struct StartRow {
    uint32_t thread_id = 0, system_routine = 0, start_routine = 0, start_context = 0;
};

struct ThreadPending {
    bool prepared = false;
    uint32_t next_id = 0x10;
    std::vector<ThreadRef> threads;
    std::unordered_map<uint32_t, StartInfo> starts;
};
ThreadPending g_thread_pending;

}  // namespace

void SaveThreadRegistry(state::SnapshotWriter& w) {
    std::vector<ThreadRef> threads;
    {
        std::lock_guard<std::mutex> lock(g_threads_lock);
        threads = g_threads;
    }
    std::vector<StartRow> starts;
    {
        std::lock_guard<std::mutex> lock(StartLock());
        for (auto& [id, si] : StartMap())
            starts.push_back({id, si.system_routine, si.start_routine, si.start_context});
        std::sort(starts.begin(), starts.end(), [](const StartRow& a, const StartRow& b) { return a.thread_id < b.thread_id; });
    }
    w.U32(kThreadRegistryFormat);
    w.U32(g_next_id.load());
    w.U32(uint32_t(threads.size()));
    for (auto& t : threads) w.U32(t->id);
    w.U32(uint32_t(starts.size()));
    for (auto& s : starts) {
        w.U32(s.thread_id);
        w.U32(s.system_routine);
        w.U32(s.start_routine);
        w.U32(s.start_context);
    }
}

bool ValidateThreadRegistry(state::SnapshotReader& r, const std::vector<uint32_t>& thread_object_ids, std::string* error,
                            std::vector<uint32_t>* active_thread_ids, std::vector<uint32_t>* start_thread_ids,
                            const std::vector<uint32_t>* host_worker_thread_ids) {
    try {
        std::unordered_set<uint32_t> host_workers;
        if (host_worker_thread_ids)
            for (uint32_t id : *host_worker_thread_ids) host_workers.insert(id);
        uint32_t format = r.U32();
        if (format != kThreadRegistryFormat) return ThreadFail(error, "thread registry: unsupported format");
        uint32_t next_id = r.U32();
        if (next_id < 0x10 || (next_id & 3)) return ThreadFail(error, "thread registry: invalid next thread id");
        std::unordered_set<uint32_t> objects;
        for (uint32_t id : thread_object_ids) {
            if (!id || id >= next_id) return ThreadFail(error, "thread registry: Thread object id is out of range");
            if (!objects.insert(id).second) return ThreadFail(error, "thread registry: duplicate Thread object id");
        }
        uint32_t active_count = r.U32();
        if (active_count > kMaxThreads) return ThreadFail(error, "thread registry: active thread count exceeds limit");
        std::unordered_set<uint32_t> active;
        std::vector<uint32_t> active_list;
        for (uint32_t i = 0; i < active_count; i++) {
            uint32_t id = r.U32();
            if (!objects.count(id)) return ThreadFail(error, "thread registry: active thread is not a Thread object");
            if (host_workers.count(id))
                return ThreadFail(error, "thread registry: host worker Thread cannot be an active guest thread");
            if (!active.insert(id).second) return ThreadFail(error, "thread registry: duplicate active thread id");
            if (id >= next_id) return ThreadFail(error, "thread registry: thread id is not below next id");
            active_list.push_back(id);
        }
        uint32_t start_count = r.U32();
        if (start_count > kMaxThreads) return ThreadFail(error, "thread registry: start info count exceeds limit");
        std::unordered_set<uint32_t> starts;
        std::vector<uint32_t> start_list;
        for (uint32_t i = 0; i < start_count; i++) {
            uint32_t id = r.U32();
            uint32_t system_routine = r.U32(), start_routine = r.U32();
            (void)r.U32();
            if (!objects.count(id)) return ThreadFail(error, "thread registry: start info references a non-Thread object");
            if (host_workers.count(id))
                return ThreadFail(error, "thread registry: host worker Thread cannot have start info");
            if (id >= next_id) return ThreadFail(error, "thread registry: start info id is out of range");
            if (!starts.insert(id).second) return ThreadFail(error, "thread registry: duplicate start info");
            if (!system_routine && !start_routine)
                return ThreadFail(error, "thread registry: start info has no entry routine");
            if ((system_routine && !dispatch::InCode(system_routine)) || (start_routine && !dispatch::InCode(start_routine)))
                return ThreadFail(error, "thread registry: start info routine is outside code range");
            start_list.push_back(id);
        }
        if (!r.AtEnd()) return ThreadFail(error, "thread registry: trailing bytes");
        if (active_thread_ids) *active_thread_ids = std::move(active_list);
        if (start_thread_ids) *start_thread_ids = std::move(start_list);
        return true;
    } catch (const state::SnapshotError& e) {
        return ThreadFail(error, std::string("thread registry: ") + e.what());
    }
}

bool PrepareThreadRegistry(state::SnapshotReader& r, std::string* error) {
    RollbackThreadRegistry();
    std::vector<uint32_t> thread_object_ids;
    std::unordered_map<uint32_t, ThreadRef> pending_by_id;
    for (uint32_t id = 1, n = PendingObjectCount(); id <= n; id++) {
        ObjectRef o = PendingObjectById(id);
        if (o && o->type == ObjType::Thread) {
            auto t = std::static_pointer_cast<Thread>(o);
            thread_object_ids.push_back(t->id);
            pending_by_id[t->id] = t;
        }
    }
    {
        state::SnapshotReader check = r;
        if (!ValidateThreadRegistry(check, thread_object_ids, error)) return false;
    }
    try {
        (void)r.U32();
        uint32_t next_id = r.U32();
        uint32_t active_count = r.U32();
        std::vector<uint32_t> active_ids(active_count);
        for (auto& id : active_ids) id = r.U32();
        uint32_t start_count = r.U32();
        std::vector<StartRow> starts(start_count);
        for (auto& s : starts) {
            s.thread_id = r.U32();
            s.system_routine = r.U32();
            s.start_routine = r.U32();
            s.start_context = r.U32();
        }
        if (!r.AtEnd()) return ThreadFail(error, "thread registry: trailing bytes");
        ThreadPending plan;
        plan.next_id = next_id;
        for (uint32_t id : active_ids) {
            auto it = pending_by_id.find(id);
            if (it == pending_by_id.end()) return ThreadFail(error, "thread registry: restored active thread is missing");
            if (it->second->host_worker)
                return ThreadFail(error, "thread registry: host worker Thread cannot be an active guest thread");
            plan.threads.push_back(it->second);
        }
        for (auto& s : starts)
            plan.starts[s.thread_id] = StartInfo{s.system_routine, s.start_routine, s.start_context};
        plan.prepared = true;
        g_thread_pending = std::move(plan);
        return true;
    } catch (const state::SnapshotError& e) {
        return ThreadFail(error, std::string("thread registry: ") + e.what());
    }
}

void CommitThreadRegistry() {
    if (!g_thread_pending.prepared) return;
    ThreadPending plan = std::move(g_thread_pending);
    g_thread_pending = ThreadPending{};
    PrepareThreadsForRestore();
    {
        std::lock_guard<std::mutex> lock(g_threads_lock);
        g_threads = std::move(plan.threads);
    }
    g_next_id.store(plan.next_id);
    {
        std::lock_guard<std::mutex> lock(StartLock());
        StartMap() = std::move(plan.starts);
    }
}

void RollbackThreadRegistry() { g_thread_pending = ThreadPending{}; }

bool RestoreThreadRegistry(state::SnapshotReader& r, std::string* error) {
    if (!PrepareThreadRegistry(r, error)) return false;
    CommitThreadRegistry();
    return true;
}

void PrepareThreadsForRestore() {
    {
        std::lock_guard<std::mutex> lock(g_threads_lock);
        g_threads.clear();
    }
    {
        std::lock_guard<std::mutex> lock(StartLock());
        StartMap().clear();
    }
    g_next_id.store(0x10);
}

namespace {

struct GuestThreadStart {
    struct Gate {
        std::mutex mu;
        std::condition_variable cv;
        bool released = false;
        bool cancelled = false;
        bool exited = false;
    };
    ThreadRef t;
    state::SavedGuestState saved;
    bool prestart = false;
    std::string name;
    std::shared_ptr<Gate> gate;
};

std::vector<std::shared_ptr<GuestThreadStart>> g_guest_starts;

}  // namespace

void CancelRestoredThreads() {
    auto starts = std::move(g_guest_starts);
    g_guest_starts.clear();
    for (auto& start : starts) {
        if (!start || !start->gate) continue;
        auto gate = start->gate;
        std::unique_lock<std::mutex> lock(gate->mu);
        if (gate->released) continue;
        gate->cancelled = true;
        gate->cv.notify_all();
        gate->cv.wait(lock, [&] { return gate->exited; });
    }
}

bool PrepareRestoredThreads(const std::vector<state::SavedGuestState>& guests, std::string* error) {
    CancelRestoredThreads();
    std::unordered_map<uint32_t, const state::SavedGuestState*> by_id;
    for (const auto& g : guests) {
        if (!by_id.emplace(g.thread_id, &g).second) return ThreadFail(error, "restored guest state has a duplicate thread id");
    }
    std::vector<ThreadRef> threads;
    std::unordered_map<uint32_t, StartInfo> starts;
    if (g_thread_pending.prepared) {
        threads = g_thread_pending.threads;
        starts = g_thread_pending.starts;
    } else {
        {
            std::lock_guard<std::mutex> lock(g_threads_lock);
            threads = g_threads;
        }
        {
            std::lock_guard<std::mutex> lock(StartLock());
            starts = StartMap();
        }
    }
    // Pre-validate every restored thread before spawning any OS thread.
    for (auto& t : threads) {
        auto it = by_id.find(t->id);
        if (it == by_id.end()) return ThreadFail(error, "restored thread " + std::to_string(t->id) + " has no saved guest state");
        const state::SavedGuestState& saved = *it->second;
        bool prestart = saved.kind == uint32_t(state::SavedGuestKind::Prestart);
        if (prestart && !starts.count(t->id))
            return ThreadFail(error, "restored prestart thread " + std::to_string(t->id) + " has no start info");
        if (!prestart && starts.count(t->id))
            return ThreadFail(error, "restored non-prestart thread " + std::to_string(t->id) + " still has start info");
    }
    for (const auto& g : guests) {
        bool active = false;
        for (auto& t : threads)
            if (t->id == g.thread_id) active = true;
        if (!active) return ThreadFail(error, "saved guest state references a thread that is not active");
    }

    std::vector<std::shared_ptr<GuestThreadStart>> prepared;
    for (auto& t : threads) {
        const state::SavedGuestState& saved = *by_id[t->id];
        auto start = std::make_shared<GuestThreadStart>();
        start->t = t;
        start->saved = saved;
        start->prestart = saved.kind == uint32_t(state::SavedGuestKind::Prestart);
        start->name = saved.name.empty() ? ("guest " + std::to_string(t->id)) : saved.name;
        start->gate = std::make_shared<GuestThreadStart::Gate>();
        state::SpawnPendingBegin();
        bool spawned = Spawn([start] {
            auto gate = start->gate;
            {
                std::unique_lock<std::mutex> lock(gate->mu);
                gate->cv.wait(lock, [&] { return gate->released || gate->cancelled; });
                if (gate->cancelled) {
                    lock.unlock();
                    state::SpawnPendingEnd();
                    {
                        std::lock_guard<std::mutex> l(gate->mu);
                        gate->exited = true;
                    }
                    gate->cv.notify_all();
                    return;
                }
            }
            ThreadRef t = start->t;
            const state::SavedGuestState& saved = start->saved;
            bool prestart = start->prestart;
            const std::string& n = start->name;
            t_current = t;
            NameHostThread(n.c_str());
            X86Context ctx;
            state::PrepareGuestContext(ctx, saved);
            t->ctx = &ctx;
            bool registered = false;
            bool pending_done = false;
            uint32_t code = 0xFFFFFFFFu;
            try {
                state::GuestThreadBegin(ctx, n.c_str(), t->id);
                registered = true;
                state::SpawnPendingEnd();
                pending_done = true;
                state::RestoreResumeBegin(ctx);
                if (prestart) {
                    if (t->suspend.load() > 0) {
                        {
                            std::lock_guard<std::mutex> lock(StartLock());
                            if (!StartMap().count(t->id)) throw std::runtime_error("prestart thread has no start info");
                        }
                        state::RestoreResumeAck(ctx);
                        std::unique_lock<std::mutex> lock(t->apc_lock);
                        while (t->suspend.load() > 0) {
                            if (state::FastPending()) {
                                lock.unlock();
                                state::PrestartPauseCheck(ctx);
                                lock.lock();
                            }
                            t->resume_cv.wait_for(lock, std::chrono::milliseconds(20));
                        }
                    }
                    StartInfo si{};
                    {
                        std::lock_guard<std::mutex> lock(StartLock());
                        auto it = StartMap().find(t->id);
                        if (it == StartMap().end()) throw std::runtime_error("prestart thread has no start info");
                        si = it->second;
                        StartMap().erase(it);
                    }
                    LOGI("thread %X starts at %08X (%08X, %08X) [restored prestart]", t->id,
                         si.system_routine ? si.system_routine : si.start_routine, si.start_routine, si.start_context);
                    if (si.system_routine) {
                        uint32_t args[2] = {si.start_routine, si.start_context};
                        code = state::RunGuestRoot(ctx, g_base, si.system_routine, args, 2);
                    } else {
                        uint32_t arg = si.start_context;
                        code = state::RunGuestRoot(ctx, g_base, si.start_routine, &arg, 1);
                    }
                    state::RestoreResumeAck(ctx);
                } else {
                    code = state::RunSavedGuest(ctx, g_base, saved);
                }
            } catch (const X86LoadAbort&) {
                if (registered)
                    state::RestoreResumeFail(ctx, "restored thread aborted before acknowledging resume");
                else
                    state::RestoreResumeFailGlobal("restored thread aborted before acknowledging resume");
                code = 0xFFFFFFFFu;
                LOGI("restored thread %X aborted for load", t->id);
            } catch (const std::exception& e) {
                if (registered)
                    state::RestoreResumeFail(ctx, e.what());
                else
                    state::RestoreResumeFailGlobal(e.what());
                code = 0xFFFFFFFEu;
                LOGE("restored thread %X failed: %s", t->id, e.what());
            } catch (...) {
                if (registered)
                    state::RestoreResumeFail(ctx, "restored thread failed with an unknown exception");
                else
                    state::RestoreResumeFailGlobal("restored thread failed with an unknown exception");
                code = 0xFFFFFFFEu;
                LOGE("restored thread %X failed with an unknown exception", t->id);
            }
            if (!pending_done) state::SpawnPendingEnd();
            LOGI("restored thread %X returned %08X", t->id, code);
            MarkExited(*t, code);
            Unregister(t.get());
            t->ctx = nullptr;
            if (registered) state::GuestThreadEnd(ctx);
            t_current.reset();
        });
        if (!spawned) {
            state::SpawnPendingEnd();
            // Cancel any already prepared threads so no pending spawn or OS thread remains.
            for (auto& p : prepared) {
                auto gate = p->gate;
                std::unique_lock<std::mutex> lock(gate->mu);
                if (gate->released) continue;
                gate->cancelled = true;
                gate->cv.notify_all();
                gate->cv.wait(lock, [&] { return gate->exited; });
            }
            return ThreadFail(error, "restored thread " + std::to_string(t->id) + " could not be spawned");
        }
        prepared.push_back(std::move(start));
    }
    g_guest_starts = std::move(prepared);
    return true;
}

void CommitRestoredThreads() {
    auto starts = std::move(g_guest_starts);
    g_guest_starts.clear();
    for (auto& start : starts) {
        if (!start || !start->gate) continue;
        std::lock_guard<std::mutex> lock(start->gate->mu);
        if (!start->gate->released && !start->gate->cancelled) {
            start->gate->released = true;
            start->gate->cv.notify_all();
        }
    }
}

void ClearRestoredThreadRegistry() {
    {
        std::lock_guard<std::mutex> lock(g_threads_lock);
        g_threads.clear();
    }
    {
        std::lock_guard<std::mutex> lock(StartLock());
        StartMap().clear();
    }
    g_thread_pending = ThreadPending{};
}

bool StartRestoredThreads(const std::vector<state::SavedGuestState>& guests, std::string* error) {
    if (!PrepareRestoredThreads(guests, error)) return false;
    CommitRestoredThreads();
    return true;
}

}  // namespace kernel
