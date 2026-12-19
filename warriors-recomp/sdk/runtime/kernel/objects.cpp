#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kernel/kernel.h"
#include "state/exec.h"

namespace kernel {

struct Waiter {
    std::condition_variable cv;
};

namespace {

std::mutex g_dispatch;
std::vector<Waiter*> g_waiters;  // every blocked Wait, for SignalChanged

std::mutex g_handles_lock;
std::unordered_map<uint32_t, ObjectRef> g_handles;
uint32_t g_next_handle = 0x1000;

std::mutex g_ptr_lock;
struct PtrEntry {
    ObjectRef obj;
    uint32_t serial;
};
std::unordered_map<uint32_t, PtrEntry> g_by_ptr;
uint32_t g_serial = 1;
constexpr uint32_t kStamp = 0x4A424F4Bu;  // written into WaitListHead.Blink of objects the host tracks

std::mutex g_names_lock;
std::unordered_map<std::string, std::weak_ptr<Object>> g_names;

// Function-local, heap-allocated registry: files.cpp/threads.cpp register factories from static initializers, which
// may run before any namespace-scope object in this translation unit is constructed or after this TU's static
// destructors have run. Calling these accessors constructs the registry on first use regardless of link order.
std::mutex& FactoryLock() {
    static std::mutex* m = new std::mutex();
    return *m;
}
std::unordered_map<int, ObjectFactory>& Factories() {
    static std::unordered_map<int, ObjectFactory>* m = new std::unordered_map<int, ObjectFactory>();
    return *m;
}
std::vector<std::weak_ptr<Object>> g_objects_by_id;  // restored object table, index id-1 (weak: no extra owner)
std::mutex g_live_lock;
std::vector<std::weak_ptr<Object>> g_live_objects;  // all live kernel objects (weak; used by ObjectCount/tests)

void RegisterLiveObject(const ObjectRef& o) {
    if (!o) return;
    std::lock_guard<std::mutex> lock(g_live_lock);
    for (auto it = g_live_objects.begin(); it != g_live_objects.end();) {
        auto p = it->lock();
        if (!p) {
            it = g_live_objects.erase(it);
            continue;
        }
        if (p.get() == o.get()) return;
        ++it;
    }
    g_live_objects.push_back(o);
}

}  // namespace

void RegisterObjectFactory(ObjType type, ObjectFactory factory) {
    std::lock_guard<std::mutex> lock(FactoryLock());
    Factories()[int(type)] = factory;
}

ObjectRef CreateObjectForRestore(ObjType type) {
    ObjectFactory f = nullptr;
    {
        std::lock_guard<std::mutex> lock(FactoryLock());
        auto it = Factories().find(int(type));
        if (it != Factories().end()) f = it->second;
    }
    if (f) return f();
    if (type == ObjType::Thread || type == ObjType::File || type == ObjType::SymLink)
        throw state::SnapshotError("kernel object factory is not registered for this type");
    return std::make_shared<Object>(type);
}

void UnbindObject(const Object* obj) {
    if (!obj) return;
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    for (auto it = g_by_ptr.begin(); it != g_by_ptr.end();) {
        if (it->second.obj.get() == obj)
            it = g_by_ptr.erase(it);
        else
            ++it;
    }
}

std::mutex& DispatchLock() { return g_dispatch; }
void SignalChanged() {
    for (Waiter* w : g_waiters) w->cv.notify_one();
}

// only the threads blocked on this object; waking every waiter on each signal kept file reader threads busy
static void Wake(Object& o) {
    for (Waiter* w : o.waiters) w->cv.notify_one();
}

// a Wait's place on its objects' waiter lists while it blocks, under the dispatcher lock
struct Queued {
    const std::vector<ObjectRef>& objs;
    Waiter w;
    bool on = false;
    void Add() {
        for (auto& o : objs) {
            if (o) o->waiters.push_back(&w);
        }
        g_waiters.push_back(&w);
        on = true;
    }
    void Remove() {
        if (!on) return;
        for (auto& o : objs) {
            if (o) std::erase(o->waiters, &w);
        }
        std::erase(g_waiters, &w);
        on = false;
    }
    ~Queued() { Remove(); }
};

uint32_t NewHandle(ObjectRef obj) {
    RegisterLiveObject(obj);
    std::lock_guard<std::mutex> lock(g_handles_lock);
    if (g_next_handle > 0xFFFFFFFCu) return 0;
    uint32_t h = g_next_handle;
    g_next_handle += 4;
    g_handles[h] = std::move(obj);
    return h;
}

ObjectRef FromHandle(uint32_t handle) {
    if (handle == 0xFFFFFFFE) return CurrentRef();  // NtCurrentThread pseudo handle
    std::lock_guard<std::mutex> lock(g_handles_lock);
    auto it = g_handles.find(handle);
    return it == g_handles.end() ? nullptr : it->second;
}

bool CloseHandle(uint32_t handle) {
    std::lock_guard<std::mutex> lock(g_handles_lock);
    return g_handles.erase(handle) != 0;
}

uint32_t DuplicateHandle(uint32_t handle) {
    ObjectRef o = FromHandle(handle);
    return o ? NewHandle(o) : 0;
}

// serial in WaitListHead.Flink, stamp in Blink
static void Stamp(uint32_t guest, uint32_t serial) {
    if (!guest || (guest & 3) || guest > 0xFFFFFFF0u || !mem::IsRangeCommitted(guest, 16)) return;
    W32(guest + 8, serial);
    W32(guest + 12, kStamp);
}

void Bind(ObjectRef obj, uint32_t guest) {
    RegisterLiveObject(obj);
    obj->guest = guest;
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    uint32_t serial = g_serial++;
    g_by_ptr[guest] = {obj, serial};
    Stamp(guest, serial);
}

ObjectRef FromPointer(uint32_t guest) {
    if (!guest) return nullptr;
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    auto it = g_by_ptr.find(guest);
    if (it != g_by_ptr.end() && R32(guest + 12) == kStamp && R32(guest + 8) == it->second.serial) return it->second.obj;
    // first sight, or the guest reinitialised the structure: build from the header
    uint8_t type = G<uint8_t>(guest);
    int32_t state = int32_t(R32(guest + 4));
    ObjectRef o;
    switch (type) {
        case 0:
        case 1:
            o = std::make_shared<Object>(ObjType::Event);
            o->notification = type == 0;
            o->signal = state;
            break;
        case 2:
            o = std::make_shared<Object>(ObjType::Mutant);
            o->signal = state;
            break;
        case 5:
            o = std::make_shared<Object>(ObjType::Semaphore);
            o->signal = state;
            o->limit = int32_t(R32(guest + 0x10));
            break;
        case 8:
        case 9:
            o = std::make_shared<Object>(ObjType::Timer);
            o->notification = type == 8;
            o->signal = state;
            break;
        case 6:
            if (it != g_by_ptr.end()) return it->second.obj;  // threads keep their object
            o = std::make_shared<Object>(ObjType::Other);
            break;
        default:
            LOGW("objects: unknown dispatcher type %u at %08X", type, guest);
            if (Current()) LogGuestStack(*Current()->ctx, 64);
            o = std::make_shared<Object>(ObjType::Event);
            o->notification = true;
            o->signal = state;
            break;
    }
    o->guest = guest;
    uint32_t serial = g_serial++;
    g_by_ptr[guest] = {o, serial};
    Stamp(guest, serial);
    RegisterLiveObject(o);
    return o;
}

ObjectRef FindNamed(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_names_lock);
    auto it = g_names.find(name);
    return it == g_names.end() ? nullptr : it->second.lock();
}

