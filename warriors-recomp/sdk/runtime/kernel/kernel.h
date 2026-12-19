#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/memory.h"
#include "state/snapshot.h"

namespace state {
struct SavedGuestState;
}

namespace kernel {

// NTSTATUS values the kernel hands back
enum : uint32_t {
    kSuccess = 0x00000000,
    kWait0 = 0x00000000,
    kAbandoned = 0x00000080,
    kUserApc = 0x000000C0,
    kAlerted = 0x00000101,
    kTimeout = 0x00000102,
    kPending = 0x00000103,
    kObjectNameExists = 0x40000000,
    kNoMoreFiles = 0x80000006,
    kUnsuccessful = 0xC0000001,
    kNotImplemented = 0xC0000002,
    kInvalidHandle = 0xC0000008,
    kInvalidParameter = 0xC000000D,
    kNoSuchFile = 0xC000000F,
    kEndOfFile = 0xC0000011,
    kNoMemory = 0xC0000017,
    kAccessDenied = 0xC0000022,
    kBufferTooSmall = 0xC0000023,
    kObjectTypeMismatch = 0xC0000024,
    kObjectNameInvalid = 0xC0000033,
    kObjectNameNotFound = 0xC0000034,
    kObjectNameCollision = 0xC0000035,
    kObjectPathNotFound = 0xC000003A,
    kMutantNotOwned = 0xC0000046,
    kSemaphoreLimitExceeded = 0xC0000047,
    kNotADirectory = 0xC0000103,
    kFileIsADirectory = 0xC00000BA,
    kNotSupported = 0xC00000BB,
    kDeviceNotConnected = 0xC000009D,
    kCannotDelete = 0xC0000121,
};

extern uint8_t* g_base;

template <typename T>
inline T& G(uint32_t va) {
    return *reinterpret_cast<T*>(g_base + va);
}
inline uint32_t R32(uint32_t va) {
    uint32_t v;
    std::memcpy(&v, g_base + va, 4);
    return v;
}
inline void W32(uint32_t va, uint32_t v) { std::memcpy(g_base + va, &v, 4); }
inline uint16_t R16(uint32_t va) {
    uint16_t v;
    std::memcpy(&v, g_base + va, 2);
    return v;
}
inline void W16(uint32_t va, uint16_t v) { std::memcpy(g_base + va, &v, 2); }
inline uint64_t R64(uint32_t va) {
    uint64_t v;
    std::memcpy(&v, g_base + va, 8);
    return v;
}
inline void W64(uint32_t va, uint64_t v) { std::memcpy(g_base + va, &v, 8); }
inline void* HostPtr(uint32_t va) { return g_base + va; }

// ANSI_STRING / OBJECT_STRING: USHORT Length, USHORT MaximumLength, PCHAR Buffer
std::string ReadAnsiString(uint32_t str);
std::string ReadCString(uint32_t va, size_t max = 4096);

// stdcall argument access for host implementations of guest functions
struct Args {
    X86Context& ctx;
    uint32_t operator[](int i) const { return R32(ctx.esp + 4 + 4 * uint32_t(i)); }
};
inline void Return(X86Context& ctx, uint32_t value, int stack_args) {
    ctx.last_ret = R32(ctx.esp);
    ctx.eax = value;
    ctx.esp += 4 + 4 * uint32_t(stack_args);
}

// runs guest code from the host on the current guest thread
uint32_t CallGuest(X86Context& ctx, uint32_t fn, const uint32_t* args, size_t count);
inline uint32_t CallGuest(X86Context& ctx, uint32_t fn, std::initializer_list<uint32_t> args) {
    return CallGuest(ctx, fn, args.begin(), args.size());
}

// objects
enum class ObjType : uint8_t { Event, Semaphore, Mutant, Timer, Thread, File, SymLink, Device, Queue, Other };

struct Waiter;

struct Object {
    ObjType type;
    uint32_t guest = 0;  // body in guest memory, dispatcher header first for waitables
    // dispatcher state, protected by the dispatcher lock
    int32_t signal = 0;
    int32_t limit = 0;
    bool notification = false;  // manual reset event or notification timer
    uint32_t owner = 0;         // mutant owner thread
    uint32_t recursion = 0;
    std::vector<Waiter*> waiters;  // Waits blocked on it
    std::string name;
    explicit Object(ObjType t) : type(t) {}
    virtual ~Object() = default;
    // M2 savestate hooks. Core fields are serialized by objects.cpp; subclasses add their own fields. ValidateExtra
    // must consume exactly the bytes SaveExtra writes without side effects; LoadExtra applies them.
    virtual void SaveExtra(state::SnapshotWriter&) const {}
    virtual void ValidateExtra(state::SnapshotReader&, const mem::GuestMemoryMap*) const {}
    virtual void LoadExtra(state::SnapshotReader&) {}
    // Called before old kernel objects are discarded for a load: File closes its handle and disables
    // delete_on_close so destroying the old object cannot delete restored files; Thread drops its ctx pointer.
    virtual void PrepareDiscard() {}
    virtual void SuspendForRestore() {}        // File: close handle without disabling delete_on_close (rollback-able)
    virtual void ResumeAfterFailedRestore() {} // File: reopen handle after a failed restore rollback
    virtual void PrepareCommit() {}            // File: resolve/open restored file, rebuild listing (no delete yet)
    virtual void FinalizeCommit() {}           // File: activate restored delete_on_close after full commit
    virtual uint32_t ValidatedThreadId() const { return 0; }
};
using ObjectRef = std::shared_ptr<Object>;
using ObjectFactory = ObjectRef (*)();
void RegisterObjectFactory(ObjType type, ObjectFactory factory);
ObjectRef CreateObjectForRestore(ObjType type);

uint32_t NewHandle(ObjectRef obj);
ObjectRef FromHandle(uint32_t handle);
bool CloseHandle(uint32_t handle);
uint32_t DuplicateHandle(uint32_t handle);
ObjectRef FromPointer(uint32_t guest);  // dispatcher object in guest memory, created on first use
void Bind(ObjectRef obj, uint32_t guest);
void UnbindObject(const Object* obj);
ObjectRef FindNamed(const std::string& name);
void AddNamed(const std::string& name, ObjectRef obj);

// dispatcher
std::mutex& DispatchLock();
void SignalChanged();  // wakes every waiter, caller holds the lock
void SetSignal(Object& o, int32_t v);
uint32_t Wait(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout_100ns, bool alertable);
int32_t SetEvent(Object& o);
int32_t ResetEvent(Object& o);
int32_t PulseEvent(Object& o);
int32_t ReleaseSemaphore(Object& o, int32_t count, uint32_t& status);
int32_t ReleaseMutant(Object& o, uint32_t& status);
int64_t Now100ns();                           // system time, 100 ns since 1601
int64_t ToDeadline(int64_t due_100ns);        // relative or absolute to a steady clock deadline in ns
void QueueDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2);
struct Thread;
// apc_routine runs on apc_thread with (apc_context, due low, due high) each time the timer fires
void SetTimer(ObjectRef timer, int64_t due, int32_t period_ms, uint32_t dpc, std::shared_ptr<Thread> apc_thread = nullptr,
              uint32_t apc_routine = 0, uint32_t apc_context = 0);
