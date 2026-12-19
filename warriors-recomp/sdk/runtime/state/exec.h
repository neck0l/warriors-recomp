#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "cpu/x86_ops.h"
#include "state/snapshot.h"

namespace mem {
struct GuestMemoryMap;
}

// M1 execution control: safepoint parking, pause/quiesce barrier, load-abort unwinding, per-thread SEH frame-base
// adoption, kernel call recording and the resume trampoline that rebuilds the guest call chain from the guest stack.
namespace dispatch {
X86Func* Find(uint32_t guest);
X86Func* FindResumeBody(uint32_t pc);  // exact resume point -> canonical generated body, null if none
// exact (point, owner function) -> body; preferred_function == 0 selects the canonical owner
X86Func* FindResumeOwner(uint32_t pc, uint32_t preferred_function);
bool FindResume(uint32_t pc, uint32_t& function, X86Func*& body);
bool InCode(uint32_t va);
bool Init();  // false when the generated code tables fail validation
// binds tables linked into a synthetic test executable (the normal Windows runtime resolves the DLL's tables in Load)
void SetEmbeddedTables(const X86FuncMapping* maps, const X86ResumeMapping* ranges, const uint32_t* conts, uint32_t code_lo,
                       uint32_t code_hi, uint32_t entry, uint32_t image_lo, uint32_t image_hi, uint32_t kthunk,
                       uint32_t build_stamp);
}  // namespace dispatch