void AddNamed(const std::string& name, ObjectRef obj) {
    RegisterLiveObject(obj);
    std::lock_guard<std::mutex> lock(g_names_lock);
    obj->name = name;
    g_names[name] = obj;
}

void SetSignal(Object& o, int32_t v) {
    o.signal = v;
    if (o.guest) W32(o.guest + 4, uint32_t(v));
}

static uint32_t Me() {
    Thread* t = Current();
    return t ? t->ethread : 1;
}

static bool Satisfied(Object& o, uint32_t me) {
    if (o.type == ObjType::Mutant) return o.signal > 0 || o.owner == me;
    return o.signal > 0;
}

static void Consume(Object& o, uint32_t me) {
    switch (o.type) {
        case ObjType::Event:
        case ObjType::Timer:
            if (!o.notification) SetSignal(o, 0);
            break;
        case ObjType::Semaphore:
            SetSignal(o, o.signal - 1);
            break;
        case ObjType::Mutant:
            if (o.owner == me) {
                o.recursion++;
            } else {
                o.owner = me;
                o.recursion = 1;
                SetSignal(o, 0);
            }
            break;
        default:
            break;
    }
}

std::atomic<int64_t> g_system_time_offset_100ns{0};

int64_t HostSystemTime100ns() {
    using namespace std::chrono;
    // 1601 to 1970 in 100 ns units
    auto t = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
    return t / 100 + 116444736000000000ll;
}

int64_t Now100ns() { return HostSystemTime100ns() + g_system_time_offset_100ns.load(std::memory_order_relaxed); }

int64_t ToDeadline(int64_t due) {
    using namespace std::chrono;
    int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    if (due < 0) return now + (-due) * 100;  // negative due is relative, positive is absolute system time
    int64_t rel = due - Now100ns();
    return now + std::max<int64_t>(rel, 0) * 100;
}

static uint32_t WaitFor(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable) {
    using namespace std::chrono;
    Thread* self = Current();
    X86Context* self_ctx = self ? self->ctx : nullptr;
    uint32_t me = Me();
    bool infinite = timeout == INT64_MAX;
    int64_t deadline = infinite ? 0 : ToDeadline(timeout);
    state::KernelWaitDeadlineScope wait_deadline(self_ctx, !infinite, deadline);
    std::unique_lock<std::mutex> lock(g_dispatch);
    Queued queued{objs};
    for (;;) {
        if (state::FastPending()) {
            // Pause barrier or load abort: drop the waiter entries before parking so nothing points at a dead stack.
            // A pause requested inside a nested host->guest call is deferred until that frame returns; load abort
            // still unwinds immediately. The wait itself continues normally while the pause is deferred.
            X86Context* c = self ? self->ctx : nullptr;
            if (state::AbortRequested() || !state::NestedCallActive(c)) {
                queued.Remove();
                lock.unlock();
                state::KernelWaitPauseCheck(c);
                lock.lock();
                continue;
            }
        }
        // A suspended thread must not consume a signalled object until it is resumed. Suspending here (before
        // Consume) also keeps the wait replayable across a snapshot: the object is still signalled in guest state.
        if (self && self->suspend.load() > 0) {
            queued.Remove();
            lock.unlock();
            SuspendPoint();
            lock.lock();
            continue;
        }
        if (wait_all) {
            bool all = std::all_of(objs.begin(), objs.end(), [&](const ObjectRef& o) { return o && Satisfied(*o, me); });
            if (all) {
                for (auto& o : objs) Consume(*o, me);
                return kWait0;
            }
        } else {
            for (size_t i = 0; i < objs.size(); i++)
                if (objs[i] && Satisfied(*objs[i], me)) {
                    Consume(*objs[i], me);
                    return kWait0 + uint32_t(i);
                }
        }
        if (alertable && self) {
            bool pending;
            {
                std::lock_guard<std::mutex> al(self->apc_lock);
                pending = !self->apcs.empty();
            }
            if (pending) {
                queued.Remove();
                lock.unlock();
                RunApcs(*self);
                return kUserApc;
            }
        }
        if (self_ctx) state::RestoreResumeBlocked(*self_ctx);
        if (!infinite) {
            int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
            if (now >= deadline) return kTimeout;
            if (!queued.on) queued.Add();
            // bounded so alertable waits notice new APCs
            queued.w.cv.wait_for(lock, nanoseconds(std::min<int64_t>(deadline - now, 50000000)));
        } else {
            if (!queued.on) queued.Add();
            queued.w.cv.wait_for(lock, milliseconds(50));
        }
    }
}

uint32_t Wait(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable) {
    SuspendPoint();
    return WaitFor(objs, wait_all, timeout, alertable);
}

int32_t SetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    Wake(o);
    return old;
}

int32_t ResetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 0);
    return old;
}

int32_t PulseEvent(Object& o) {
    // waiters already blocked cannot be told apart here, so a pulse behaves like set for one pass
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    Wake(o);
    return old;
}

int32_t ReleaseSemaphore(Object& o, int32_t count, uint32_t& status) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    if (o.limit && old + count > o.limit) {
        status = kSemaphoreLimitExceeded;
        return old;
    }
    SetSignal(o, old + count);
    status = kSuccess;
    Wake(o);
    return old;
}