bool CancelTimer(Object& timer);

// threads
struct Thread : Object {
    uint32_t id = 0;
    uint32_t kpcr = 0, ethread = 0, stack_top = 0, stack_size = 0, tls = 0;
    uint32_t exit_code = 0;
    int priority = 0;
    std::atomic<int> suspend{0};
    std::mutex apc_lock;
    std::deque<std::array<uint32_t, 4>> apcs;  // routine, arg1, arg2, arg3
    std::condition_variable resume_cv;
    X86Context* ctx = nullptr;
    mutable uint32_t validated_id = 0;
    mutable bool validated_host_worker = false;
    bool host_worker = false;          // host worker Thread (kernel tick/timer/DPC/VBlank/dsound), not a guest thread
    bool host_worker_claimed = false;  // transient: a restored host worker object has been adopted for restart
    Thread() : Object(ObjType::Thread) {}
    ~Thread() override;
    void SaveExtra(state::SnapshotWriter& w) const override;
    void ValidateExtra(state::SnapshotReader& r, const mem::GuestMemoryMap* map) const override;
    void LoadExtra(state::SnapshotReader& r) override;
    void PrepareDiscard() override;
    uint32_t ValidatedThreadId() const override { return validated_id; }
    bool ValidatedHostWorker() const { return validated_host_worker; }
};
using ThreadRef = std::shared_ptr<Thread>;