namespace state {

struct SehFrame {
    uint32_t function = 0;  // generated function entry VA
    uint32_t frame = 0;     // guest esp at that function's entry
};

// How a saved guest thread continues on load.
enum class SavedGuestKind : uint32_t {
    GuestSafepoint = 0,  // ctx.pc is a safepoint VA
    KernelWait = 1,      // replay pending_kernel at ctx.esp
    HostWait = 2,        // replay pending_host_call (HLE wait descriptor) at ctx.esp
    Prestart = 3,        // thread has not entered guest code yet (spawned, waiting to start)
};

struct SavedGuestState {
    std::string name;
    uint32_t thread_id = 0;
    X86Context ctx{};             // ctx.host is null; ctx.last_ret is preserved but cleared on resume
    uint32_t pending_kernel = 0;  // nonzero: replay this pure blocking kernel export at ctx.esp
    uint32_t pending_kernel_return_pc = 0;  // guest return address at [ctx.esp] for pending_kernel
    int64_t pending_kernel_remaining_ns = 0;  // KernelWait: remaining timeout in ns; -1 when the wait has no deadline
    uint32_t resume_function = 0; // owning generated function entry for ctx.pc (overlapping bodies)
    uint32_t kind = 0;            // SavedGuestKind
    uint32_t pending_host_call = 0;      // stable HLE host-wait id (SavedGuestKind::HostWait)
    int64_t host_wait_remaining_ns = 0;  // remaining relative timeout at snapshot time
    uint32_t host_wait_return_pc = 0;    // guest return address consumed by the replayed HLE call
    std::vector<SehFrame> seh;    // active SEH frame bases, outer -> inner
};

enum class ParkKind : uint8_t { None, GuestSafepoint, KernelWait, Suspend, Prestart, HostWorker };

struct KernelCall {
    uint32_t ordinal = 0;
    uint32_t entry_esp = 0;
    bool safe = false;
};

// Explicit descriptor for a blocking wait performed inside an HLE override (not a recorded kernel call). It lets a
// paused thread be snapshotted and replayed after load instead of being rejected as an unrecorded host wait.
struct HostWaitState {
    uint32_t id = 0;            // stable host-wait id
    X86Context entry_ctx{};     // context at HLE function entry (host == null)
    uint32_t return_pc = 0;     // guest return address at [entry_ctx.esp]
    int64_t deadline_ns = 0;    // steady_clock deadline in ns (INT64_MAX for infinite)
    bool active = false;
};

struct Participant {
    void* exec = nullptr;
    bool is_guest = false;
    bool active = false;
    bool parked = false;
    ParkKind kind = ParkKind::None;
    uint64_t id = 0;
    std::string name;
};

struct ExecState {
    X86Context* ctx = nullptr;
    uint32_t thread_id = 0;
    int call_defer = 0;  // nested host->guest CallGuest / host override depth; safepoints defer while > 0
    int host_override_depth = 0;  // subset of call_defer from HostOverrideScope wrappers (abort unwinds through RAII)
    std::vector<KernelCall> kernel_stack;
    std::vector<SehFrame> seh_stack;    // active SEH frames on the current host stack
    std::vector<SehFrame> resume_seh;   // saved active frames waiting to be re-entered by the trampoline
    bool resume_active = false;
    int suppress_adopt = 0;
    // one-shot adoption permission for the generated function entry being re-entered by the trampoline; prevents a
    // nested call to a recursive SEH function from adopting an outer saved frame
    uint32_t adopt_fn = 0;
    ParkKind park_kind = ParkKind::None;
    bool park_resumable = false;
    uint32_t park_function = 0;
    HostWaitState host_wait;
    // Current replay-safe kernel wait deadline (set by WaitFor / KeDelayExecutionThread / KeStallExecutionProcessor so
    // a snapshot taken while parked records the remaining timeout instead of replaying the original full delay).
    bool kernel_wait_timed = false;
    int64_t kernel_wait_deadline_ns = 0;
    // Replay override: when set, the replayed kernel wait uses this remaining duration instead of its original args.
    bool kernel_wait_replay_override = false;
    int64_t kernel_wait_replay_remaining_ns = 0;
    // Restore handshake: this thread has not yet acknowledged its initial resume (or reported failure).
    bool restore_resume_pending = false;
    Participant part;
    KernelCall* current_kernel() { return kernel_stack.empty() ? nullptr : &kernel_stack.back(); }
};

inline constexpr int64_t kMaxKernelWaitRemainingNs = 10ll * 365 * 24 * 3600 * 1000000000ll;

// Scoped kernel wait deadline tracking (nested scopes restore the previous deadline).
struct KernelWaitDeadlineScope {
    ExecState* es = nullptr;
    bool prev_timed = false;
    int64_t prev_deadline = 0;
    KernelWaitDeadlineScope(X86Context* ctx, bool timed, int64_t deadline_ns);
    ~KernelWaitDeadlineScope();
    KernelWaitDeadlineScope(const KernelWaitDeadlineScope&) = delete;
    KernelWaitDeadlineScope& operator=(const KernelWaitDeadlineScope&) = delete;
};
// During kernel-wait replay, returns true and the remaining duration in ns when the replay should override the
// original timeout arguments.
bool KernelWaitReplayRemaining(X86Context& ctx, int64_t& remaining_ns);

// Restore resume handshake. RestoreGameState begins a session for the expected restored guest threads; each restored
// thread reports success (RestoreResumeAck) or failure (RestoreResumeFail) for its initial resume. WaitRestoreResume
// returns false on any failure or timeout. RestoreResumeBlocked acknowledges a thread that has safely entered a
// blocking wait (so a long/infinite wait does not hold up the restore result).
void BeginRestoreResume(uint32_t expected_threads);
void RestoreResumeBegin(X86Context& ctx);
void RestoreResumeAck(X86Context& ctx);
void RestoreResumeBlocked(X86Context& ctx);
void RestoreResumeFail(X86Context& ctx, const std::string& error);
void RestoreResumeFailGlobal(const std::string& error);
bool WaitRestoreResume(uint32_t timeout_ms, std::string* error);
void CancelRestoreResume();

// Per-context state stored in ctx.host (allocated lazily for raw contexts; created by GuestThreadBegin/HostWorkerBegin).
ExecState& EnsureExec(X86Context& ctx);
ExecState* FindExec(X86Context* ctx);
void DestroyExecIfUnregistered(X86Context& ctx);

bool KernelReplaySafe(uint32_t ordinal);
bool FastPending();
bool NestedCallActive(X86Context* ctx);
// Diagnostic/test helper: number of active non-guest host workers, optionally filtered by exact name.
uint32_t HostWorkerCount(const char* name = nullptr);

// Controller barrier. Sequence: RequestPause -> WaitQuiesced -> collect state/snapshot -> either ResumeFromPause,
// or RequestAbort -> WaitUnwound -> FinishAbort -> spawn restored threads.
// WaitQuiesced is always bounded by timeout_ms: a thread blocked in a long/blocking host override wrapper defers
// pause until the wrapper returns, so WaitQuiesced returns false instead of deadlocking; RequestAbort still unwinds
// through the wrapper's HostOverrideScope RAII immediately.
bool RequestPause();
bool WaitQuiesced(uint32_t timeout_ms = 5000);
void ResumeFromPause();
void RequestAbort();
bool WaitUnwound(uint32_t timeout_ms = 5000);
void FinishAbort();
bool PauseRequested();
bool AbortRequested();
uint64_t PauseEpoch();
uint64_t AbortEpoch();

// Guest threads. SpawnPendingBegin/End bracket a thread from spawn request until its participant is registered so a
// pause barrier requested concurrently with spawning waits for the new participant's first park too.
void SpawnPendingBegin();
void SpawnPendingEnd();
void GuestThreadBegin(X86Context& ctx, const char* name, uint32_t thread_id = 0);
void GuestThreadEnd(X86Context& ctx);
uint32_t RunGuestRoot(X86Context& ctx, uint8_t* base, uint32_t fn, const uint32_t* args, size_t count);

// Nested host->guest CallGuest guard: safepoints defer while call_defer > 0, so a host callback frame under guest
// code is never snapshotted mid-call. Host override wrappers that call generated bodies directly (__imp__sub_*,
// GUEST_ORIG, HLE_WRAP, Original) must hold a HostOverrideScope for the same reason: a snapshot parked inside that
// generated body would resume at its safepoint and skip the wrapper's remaining host post-code. Pause is deferred
// for the whole wrapped call (WaitQuiesced is bounded and returns false if the wrapper blocks too long); load abort
// still unwinds through the wrapper RAII immediately.
void NestedCallEnter(X86Context& ctx);
void NestedCallLeave(X86Context& ctx);

struct HostOverrideScope {
    X86Context& ctx;
    explicit HostOverrideScope(X86Context& c) : ctx(c) {
        EnsureExec(c).host_override_depth++;
        NestedCallEnter(c);
    }
    ~HostOverrideScope() {
        if (auto* es = FindExec(&ctx)) {
            if (es->host_override_depth > 0) es->host_override_depth--;
        }
        NestedCallLeave(ctx);
    }
    HostOverrideScope(const HostOverrideScope&) = delete;
    HostOverrideScope& operator=(const HostOverrideScope&) = delete;
};

// Explicit replayable host waits (HLE overrides that block on host time/events).
// A replay handler receives the HLE entry context and must complete the HLE call (set eax/esp/last_ret, e.g. via
// kernel::Return) after waiting at most remaining_ns. It must register its own HostWaitScope if it can block again.
using HostWaitReplayFn = void (*)(X86Context& ctx, uint8_t* base, int64_t remaining_ns);
bool RegisterHostWaitHandler(uint32_t id, HostWaitReplayFn fn);
bool HasHostWaitHandler(uint32_t id);
bool ReplayHostWait(uint32_t id, X86Context& ctx, uint8_t* base, int64_t remaining_ns);
inline constexpr uint32_t kHostWaitD3DBlockUntilVBlank = 0x44334256u;  // "D3BV"

// Host wait timeouts are finite non-negative nanoseconds, clamped to kMaxHostWaitNs. Negative timeouts are rejected
// with std::invalid_argument instead of being interpreted as infinite.
inline constexpr int64_t kMaxHostWaitNs = 24ll * 60 * 60 * 1000000000ll;  // 24 hours
int64_t NormalizeHostWaitTimeout(int64_t timeout_ns);

struct HostWaitScope {
    ExecState& es;
    HostWaitState prev;
    bool had_prev = false;
    HostWaitScope(X86Context& ctx, uint32_t id, int64_t timeout_ns);
    ~HostWaitScope();
    HostWaitScope(const HostWaitScope&) = delete;
    HostWaitScope& operator=(const HostWaitScope&) = delete;
};
int64_t HostWaitRemainingNs(X86Context& ctx);

// Snapshot state capture (only valid while quiesced after RequestPause) and trampoline resume
bool CollectGuestStates(std::vector<SavedGuestState>& out, std::string* error = nullptr);
void PrepareGuestContext(X86Context& dst, const SavedGuestState& saved);
// Runs a saved guest state on the current thread; the caller must have called GuestThreadBegin(ctx, ...) first.
uint32_t RunSavedGuest(X86Context& ctx, uint8_t* base, const SavedGuestState& saved);
uint32_t ResumeSaved(X86Context& ctx, uint8_t* base, const SavedGuestState& saved);

// THRD chunk serialization (SavedGuestState vector). When map is non-null, guest stack/fs/SEH addresses are
// validated against that snapshot memory map instead of the live commit map.
void WriteGuestStates(SnapshotWriter& w, const std::vector<SavedGuestState>& states);
bool ValidateGuestStates(SnapshotReader& r, std::string* error = nullptr, const mem::GuestMemoryMap* map = nullptr);
bool ReadGuestStates(SnapshotReader& r, std::vector<SavedGuestState>& out, std::string* error = nullptr,
                     const mem::GuestMemoryMap* map = nullptr);

// Parking points
void KernelWaitPauseCheck(X86Context* ctx);
void SuspendPauseCheck(X86Context& ctx);
void PrestartPauseCheck(X86Context& ctx);
void HostPausePoint(X86Context& ctx);
// Host worker pause point that remains parked for the barrier while servicing control requests (render thread
// capture/restore/flush). service() is called periodically while paused; it must not block indefinitely. Returning
// false from service leaves the pause point so the worker can shut down.
void HostPauseService(X86Context& ctx, const std::function<bool()>& service);
void HostWorkerBegin(X86Context& ctx, const char* name);
void HostWorkerEnd(X86Context& ctx);
// Spawns a detached non-guest host worker that participates in the pause barrier (HostPausePoint) and unwinds on
// load abort. Returns false if the OS thread could not be created.
bool StartHostWorkerThread(const char* name, std::function<void(X86Context&)> fn);
// Two-phase host worker start for transactional restore: Prepare creates the OS thread paused on a gate (fallible,
// pre-commit), Commit releases it (non-fallible, post-commit), Cancel stops a prepared thread that was never released.
struct HostWorkerStart;
bool PrepareHostWorkerThread(const char* name, std::function<void(X86Context&)> fn,
                             std::shared_ptr<HostWorkerStart>& out);
void CommitHostWorkerThread(std::shared_ptr<HostWorkerStart> start);
void CancelHostWorkerThread(std::shared_ptr<HostWorkerStart> start);

struct SuppressAdopt {
    ExecState& es;
    explicit SuppressAdopt(ExecState& e) : es(e) { es.suppress_adopt++; }
    ~SuppressAdopt() { es.suppress_adopt--; }
    SuppressAdopt(const SuppressAdopt&) = delete;
    SuppressAdopt& operator=(const SuppressAdopt&) = delete;
};

AbiFingerprint CurrentAbiFingerprint();

// Guest TSC baseline (cpu/dispatch.cpp)
uint64_t RdtscValue();
void RestoreRdtscValue(uint64_t ticks);

}  // namespace state