int32_t ReleaseMutant(Object& o, uint32_t& status) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    uint32_t me = Me();
    if (o.owner != me) {
        status = kMutantNotOwned;
        return o.signal;
    }
    int32_t old = o.signal;
    if (--o.recursion == 0) {
        o.owner = 0;
        SetSignal(o, 1);
        Wake(o);
    }
    status = kSuccess;
    return old;
}

// timers and DPCs

namespace {

struct TimerEntry {
    int64_t deadline;
    uint64_t seq;
    ObjectRef timer;
    int32_t period_ms;
    uint32_t dpc;
    std::weak_ptr<Thread> apc_thread;
    uint32_t apc_routine, apc_context;
    bool operator>(const TimerEntry& o) const { return deadline > o.deadline; }
};

std::mutex g_timer_lock;
std::condition_variable g_timer_cv;
std::priority_queue<TimerEntry, std::vector<TimerEntry>, std::greater<TimerEntry>> g_timers;
std::unordered_map<Object*, uint64_t> g_timer_seq;  // latest arm per timer, older entries are stale
uint64_t g_seq = 1;
bool g_timer_thread = false;
bool g_timer_needs_new_worker = false;

std::mutex g_dpc_lock;
std::condition_variable g_dpc_cv;
std::deque<std::array<uint32_t, 3>> g_dpcs;
bool g_dpc_thread = false;
bool g_dpc_needs_new_worker = false;

}  // namespace

void RunDpcs(X86Context& ctx) {
    struct ClearFlag {
        ~ClearFlag() {
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpc_thread = false;
        }
    } clear;
    for (;;) {
        state::HostPausePoint(ctx);
        std::array<uint32_t, 3> d;
        {
            std::unique_lock<std::mutex> lock(g_dpc_lock);
            g_dpc_cv.wait_for(lock, std::chrono::milliseconds(20),
                              [] { return !g_dpcs.empty() || state::FastPending(); });
            // Pause requested while waiting: park before popping anything, never run one extra DPC after the barrier.
            if (state::FastPending() || g_dpcs.empty()) continue;
            d = g_dpcs.front();
            g_dpcs.pop_front();
        }
        if (state::FastPending()) {
            // Pause raced with the pop: put the DPC back so it runs after resume (or stays queued in the snapshot).
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpcs.push_front(d);
            continue;
        }
        uint32_t dpc = d[0];
        G<uint8_t>(dpc + 2) = 0;  // Inserted
        uint32_t routine = R32(dpc + 0x0C), context = R32(dpc + 0x10);  // KDPC.DeferredRoutine and DeferredContext
        if (routine) CallGuest(ctx, routine, {dpc, context, d[1], d[2]});
    }
}

void QueueDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2) {
    std::lock_guard<std::mutex> lock(g_dpc_lock);
    W32(dpc + 0x14, arg1);  // KDPC.SystemArgument1 and 2
    W32(dpc + 0x18, arg2);
    g_dpcs.push_back({dpc, arg1, arg2});
    g_dpc_cv.notify_one();
    if (!g_dpc_thread) {
        g_dpc_thread = true;
        if (!StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); }, [] {
                std::lock_guard<std::mutex> lock(g_dpc_lock);
                g_dpc_thread = false;
            })) {
            g_dpc_thread = false;
            LOGE("dpc worker could not be spawned");
        }
    }
}

static void TimerLoop(X86Context& ctx) {
    using namespace std::chrono;
    struct ClearFlag {
        ~ClearFlag() {
            std::lock_guard<std::mutex> lock(g_timer_lock);
            g_timer_thread = false;
        }
    } clear;
    std::unique_lock<std::mutex> lock(g_timer_lock);
    for (;;) {
        if (state::FastPending()) {
            lock.unlock();
            state::HostPausePoint(ctx);
            lock.lock();
            continue;
        }
        if (g_timers.empty()) {
            g_timer_cv.wait_for(lock, milliseconds(20));
            continue;
        }
        int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        TimerEntry e = g_timers.top();
        if (e.deadline > now) {
            g_timer_cv.wait_for(lock, nanoseconds(std::min<int64_t>(e.deadline - now, 20000000)));
            continue;
        }
        if (state::FastPending()) continue;  // loop top parks before firing a due timer
        g_timers.pop();
        auto it = g_timer_seq.find(e.timer.get());
        if (it == g_timer_seq.end() || it->second != e.seq) continue;
        {
            std::lock_guard<std::mutex> dl(g_dispatch);
            SetSignal(*e.timer, 1);
            Wake(*e.timer);
        }
        if (e.dpc) QueueDpc(e.dpc, uint32_t(Now100ns()), uint32_t(Now100ns() >> 32));
        if (auto t = e.apc_thread.lock(); t && e.apc_routine)
            QueueApc(*t, e.apc_routine, e.apc_context, uint32_t(Now100ns()), uint32_t(Now100ns() >> 32));
        if (e.period_ms > 0) {
            e.deadline += int64_t(e.period_ms) * 1000000;
            g_timers.push(e);
        } else {
            g_timer_seq.erase(e.timer.get());
        }
    }
}

void ResetTimerDpcWorkers() {
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        g_timers = {};
        g_timer_seq.clear();
        g_seq = 1;
    }
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        g_dpcs.clear();
    }
}

void RestartTimerDpcWorkers() {
    bool start_timer = false, start_dpc = false;
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        if (!g_timers.empty() && !g_timer_thread) {
            g_timer_thread = true;
            start_timer = true;
        }
    }
    if (start_timer && !StartHostThread("timer", [](X86Context& ctx) { TimerLoop(ctx); }, [] {
            std::lock_guard<std::mutex> lock(g_timer_lock);
            g_timer_thread = false;
        })) {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        g_timer_thread = false;
        LOGE("timer worker could not be spawned");
    }
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        if (!g_dpcs.empty() && !g_dpc_thread) {
            g_dpc_thread = true;
            start_dpc = true;
        }
    }
    if (start_dpc && !StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); }, [] {
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpc_thread = false;
        })) {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        g_dpc_thread = false;
        LOGE("dpc worker could not be spawned");
    }
}