Thread* Current();
ThreadRef CurrentRef();
bool StartHostThread(const char* name, std::function<void(X86Context&)> fn, std::function<void()> on_exit = nullptr);
// Two-phase kernel host worker start for transactional restore: Prepare claims a restored host-worker Thread object
// from the pending object plan and creates the OS thread paused on a gate (fallible, pre-commit); Commit releases it
// (non-fallible, post-commit); Cancel stops a prepared thread that was never released. on_exit runs when a released
// worker leaves its thread entry (including abort before the worker body runs) so host flags cannot stay stale.
struct HostThreadStart;
bool PrepareHostThread(const char* name, std::function<void(X86Context&)> fn,
                       std::shared_ptr<HostThreadStart>& out, std::string* error = nullptr,
                       std::function<void()> on_exit = nullptr);
void CommitHostThread(std::shared_ptr<HostThreadStart> start);
void CancelHostThread(std::shared_ptr<HostThreadStart> start);
void RunDpcs(X86Context& ctx);
void InitKernelData();
void LogGuestStack(X86Context& ctx, int words);
X86Context& CurrentContext();
ThreadRef CreateThread(uint32_t stack_size, uint32_t tls_size, uint32_t system_routine, uint32_t start_routine,
                       uint32_t start_context, bool suspended);
void StartThread(ThreadRef t);
void ReleaseUnstartedThread(Thread& t);
[[noreturn]] void ExitThread(uint32_t code);
void Resume(Thread& t);
uint32_t Suspend(Thread& t);  // previous count; another thread stops at its next kernel wait, delay or yield
void SuspendPoint();           // blocks the current thread while it is suspended
bool RunApcs(Thread& t);
void QueueApc(Thread& t, uint32_t routine, uint32_t a1, uint32_t a2, uint32_t a3);
std::vector<ThreadRef> Threads();

// timers / DPC workers
void ResetTimerDpcWorkers();
void RestartTimerDpcWorkers();
void ResetTimerDpcWorkerFlags();
bool PendingHasTimers();
bool PendingHasDpcs();
bool PrepareTimerDpcWorkers(std::shared_ptr<HostThreadStart>& timer, std::shared_ptr<HostThreadStart>& dpc,
                            std::string* error);
bool CommitTimerDpcWorkers(std::shared_ptr<HostThreadStart> timer, std::shared_ptr<HostThreadStart> dpc);
void CancelTimerDpcWorkers(std::shared_ptr<HostThreadStart> timer, std::shared_ptr<HostThreadStart> dpc);

// kernel tick worker and guest-visible clock baselines
// Bounds for snapshot clock fields (10 years of guest time; system time up to ~1584 years after 1601; 30 days of
// millisecond tick count). Validation rejects values outside these ranges before any arithmetic.
inline constexpr uint64_t kMaxClockFrames = 1000000000ull;
inline constexpr int64_t kMaxClockOffsetNs = 10ll * 365 * 24 * 3600 * 1000000000ll;
inline constexpr uint64_t kMaxTscTicks = 733333333ull * 10ull * 365 * 24 * 3600;
inline constexpr uint64_t kMaxPerfCounter = 3375000ull * 10ull * 365 * 24 * 3600;
inline constexpr uint64_t kMaxInterrupt100ns = 10ull * 365 * 24 * 3600 * 10000000ull;
inline constexpr int64_t kMaxSystemTime100ns = 500000000000000000ll;
inline constexpr uint32_t kMaxTickCountMs = 30u * 24 * 3600 * 1000;