void SetTimer(ObjectRef timer, int64_t due, int32_t period_ms, uint32_t dpc, std::shared_ptr<Thread> apc_thread,
              uint32_t apc_routine, uint32_t apc_context) {
    std::lock_guard<std::mutex> lock(g_timer_lock);
    if (!g_timer_thread) {
        g_timer_thread = true;
        if (!StartHostThread("timer", [](X86Context& ctx) { TimerLoop(ctx); }, [] {
                std::lock_guard<std::mutex> lock(g_timer_lock);
                g_timer_thread = false;
            })) {
            g_timer_thread = false;
            LOGE("timer worker could not be spawned");
        }
    }
    {
        std::lock_guard<std::mutex> dl(g_dispatch);
        SetSignal(*timer, 0);
    }
    uint64_t seq = g_seq++;
    g_timer_seq[timer.get()] = seq;
    g_timers.push({ToDeadline(due), seq, timer, period_ms, dpc, apc_thread, apc_routine, apc_context});
    g_timer_cv.notify_all();
}

bool CancelTimer(Object& timer) {
    std::lock_guard<std::mutex> lock(g_timer_lock);
    return g_timer_seq.erase(&timer) != 0;
}

// M2 kernel object / handle / timer / DPC savestate -------------------------------------------------------------

namespace {

constexpr uint32_t kObjectStateFormat = 2;
constexpr uint32_t kMaxObjects = 1u << 20;
constexpr uint32_t kMaxHandles = 1u << 20;
constexpr uint32_t kMaxNames = 1u << 20;
constexpr uint32_t kMaxTimers = 1u << 20;
constexpr uint32_t kMaxDpcs = 1u << 20;

int64_t ObjSteadyNs() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

bool ObjFail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

struct SavedTimer {
    int64_t remaining_ns = 0;
    uint64_t seq = 0;
    uint32_t timer_id = 0;
    int32_t period_ms = 0;
    uint32_t dpc = 0;
    uint32_t apc_thread_id = 0;
    uint32_t apc_routine = 0;
    uint32_t apc_context = 0;
};

}  // namespace

void SaveObjectState(state::SnapshotWriter& w) {
    std::unordered_map<const Object*, uint32_t> ids;
    std::vector<ObjectRef> objs;
    auto add = [&](const ObjectRef& o) -> uint32_t {
        if (!o) return 0;
        auto it = ids.find(o.get());
        if (it != ids.end()) return it->second;
        uint32_t id = uint32_t(objs.size() + 1);
        ids.emplace(o.get(), id);
        objs.push_back(o);
        return id;
    };
    std::vector<std::pair<uint32_t, ObjectRef>> handles;
    {
        std::lock_guard<std::mutex> lock(g_handles_lock);
        handles.assign(g_handles.begin(), g_handles.end());
        std::sort(handles.begin(), handles.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (auto& h : handles) add(h.second);
    }
    struct PtrRow {
        uint32_t guest;
        ObjectRef obj;
        uint32_t serial;
    };
    std::vector<PtrRow> ptrs;
    {
        std::lock_guard<std::mutex> lock(g_ptr_lock);
        ptrs.reserve(g_by_ptr.size());
        for (auto& [guest, e] : g_by_ptr) ptrs.push_back({guest, e.obj, e.serial});
        std::sort(ptrs.begin(), ptrs.end(), [](const PtrRow& a, const PtrRow& b) { return a.guest < b.guest; });
        for (auto& p : ptrs) add(p.obj);
    }
    std::vector<std::pair<std::string, ObjectRef>> names;
    {
        std::lock_guard<std::mutex> lock(g_names_lock);
        for (auto& [name, weak] : g_names)
            if (auto o = weak.lock()) names.emplace_back(name, std::move(o));
        std::sort(names.begin(), names.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (auto& n : names) add(n.second);
    }
    std::vector<TimerEntry> timers;
    std::vector<std::pair<uint32_t, uint64_t>> timer_seq;
    uint64_t timer_seq_next = 1;
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        timer_seq_next = g_seq;
        auto copy = g_timers;
        while (!copy.empty()) {
            TimerEntry e = copy.top();
            copy.pop();
            auto it = g_timer_seq.find(e.timer.get());
            if (it == g_timer_seq.end() || it->second != e.seq) continue;  // stale/cancelled entry
            timers.push_back(e);
            add(e.timer);
            if (auto t = e.apc_thread.lock()) add(t);
        }
        for (auto& [obj, seq] : g_timer_seq) {
            auto it = ids.find(obj);
            if (it == ids.end()) continue;  // stale key without a live object reference
            timer_seq.emplace_back(it->second, seq);
        }
        std::sort(timer_seq.begin(), timer_seq.end());
    }
    std::deque<std::array<uint32_t, 3>> dpcs;
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        dpcs = g_dpcs;
    }
    uint32_t next_handle = 0x1000, serial = 1;
    {
        std::lock_guard<std::mutex> lock(g_handles_lock);
        next_handle = g_next_handle;
    }
    {
        std::lock_guard<std::mutex> lock(g_ptr_lock);
        serial = g_serial;
    }

    w.U32(kObjectStateFormat);
    w.U32(uint32_t(objs.size()));
    for (auto& o : objs) {
        w.U8(uint8_t(o->type));
        w.U32(o->guest);
        w.I32(o->signal);
        w.I32(o->limit);
        w.U8(o->notification ? 1 : 0);
        w.U32(o->owner);
        w.U32(o->recursion);
        w.Str(o->name);
        o->SaveExtra(w);
    }
    w.U32(uint32_t(handles.size()));
    for (auto& h : handles) {
        w.U32(h.first);
        w.U32(ids[h.second.get()]);
    }
    w.U32(uint32_t(ptrs.size()));
    for (auto& p : ptrs) {
        w.U32(p.guest);
        w.U32(ids[p.obj.get()]);
        w.U32(p.serial);
    }
    w.U32(uint32_t(names.size()));
    for (auto& n : names) {
        w.Str(n.first);
        w.U32(ids[n.second.get()]);
    }
    w.U32(next_handle);
    w.U32(serial);
    w.U32(uint32_t(timer_seq.size()));
    for (auto& [id, seq] : timer_seq) {
        w.U32(id);
        w.U64(seq);
    }
    w.U64(timer_seq_next);
    int64_t now = ObjSteadyNs();
    w.U32(uint32_t(timers.size()));
    for (auto& e : timers) {
        uint32_t tid = 0;
        auto it = ids.find(e.timer.get());
        if (it != ids.end()) tid = it->second;
        uint32_t apc_id = 0;
        if (auto t = e.apc_thread.lock()) {
            auto ait = ids.find(t.get());
            if (ait != ids.end()) apc_id = ait->second;
        }
        w.U64(uint64_t(e.deadline - now));
        w.U64(e.seq);
        w.U32(tid);
        w.I32(e.period_ms);
        w.U32(e.dpc);
        w.U32(apc_id);
        w.U32(e.apc_routine);
        w.U32(e.apc_context);
    }
    w.U32(uint32_t(dpcs.size()));
    for (auto& d : dpcs) {
        w.U32(d[0]);
        w.U32(d[1]);
        w.U32(d[2]);
    }
}

bool ValidateObjectState(state::SnapshotReader& r, std::string* error, std::vector<uint32_t>* thread_ids,
                         const mem::GuestMemoryMap* map, std::vector<uint32_t>* host_worker_thread_ids) {
    if (thread_ids) thread_ids->clear();
    if (host_worker_thread_ids) host_worker_thread_ids->clear();
    auto committed = [&](uint32_t va, uint32_t size) {
        return map ? mem::IsRangeCommitted(*map, va, size) : mem::IsRangeCommitted(va, size);
    };
    try {
        uint32_t format = r.U32();
        if (format != kObjectStateFormat) return ObjFail(error, "kernel objects: unsupported format");
        uint32_t count = r.U32();
        if (count > kMaxObjects) return ObjFail(error, "kernel objects: object count exceeds limit");
        std::vector<ObjType> types;
        std::vector<uint32_t> guests;
        types.reserve(count);
        guests.reserve(count);
        for (uint32_t i = 0; i < count; i++) {
            uint8_t type = r.U8();
            if (type > uint8_t(ObjType::Other)) return ObjFail(error, "kernel objects: invalid object type");
            uint32_t guest = r.U32();
            int32_t signal = r.I32(), limit = r.I32();
            uint8_t notification = r.U8();
            if (notification > 1) return ObjFail(error, "kernel objects: invalid notification flag");
            uint32_t owner = r.U32(), recursion = r.U32();
            std::string name = r.Str();
            ObjectRef tmp = CreateObjectForRestore(ObjType(type));
            tmp->type = ObjType(type);
            tmp->guest = guest;
            tmp->signal = signal;
            tmp->limit = limit;
            tmp->notification = notification != 0;
            tmp->owner = owner;
            tmp->recursion = recursion;
            tmp->name = name;
            tmp->ValidateExtra(r, map);
            if (type == uint8_t(ObjType::Thread)) {
                if (thread_ids) thread_ids->push_back(tmp->ValidatedThreadId());
                if (host_worker_thread_ids) {
                    auto t = std::static_pointer_cast<Thread>(tmp);
                    if (t->ValidatedHostWorker()) host_worker_thread_ids->push_back(t->ValidatedThreadId());
                }
            }
            types.push_back(ObjType(type));
            guests.push_back(guest);
        }
        uint32_t handle_count = r.U32();
        if (handle_count > kMaxHandles) return ObjFail(error, "kernel objects: handle count exceeds limit");
        std::unordered_set<uint32_t> seen_handles, strong_ids;
        uint32_t max_handle = 0;
        for (uint32_t i = 0; i < handle_count; i++) {
            uint32_t h = r.U32(), id = r.U32();
            if (!h || h == 0xFFFFFFFEu || (h & 3)) return ObjFail(error, "kernel objects: invalid handle value");
            if (!seen_handles.insert(h).second) return ObjFail(error, "kernel objects: duplicate handle");
            if (!id || id > count) return ObjFail(error, "kernel objects: handle references an invalid object");
            strong_ids.insert(id);
            max_handle = std::max(max_handle, h);
        }
        uint32_t ptr_count = r.U32();
        if (ptr_count > kMaxObjects) return ObjFail(error, "kernel objects: pointer binding count exceeds limit");
        std::unordered_set<uint32_t> seen_guests, seen_serials, bound_ids;
        uint32_t max_serial = 0;
        for (uint32_t i = 0; i < ptr_count; i++) {
            uint32_t guest = r.U32(), id = r.U32(), serial = r.U32();
            if (!guest || (guest & 3) || guest > 0xFFFFFFF0u)
                return ObjFail(error, "kernel objects: pointer binding has an invalid guest address");
            if (!committed(guest, 16))
                return ObjFail(error, "kernel objects: pointer binding guest address is not in committed memory");
            if (!seen_guests.insert(guest).second) return ObjFail(error, "kernel objects: duplicate pointer binding");
            if (!id || id > count) return ObjFail(error, "kernel objects: pointer binding references an invalid object");
            if (guest != guests[id - 1]) return ObjFail(error, "kernel objects: pointer binding disagrees with object guest field");
            if (!serial || !seen_serials.insert(serial).second)
                return ObjFail(error, "kernel objects: invalid or duplicate dispatcher serial");
            strong_ids.insert(id);
            bound_ids.insert(id);
            max_serial = std::max(max_serial, serial);
        }
        uint32_t name_count = r.U32();
        if (name_count > kMaxNames) return ObjFail(error, "kernel objects: name count exceeds limit");
        std::unordered_set<std::string> seen_names;
        std::vector<uint32_t> name_ids;
        for (uint32_t i = 0; i < name_count; i++) {
            std::string name = r.Str();
            uint32_t id = r.U32();
            if (name.empty()) return ObjFail(error, "kernel objects: empty object name");
            if (!seen_names.insert(name).second) return ObjFail(error, "kernel objects: duplicate object name");
            if (!id || id > count) return ObjFail(error, "kernel objects: name references an invalid object");
            name_ids.push_back(id);
        }
        uint32_t next_handle = r.U32();
        if (next_handle < 0x1000 || next_handle > 0xFFFFFFFCu || (next_handle & 3) || next_handle <= max_handle)
            return ObjFail(error, "kernel objects: invalid next handle");
        uint32_t serial = r.U32();
        if (!serial || serial > 0xFFFFFFFEu || serial <= max_serial)
            return ObjFail(error, "kernel objects: invalid next dispatcher serial");
        uint32_t seq_count = r.U32();
        if (seq_count > kMaxTimers) return ObjFail(error, "kernel objects: timer sequence count exceeds limit");
        std::unordered_set<uint32_t> seen_seq_ids;
        std::vector<uint32_t> seq_ids;
        std::unordered_map<uint32_t, uint64_t> seq_by_timer;
        uint64_t max_seq = 0;
        for (uint32_t i = 0; i < seq_count; i++) {
            uint32_t id = r.U32();
            uint64_t seq = r.U64();
            if (!id || id > count || types[id - 1] != ObjType::Timer)
                return ObjFail(error, "kernel objects: timer sequence references an invalid timer");
            if (!seen_seq_ids.insert(id).second) return ObjFail(error, "kernel objects: duplicate timer sequence entry");
            if (!seq) return ObjFail(error, "kernel objects: zero timer sequence");
            seq_ids.push_back(id);
            seq_by_timer[id] = seq;
            max_seq = std::max(max_seq, seq);
        }
        uint64_t seq_next = r.U64();
        if (!seq_next || seq_next <= max_seq) return ObjFail(error, "kernel objects: invalid next timer sequence");
        constexpr int64_t kMaxTimerRemainingNs = 10ll * 365 * 24 * 3600 * 1000000000ll;
        uint32_t timer_count = r.U32();
        if (timer_count > kMaxTimers) return ObjFail(error, "kernel objects: timer count exceeds limit");
        std::unordered_set<uint32_t> timer_entry_ids;
        for (uint32_t i = 0; i < timer_count; i++) {
            int64_t remaining = int64_t(r.U64());
            uint64_t seq = r.U64();
            uint32_t tid = r.U32();
            int32_t period_ms = r.I32();
            uint32_t dpc = r.U32();
            uint32_t apc = r.U32();
            uint32_t apc_routine = r.U32();
            (void)r.U32();
            if (remaining < -kMaxTimerRemainingNs || remaining > kMaxTimerRemainingNs)
                return ObjFail(error, "kernel objects: timer remaining deadline out of range");
            if (period_ms < -86400000 || period_ms > 86400000)
                return ObjFail(error, "kernel objects: timer period out of range");
            if (!seq) return ObjFail(error, "kernel objects: timer entry has zero sequence");
            if (seq >= seq_next) return ObjFail(error, "kernel objects: timer entry sequence is out of range");
            if (!tid || tid > count || types[tid - 1] != ObjType::Timer)
                return ObjFail(error, "kernel objects: timer entry references an invalid timer");
            auto sit = seq_by_timer.find(tid);
            if (sit == seq_by_timer.end() || sit->second != seq)
                return ObjFail(error, "kernel objects: timer entry sequence does not match the timer's current sequence");
            if (!timer_entry_ids.insert(tid).second)
                return ObjFail(error, "kernel objects: duplicate timer entry for the same timer");
            if (apc && (apc > count || types[apc - 1] != ObjType::Thread))
                return ObjFail(error, "kernel objects: timer APC references an invalid thread");
            if (apc && (!apc_routine || !dispatch::Find(apc_routine)))
                return ObjFail(error, "kernel objects: timer APC routine is not a valid guest function entry");
            if (dpc && (dpc > 0xFFFFFFE0u || !committed(dpc, 0x1C)))
                return ObjFail(error, "kernel objects: timer DPC pointer is not in committed memory");
            strong_ids.insert(tid);
        }
        for (uint32_t id : seq_ids)
            if (!timer_entry_ids.count(id))
                return ObjFail(error, "kernel objects: timer sequence has no matching timer entry");
        uint32_t dpc_count = r.U32();
        if (dpc_count > kMaxDpcs) return ObjFail(error, "kernel objects: DPC count exceeds limit");
        for (uint32_t i = 0; i < dpc_count; i++) {
            uint32_t dpc = r.U32();
            (void)r.U32();
            (void)r.U32();
            if (!dpc || dpc > 0xFFFFFFE0u || !committed(dpc, 0x1C))
                return ObjFail(error, "kernel objects: DPC queue entry pointer is not in committed memory");
        }
        if (!r.AtEnd()) return ObjFail(error, "kernel objects: trailing bytes");
        for (uint32_t id : name_ids)
            if (!strong_ids.count(id))
                return ObjFail(error, "kernel objects: object name references an unreachable object");
        for (uint32_t id : seq_ids)
            if (!strong_ids.count(id))
                return ObjFail(error, "kernel objects: timer sequence references an unreachable timer");
        for (uint32_t i = 0; i < count; i++) {
            if (types[i] == ObjType::Thread && !bound_ids.count(i + 1))
                return ObjFail(error, "kernel objects: Thread object has no committed pointer binding");
        }
        if (thread_ids) {
            std::unordered_set<uint32_t> seen_thread_ids;
            for (uint32_t id : *thread_ids)
                if (!seen_thread_ids.insert(id).second)
                    return ObjFail(error, "kernel objects: duplicate thread object id");
        }
        return true;
    } catch (const state::SnapshotError& e) {
        return ObjFail(error, std::string("kernel objects: ") + e.what());
    } catch (const std::exception& e) {
        return ObjFail(error, std::string("kernel objects: ") + e.what());
    }
}