struct GuestClocks {
    uint64_t rdtsc = 0;
    uint64_t interrupt_100ns = 0;
    uint64_t perf_counter = 0;
    int64_t system_time_100ns = 0;
    uint32_t tick_count = 0;
};
GuestClocks CaptureGuestClocks();
void RestoreGuestClocks(const GuestClocks& clocks);
void ResetKernelTickWorker();
bool StartKernelTickWorker();
bool PrepareKernelTickWorker(std::shared_ptr<HostThreadStart>& out, std::string* error);
bool CommitKernelTickWorker(std::shared_ptr<HostThreadStart> start);
void CancelKernelTickWorker(std::shared_ptr<HostThreadStart> start);
extern std::atomic<int64_t> g_system_time_offset_100ns;
int64_t HostSystemTime100ns();

// kernel data allocation cursor (cpu/dispatch.cpp)
uint32_t KernelDataNext();
void SetKernelDataNext(uint32_t next);

// files
void MountDefaults(const std::string& game_dir, const std::string& data_dir);
#ifdef CreateSymbolicLink
#undef CreateSymbolicLink  // avoid the Win32 CreateSymbolicLinkW/A macro renaming the kernel helper
#endif
bool CreateSymbolicLink(const std::string& link, const std::string& target);
bool DeleteSymbolicLink(const std::string& link);
std::string QuerySymbolicLink(const std::string& link);
std::string ResolvePath(const std::string& xbox_path, uint32_t root_handle);  // host path or empty
bool ReadGameFile(const std::string& xbox_path, std::vector<uint8_t>& out);  // from a host folder or the disc image

// M2 savestate: kernel chunk parts (implemented in objects.cpp / files.cpp / threads.cpp / kstate.cpp)
void SaveObjectState(state::SnapshotWriter& w);
bool ValidateObjectState(state::SnapshotReader& r, std::string* error, std::vector<uint32_t>* thread_ids = nullptr,
                         const mem::GuestMemoryMap* map = nullptr,
                         std::vector<uint32_t>* host_worker_thread_ids = nullptr);
bool RestoreObjectState(state::SnapshotReader& r, std::string* error);
void PrepareObjectsForRestore();
ObjectRef ObjectById(uint32_t id);
uint32_t ObjectCount();
ThreadRef TakeRestoredHostWorker(const std::string& name);
ThreadRef TakePendingRestoredHostWorker(const std::string& name);
bool PendingHasRestoredHostWorker(const std::string& name);
void RestampObjectBindings();
void SuspendOldFileHandlesForRestore();
void ResumeOldFileHandlesAfterFailedRestore();
// Two-phase object restore for transactional gamestate load. Prepare parses/prepares temp objects without touching
// live state; Commit discards old objects and installs the prepared table; Rollback drops temp objects safely.
bool PrepareObjectState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error);
void CommitObjectState();
void RollbackObjectState();
ObjectRef PendingObjectById(uint32_t id);
uint32_t PendingObjectCount();

void SaveLinkState(state::SnapshotWriter& w);
bool ValidateLinkState(state::SnapshotReader& r, std::string* error);
bool RestoreLinkState(state::SnapshotReader& r, std::string* error);
bool PrepareLinkState(state::SnapshotReader& r, std::string* error);
void CommitLinkState();
void RollbackLinkState();
void FinalizeLinkState();

bool SaveUdataState(state::SnapshotWriter& w, std::string* error);
bool ValidateUdataState(state::SnapshotReader& r, std::string* error);
bool RestoreUdataState(state::SnapshotReader& r, std::string* error);
// Transactional UDATA restore: Stage writes the snapshot tree into a sibling temp directory without touching the
// live tree; Commit swaps live root -> backup and stage -> root; Rollback restores backup/removes new root; Finalize
// removes the backup. All operate on the current (remapped) partition-1 device path.
bool StageUdataRestore(state::SnapshotReader& r, std::string* error);
bool CommitUdataRestore(std::string* error);
bool RollbackUdataRestore(std::string* error = nullptr);
void FinalizeUdataRestore();