namespace {

struct PendingObjectPlan {
    bool prepared = false;
    std::vector<ObjectRef> objs;
    std::vector<std::pair<uint32_t, uint32_t>> handles;
    struct PtrRow {
        uint32_t guest, id, serial;
    };
    std::vector<PtrRow> ptrs;
    std::vector<std::pair<std::string, uint32_t>> names;
    uint32_t next_handle = 0x1000;
    uint32_t serial = 1;
    std::vector<std::pair<uint32_t, uint64_t>> timer_seq;
    uint64_t seq_next = 1;
    std::vector<SavedTimer> timers;
    std::deque<std::array<uint32_t, 3>> dpcs;
};

PendingObjectPlan g_obj_pending;

std::vector<ObjectRef> CollectOldObjects() {
    std::vector<ObjectRef> all;
    std::unordered_set<const Object*> seen;
    auto add = [&](const ObjectRef& o) {
        if (o && seen.insert(o.get()).second) all.push_back(o);
    };
    {
        std::lock_guard<std::mutex> lock(g_handles_lock);
        for (auto& [h, o] : g_handles) add(o);
    }
    {
        std::lock_guard<std::mutex> lock(g_ptr_lock);
        for (auto& [guest, e] : g_by_ptr) add(e.obj);
    }
    {
        std::lock_guard<std::mutex> lock(g_names_lock);
        for (auto& [name, weak] : g_names)
            if (auto o = weak.lock()) add(o);
    }
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        auto copy = g_timers;
        while (!copy.empty()) {
            add(copy.top().timer);
            if (auto t = copy.top().apc_thread.lock()) add(t);
            copy.pop();
        }
    }
    return all;
}

}  // namespace

void ResetTimerDpcWorkerFlags() {
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        g_timer_thread = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        g_dpc_thread = false;
    }
}

bool PendingHasTimers() {
    if (g_obj_pending.prepared) return !g_obj_pending.timers.empty();
    std::lock_guard<std::mutex> lock(g_timer_lock);
    return !g_timers.empty();
}

bool PendingHasDpcs() {
    if (g_obj_pending.prepared) return !g_obj_pending.dpcs.empty();
    std::lock_guard<std::mutex> lock(g_dpc_lock);
    return !g_dpcs.empty();
}

bool PrepareTimerDpcWorkers(std::shared_ptr<HostThreadStart>& timer, std::shared_ptr<HostThreadStart>& dpc,
                            std::string* error) {
    timer.reset();
    dpc.reset();
    g_timer_needs_new_worker = false;
    g_dpc_needs_new_worker = false;
    if (PendingHasTimers()) {
        if (PendingHasRestoredHostWorker("timer")) {
            if (!PrepareHostThread("timer", [](X86Context& ctx) { TimerLoop(ctx); }, timer, error, [] {
                    std::lock_guard<std::mutex> lock(g_timer_lock);
                    g_timer_thread = false;
                }))
                return false;
        } else {
            g_timer_needs_new_worker = true;
        }
    }
    if (PendingHasDpcs()) {
        if (PendingHasRestoredHostWorker("dpc")) {
            if (!PrepareHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); }, dpc, error, [] {
                    std::lock_guard<std::mutex> lock(g_dpc_lock);
                    g_dpc_thread = false;
                })) {
                CancelHostThread(timer);
                timer.reset();
                g_timer_needs_new_worker = false;
                return false;
            }
        } else {
            g_dpc_needs_new_worker = true;
        }
    }
    return true;
}

bool CommitTimerDpcWorkers(std::shared_ptr<HostThreadStart> timer, std::shared_ptr<HostThreadStart> dpc) {
    bool ok = true;
    if (timer) {
        {
            std::lock_guard<std::mutex> lock(g_timer_lock);
            g_timer_thread = true;
        }
        CommitHostThread(std::move(timer));
    } else if (g_timer_needs_new_worker) {
        g_timer_needs_new_worker = false;
        {
            std::lock_guard<std::mutex> lock(g_timer_lock);
            g_timer_thread = true;
        }
        if (!StartHostThread("timer", [](X86Context& ctx) { TimerLoop(ctx); }, [] {
                std::lock_guard<std::mutex> lock(g_timer_lock);
                g_timer_thread = false;
            })) {
            std::lock_guard<std::mutex> lock(g_timer_lock);
            g_timer_thread = false;
            LOGE("timer worker could not be spawned");
            ok = false;
        }
    }
    if (dpc) {
        {
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpc_thread = true;
        }
        CommitHostThread(std::move(dpc));
    } else if (g_dpc_needs_new_worker) {
        g_dpc_needs_new_worker = false;
        {
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpc_thread = true;
        }
        if (!StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); }, [] {
                std::lock_guard<std::mutex> lock(g_dpc_lock);
                g_dpc_thread = false;
            })) {
            std::lock_guard<std::mutex> lock(g_dpc_lock);
            g_dpc_thread = false;
            LOGE("dpc worker could not be spawned");
            ok = false;
        }
    }
    return ok;
}

void CancelTimerDpcWorkers(std::shared_ptr<HostThreadStart> timer, std::shared_ptr<HostThreadStart> dpc) {
    CancelHostThread(timer);
    CancelHostThread(dpc);
    g_timer_needs_new_worker = false;
    g_dpc_needs_new_worker = false;
    ResetTimerDpcWorkerFlags();
}

bool PrepareObjectState(state::SnapshotReader& r, const mem::GuestMemoryMap* map, std::string* error) {
    RollbackObjectState();
    {
        state::SnapshotReader check = r;
        if (!ValidateObjectState(check, error, nullptr, map)) return false;
    }
    PendingObjectPlan plan;
    try {
        uint32_t format = r.U32();
        if (format != kObjectStateFormat) return ObjFail(error, "kernel objects: unsupported format");
        uint32_t count = r.U32();
        plan.objs.reserve(count);
        for (uint32_t i = 0; i < count; i++) {
            ObjType type = ObjType(r.U8());
            uint32_t guest = r.U32();
            int32_t signal = r.I32(), limit = r.I32();
            uint8_t notification = r.U8();
            uint32_t owner = r.U32(), recursion = r.U32();
            std::string name = r.Str();
            ObjectRef o = CreateObjectForRestore(type);
            o->type = type;
            o->guest = guest;
            o->signal = signal;
            o->limit = limit;
            o->notification = notification != 0;
            o->owner = owner;
            o->recursion = recursion;
            o->name = std::move(name);
            o->waiters.clear();
            o->LoadExtra(r);
            plan.objs.push_back(std::move(o));
        }
        uint32_t handle_count = r.U32();
        plan.handles.resize(handle_count);
        for (auto& h : plan.handles) {
            h.first = r.U32();
            h.second = r.U32();
        }
        uint32_t ptr_count = r.U32();
        plan.ptrs.resize(ptr_count);
        for (auto& p : plan.ptrs) {
            p.guest = r.U32();
            p.id = r.U32();
            p.serial = r.U32();
        }
        uint32_t name_count = r.U32();
        plan.names.resize(name_count);
        for (auto& n : plan.names) {
            n.first = r.Str();
            n.second = r.U32();
        }
        plan.next_handle = r.U32();
        plan.serial = r.U32();
        uint32_t seq_count = r.U32();
        plan.timer_seq.resize(seq_count);
        for (auto& e : plan.timer_seq) {
            e.first = r.U32();
            e.second = r.U64();
        }
        plan.seq_next = r.U64();
        uint32_t timer_count = r.U32();
        plan.timers.resize(timer_count);
        for (auto& t : plan.timers) {
            t.remaining_ns = int64_t(r.U64());
            t.seq = r.U64();
            t.timer_id = r.U32();
            t.period_ms = r.I32();
            t.dpc = r.U32();
            t.apc_thread_id = r.U32();
            t.apc_routine = r.U32();
            t.apc_context = r.U32();
        }
        uint32_t dpc_count = r.U32();
        for (uint32_t i = 0; i < dpc_count; i++) {
            uint32_t a = r.U32(), b = r.U32(), c = r.U32();
            plan.dpcs.push_back({a, b, c});
        }
        if (!r.AtEnd()) return ObjFail(error, "kernel objects: trailing bytes");
        // Fallible host-dependent preparation (File open/resolve, disc entry lookup) happens before any live state
        // is touched. delete_on_close stays inactive until FinalizeCommit.
        for (auto& o : plan.objs) o->PrepareCommit();
        g_obj_pending = std::move(plan);
        g_obj_pending.prepared = true;
        return true;
    } catch (const state::SnapshotError& e) {
        return ObjFail(error, std::string("kernel objects: ") + e.what());
    } catch (const std::exception& e) {
        return ObjFail(error, std::string("kernel objects: ") + e.what());
    }
}