void SaveThreadRegistry(state::SnapshotWriter& w);
bool ValidateThreadRegistry(state::SnapshotReader& r, const std::vector<uint32_t>& thread_object_ids, std::string* error,
                            std::vector<uint32_t>* active_thread_ids = nullptr,
                            std::vector<uint32_t>* start_thread_ids = nullptr,
                            const std::vector<uint32_t>* host_worker_thread_ids = nullptr);
bool RestoreThreadRegistry(state::SnapshotReader& r, std::string* error);
bool PrepareThreadRegistry(state::SnapshotReader& r, std::string* error);
void CommitThreadRegistry();
void RollbackThreadRegistry();
void PrepareThreadsForRestore();
bool StartRestoredThreads(const std::vector<state::SavedGuestState>& guests, std::string* error);
// Two-phase restored guest thread start: Prepare validates and spawns OS threads paused on a gate (pre-commit);
// Commit releases them (non-fallible, post-commit); Cancel stops threads that were never released.
bool PrepareRestoredThreads(const std::vector<state::SavedGuestState>& guests, std::string* error);
void CommitRestoredThreads();
void CancelRestoredThreads();
// Drops the committed restored thread registry (active threads and start info) after a failed post-commit restore.
void ClearRestoredThreadRegistry();

bool SaveKernelState(state::SnapshotWriter& w, std::string* error);
bool ValidateKernelState(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests, std::string* error,
                         const mem::GuestMemoryMap* map = nullptr);
bool RestoreKernelState(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests, std::string* error,
                        const mem::GuestMemoryMap* map = nullptr);
bool PrepareKernelLinks(state::SnapshotReader& r, std::string* error);
bool PrepareKernelRestorePlan(state::SnapshotReader& r, const std::vector<state::SavedGuestState>& guests,
                              const mem::GuestMemoryMap* map, std::string* error);
void CommitKernelRestorePlan();
void RollbackKernelRestorePlan();
void PrepareKernelRestore();
bool StartRestoredGuestThreads(const std::vector<state::SavedGuestState>& guests, std::string* error);

// boot
bool Boot(std::vector<uint8_t> xbe, const std::string& xbe_name, const std::string& game_dir, const std::string& data_dir);
[[noreturn]] void Shutdown(int code);
// the executable recompiled from an Xbox image path (D:\\default.xbe), null when there is none
const char* ImageExe(std::string xbe_path);
[[noreturn]] void Relaunch(const char* exe);
extern std::string g_launch_file;
// The display a title keeps up through a quick reboot (D3DDevice_PersistDisplay): its front buffer goes to a file
// beside launch.bin, and the next instance finds it as a surface at AvGetSavedDataAddress.
void SavePersistedDisplay(uint32_t common, uint32_t format, uint32_t size, const void* pixels, uint32_t bytes);
uint32_t SavedDataAddress();
void SetSavedDataAddress(uint32_t surface);
// one bit of note carried with the kept display to the next instance
void MarkPersistedDisplay();
bool KeptDisplayMarked();
// the path of the picture the title last showed, raw guest string with its terminator, carried along too
void SetShownPicture(std::string path);
const std::string& KeptPicture();
// A relaunch hands over without a gap: the new instance's window opens once it has presented, then it signals this
// event and the old instance, waiting in Relaunch with its window still up, exits.
std::wstring HandoverEvent(unsigned long process);
inline std::atomic<bool> g_relaunching{false};

using KernelFn = void (*)(X86Context& ctx, uint8_t* base);
void RegisterExport(uint32_t ordinal, const char* name, KernelFn fn);
uint32_t RegisterData(uint32_t ordinal, const char* name, uint32_t size);  // allocates kernel data, returns address
uint32_t DataAddress(uint32_t ordinal);
const char* ExportName(uint32_t ordinal);
bool HasExport(uint32_t ordinal);       // implemented as a function or data
const char* OrdinalName(uint32_t ordinal);  // public name, "?" past the table

// guest kernel variables updated by the host
extern uint32_t g_tick_count_va;
extern uint32_t g_launch_data_page_va;

}  // namespace kernel