void CommitObjectState() {
    if (!g_obj_pending.prepared) return;
    PendingObjectPlan plan = std::move(g_obj_pending);
    g_obj_pending = PendingObjectPlan{};
    PrepareObjectsForRestore();
    std::vector<ObjectRef>& objs = plan.objs;
    g_objects_by_id.clear();
    g_objects_by_id.reserve(objs.size());
    for (auto& o : objs) {
        g_objects_by_id.push_back(o);
        RegisterLiveObject(o);
    }
    {
        std::lock_guard<std::mutex> lock(g_handles_lock);
        g_handles.clear();
        g_next_handle = plan.next_handle;
        for (auto& h : plan.handles) g_handles[h.first] = objs[h.second - 1];
    }
    {
        std::lock_guard<std::mutex> lock(g_ptr_lock);
        g_by_ptr.clear();
        g_serial = plan.serial;
        for (auto& p : plan.ptrs) {
            ObjectRef& o = objs[p.id - 1];
            o->guest = p.guest;
            g_by_ptr[p.guest] = {o, p.serial};
            Stamp(p.guest, p.serial);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_names_lock);
        g_names.clear();
        for (auto& n : plan.names) g_names[n.first] = objs[n.second - 1];
    }
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        g_timers = {};
        g_timer_seq.clear();
        g_seq = plan.seq_next;
        for (auto& e : plan.timer_seq) g_timer_seq[objs[e.first - 1].get()] = e.second;
        int64_t now = ObjSteadyNs();
        for (auto& t : plan.timers) {
            TimerEntry e;
            e.deadline = now + t.remaining_ns;
            e.seq = t.seq;
            e.timer = objs[t.timer_id - 1];
            e.period_ms = t.period_ms;
            e.dpc = t.dpc;
            if (t.apc_thread_id) e.apc_thread = std::static_pointer_cast<Thread>(objs[t.apc_thread_id - 1]);
            e.apc_routine = t.apc_routine;
            e.apc_context = t.apc_context;
            g_timers.push(std::move(e));
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        g_dpcs = std::move(plan.dpcs);
    }
    {
        std::lock_guard<std::mutex> lock(g_dispatch);
        g_waiters.clear();
    }
    for (auto& o : objs) o->FinalizeCommit();
}

void RollbackObjectState() { g_obj_pending = PendingObjectPlan{}; }

ObjectRef PendingObjectById(uint32_t id) {
    if (!id || id > g_obj_pending.objs.size()) return nullptr;
    return g_obj_pending.objs[id - 1];
}

uint32_t PendingObjectCount() { return uint32_t(g_obj_pending.objs.size()); }

bool RestoreObjectState(state::SnapshotReader& r, std::string* error) {
    if (!PrepareObjectState(r, nullptr, error)) return false;
    CommitObjectState();
    return true;
}

void PrepareObjectsForRestore() {
    std::vector<ObjectRef> all = CollectOldObjects();
    {
        std::lock_guard<std::mutex> lock(g_handles_lock);
        g_handles.clear();
        g_next_handle = 0x1000;
    }
    {
        std::lock_guard<std::mutex> lock(g_ptr_lock);
        g_by_ptr.clear();
        g_serial = 1;
    }
    {
        std::lock_guard<std::mutex> lock(g_names_lock);
        g_names.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_timer_lock);
        g_timers = {};
        g_timer_seq.clear();
        g_seq = 1;
        g_timer_thread = false;
    }
    {
        std::lock_guard<std::mutex> lock(g_dpc_lock);
        g_dpcs.clear();
        g_dpc_thread = false;
    }
    for (auto& o : all) {
        o->PrepareDiscard();
        o->waiters.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_dispatch);
        g_waiters.clear();
    }
    g_objects_by_id.clear();
}

void SuspendOldFileHandlesForRestore() {
    for (auto& o : CollectOldObjects()) o->SuspendForRestore();
}

void ResumeOldFileHandlesAfterFailedRestore() {
    for (auto& o : CollectOldObjects()) o->ResumeAfterFailedRestore();
}

ObjectRef ObjectById(uint32_t id) {
    if (!id || id > g_objects_by_id.size()) return nullptr;
    return g_objects_by_id[id - 1].lock();
}

uint32_t ObjectCount() {
    std::lock_guard<std::mutex> lock(g_live_lock);
    for (auto it = g_live_objects.begin(); it != g_live_objects.end();) {
        if (it->expired())
            it = g_live_objects.erase(it);
        else
            ++it;
    }
    return uint32_t(g_live_objects.size());
}

ThreadRef TakeRestoredHostWorker(const std::string& name) {
    for (auto& weak : g_objects_by_id) {
        ObjectRef o = weak.lock();
        if (!o || o->type != ObjType::Thread) continue;
        auto t = std::static_pointer_cast<Thread>(o);
        if (t->host_worker && !t->host_worker_claimed && t->ctx == nullptr && t->name == name) {
            t->host_worker_claimed = true;
            return t;
        }
    }
    return nullptr;
}

ThreadRef TakePendingRestoredHostWorker(const std::string& name) {
    for (auto& o : g_obj_pending.objs) {
        if (!o || o->type != ObjType::Thread) continue;
        auto t = std::static_pointer_cast<Thread>(o);
        if (t->host_worker && !t->host_worker_claimed && t->ctx == nullptr && t->name == name) {
            t->host_worker_claimed = true;
            return t;
        }
    }
    return nullptr;
}

bool PendingHasRestoredHostWorker(const std::string& name) {
    for (auto& o : g_obj_pending.objs) {
        if (!o || o->type != ObjType::Thread) continue;
        auto t = std::static_pointer_cast<Thread>(o);
        if (t->host_worker && !t->host_worker_claimed && t->ctx == nullptr && t->name == name) return true;
    }
    return false;
}

void RestampObjectBindings() {
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    for (auto& [guest, e] : g_by_ptr) Stamp(guest, e.serial);
}

}  // namespace kernel
