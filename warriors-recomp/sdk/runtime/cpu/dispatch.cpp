#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "state/exec.h"

#ifdef _WIN32
#include <intrin.h>
#else
#include <x86intrin.h>
#endif

#ifdef _WIN32
// the C runtime functions the game code DLL calls, passed on to the DLLs that have them
#pragma comment(linker, "/EXPORT:memcpy=vcruntime140.memcpy")
#pragma comment(linker, "/EXPORT:memmove=vcruntime140.memmove")
#pragma comment(linker, "/EXPORT:memset=vcruntime140.memset")
#pragma comment(linker, "/EXPORT:__CxxFrameHandler3=vcruntime140.__CxxFrameHandler3")
#pragma comment(linker, "/EXPORT:_CxxThrowException=vcruntime140._CxxThrowException")
#pragma comment(linker, "/EXPORT:sin=ucrtbase.sin")
#pragma comment(linker, "/EXPORT:cos=ucrtbase.cos")
#pragma comment(linker, "/EXPORT:tan=ucrtbase.tan")
#pragma comment(linker, "/EXPORT:atan2=ucrtbase.atan2")
#pragma comment(linker, "/EXPORT:fmod=ucrtbase.fmod")
#pragma comment(linker, "/EXPORT:remainder=ucrtbase.remainder")
#pragma comment(linker, "/EXPORT:sqrt=ucrtbase.sqrt")
#pragma comment(linker, "/EXPORT:sqrtf=ucrtbase.sqrtf")
#pragma comment(linker, "/EXPORT:log2=ucrtbase.log2")
#pragma comment(linker, "/EXPORT:exp2=ucrtbase.exp2")
#pragma comment(linker, "/EXPORT:ldexp=ucrtbase.ldexp")
#pragma comment(linker, "/EXPORT:frexp=ucrtbase.frexp")
#endif

namespace {

std::vector<X86Func*> g_table;  // one slot per code byte
std::vector<bool> g_continuation;
uint32_t g_lo = 0, g_hi = 0;
uint32_t g_image_lo = 0, g_image_hi = 0, g_kernel_thunk = 0;
uint32_t g_build_stamp = 0;
#ifdef _WIN32
// the recompiled code's tables, exported by the game code DLL
const X86FuncMapping* g_mappings = nullptr;
const X86ResumeMapping* g_ranges = nullptr;
const uint32_t* g_continuations = nullptr;
uint32_t g_entry = 0;
#else
// the headless harness links them in
const X86FuncMapping* g_mappings = X86FuncMappings;
const X86ResumeMapping* g_ranges = X86FuncRanges;
const uint32_t* g_continuations = X86Continuations;
uint32_t g_entry = X86EntryPoint;
#endif

struct ResumeEntry {
    uint32_t point, function;
    X86Func* body;
};
std::vector<ResumeEntry> g_resume_table;
uint32_t g_range_count = 0, g_function_count = 0, g_continuation_count = 0;
bool g_ready = false;

constexpr size_t kMaxTableEntries = 4u << 20;
constexpr uint32_t kMaxCodeSpan = 64u << 20;  // 64 MB of code bytes is far beyond any real image

struct Export {
    const char* name = nullptr;
    kernel::KernelFn fn = nullptr;
    uint32_t data = 0;
};
Export g_exports[400];

}  // namespace

// synthetic guest addresses for kernel functions reached through a pointer
constexpr uint32_t kKernelThunkBase = 0xFE000000;

namespace dispatch {

namespace {

struct CandidateTables {
    const X86FuncMapping* maps = nullptr;
    const X86ResumeMapping* ranges = nullptr;
    const uint32_t* conts = nullptr;
    uint32_t lo = 0, hi = 0, entry = 0, image_lo = 0, image_hi = 0, kthunk = 0, stamp = 0;
};

struct ValidatedTables {
    std::vector<X86Func*> table;
    std::vector<bool> continuation;
    std::vector<ResumeEntry> resume;
    uint32_t function_count = 0, range_count = 0, continuation_count = 0;
};

// Transactional validation: every table is checked into local storage first. On rejection the committed state is
// cleared to a clean uninitialised state so Find/FindResume never touch partial tables or stale counts.
void ClearCommitted() {
    g_table.clear();
    g_continuation.clear();
    g_resume_table.clear();
    g_ready = false;
    g_range_count = g_function_count = g_continuation_count = 0;
    g_lo = g_hi = g_entry = 0;
    g_image_lo = g_image_hi = g_kernel_thunk = g_build_stamp = 0;
    g_mappings = nullptr;
    g_ranges = nullptr;
    g_continuations = nullptr;
}

bool ValidateTables(const CandidateTables& c, ValidatedTables& out) {
    if (!c.maps || !c.ranges || !c.conts) {
        LOGE("dispatch: generated code tables are missing");
        return false;
    }
    if (c.hi <= c.lo) {
        LOGE("dispatch: invalid code range %08X..%08X", c.lo, c.hi);
        return false;
    }
    const uint64_t span = uint64_t(c.hi) - c.lo;
    if (span > kMaxCodeSpan) {
        LOGE("dispatch: code range %08X..%08X exceeds the %u byte limit", c.lo, c.hi, kMaxCodeSpan);
        return false;
    }
    out.table.assign(size_t(span), nullptr);
    const X86FuncMapping* m = c.maps;
    for (; m->host; m++) {
        if (out.function_count >= kMaxTableEntries) {
            LOGE("dispatch: function table is not zero terminated");
            return false;
        }
        if (m->guest < c.lo || m->guest >= c.hi) {
            LOGE("dispatch: function entry %08X outside code range %08X..%08X", m->guest, c.lo, c.hi);
            return false;
        }
        X86Func*& slot = out.table[m->guest - c.lo];
        if (slot) {
            LOGE("dispatch: duplicate function mapping for %08X", m->guest);
            return false;
        }
        slot = m->host;
        out.function_count++;
    }
    if (m->guest != 0) {
        LOGE("dispatch: malformed function table terminator (guest %08X with null host)", m->guest);
        return false;
    }
    uint32_t last_point = 0, last_function = 0;
    bool first = true;
    for (const X86ResumeMapping* r = c.ranges;; r++) {
        if (!r->point && !r->function && !r->body) break;
        if (out.range_count >= kMaxTableEntries) {
            LOGE("dispatch: resume range table is not zero terminated");
            return false;
        }
        if (!r->body || !r->point || !r->function) {
            LOGE("dispatch: malformed resume range entry point=%08X function=%08X body=%p", r->point, r->function,
                 static_cast<void*>(r->body));
            return false;
        }
        if (r->function < c.lo || r->function >= c.hi || r->point < c.lo || r->point >= c.hi) {
            LOGE("dispatch: invalid resume range entry point=%08X function=%08X body=%p", r->point, r->function,
                 static_cast<void*>(r->body));
            return false;
        }
        if (!out.table[r->function - c.lo]) {
            LOGE("dispatch: resume range function %08X is not in the function table", r->function);
            return false;
        }
        // sorted by (point, function); overlapping function bodies may own the same guest resume VA, but duplicate
        // ownership pairs and out-of-order entries are rejected
        if (!first && (r->point < last_point || (r->point == last_point && r->function <= last_function))) {
            LOGE("dispatch: resume range table is not strictly sorted at point=%08X function=%08X", r->point, r->function);
            return false;
        }
        first = false;
        last_point = r->point;
        last_function = r->function;
        out.resume.push_back({r->point, r->function, r->body});
        out.range_count++;
    }
    out.continuation.assign(size_t(span), false);
    for (const uint32_t* p = c.conts; *p; p++) {
        if (out.continuation_count >= kMaxTableEntries) {
            LOGE("dispatch: continuation table is not zero terminated");
            return false;
        }
        uint32_t va = *p;
        if (va < c.lo || va >= c.hi) {
            LOGE("dispatch: continuation %08X outside code range %08X..%08X", va, c.lo, c.hi);
            return false;
        }
        if (out.continuation[va - c.lo]) {
            LOGE("dispatch: duplicate continuation %08X", va);
            return false;
        }
        out.continuation[va - c.lo] = true;
        out.continuation_count++;
    }
    return true;
}

bool CommitCandidate(const CandidateTables& c) {
    ValidatedTables v;
    if (!ValidateTables(c, v)) {
        ClearCommitted();
        return false;
    }
    g_lo = c.lo;
    g_hi = c.hi;
    g_entry = c.entry;
    g_image_lo = c.image_lo;
    g_image_hi = c.image_hi;
    g_kernel_thunk = c.kthunk;
    g_build_stamp = c.stamp;
    g_mappings = c.maps;
    g_ranges = c.ranges;
    g_continuations = c.conts;
    g_table = std::move(v.table);
    g_continuation = std::move(v.continuation);
    g_resume_table = std::move(v.resume);
    g_function_count = v.function_count;
    g_range_count = v.range_count;
    g_continuation_count = v.continuation_count;
    g_ready = true;
    return true;
}

}  // namespace

#ifdef _WIN32
// the game code DLL and its tables; data comes by name, as the delay loaded imports carry only functions
bool Load(const std::filesystem::path& dll) {
    HMODULE m = LoadLibraryW(dll.c_str());
    if (!m) return false;
    CandidateTables c;
    c.maps = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(m, "X86FuncMappings"));
    c.ranges = reinterpret_cast<const X86ResumeMapping*>(GetProcAddress(m, "X86FuncRanges"));
    c.conts = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86Continuations"));
    auto* lo = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86CodeBase"));
    auto* hi = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86CodeEnd"));
    auto* entry = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86EntryPoint"));
    auto* image_lo = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86ImageBase"));
    auto* image_hi = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86ImageEnd"));
    auto* kthunk = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86KernelThunk"));
    auto* stamp = reinterpret_cast<const uint32_t*>(GetProcAddress(m, "X86BuildStamp"));
    if (!c.maps || !c.ranges || !c.conts || !lo || !hi || !entry || !image_lo || !image_hi || !kthunk || !stamp) {
        LOGE("dispatch: %s does not export the savestate code tables", dll.string().c_str());
        FreeLibrary(m);
        ClearCommitted();
        return false;
    }
    c.lo = *lo;
    c.hi = *hi;
    c.entry = *entry;
    c.image_lo = *image_lo;
    c.image_hi = *image_hi;
    c.kthunk = *kthunk;
    c.stamp = *stamp;
    if (!CommitCandidate(c)) {
        LOGE("dispatch: generated code tables in %s failed validation", dll.string().c_str());
        FreeLibrary(m);
        return false;
    }
    LOGI("dispatch: loaded %s, %u functions over %08X..%08X, %u resume points, %u continuations", dll.filename().string().c_str(),
         g_function_count, g_lo, g_hi, g_range_count, g_continuation_count);
    return true;
}
#endif

uint32_t EntryPoint() { return g_entry; }
bool InCode(uint32_t va) { return g_ready && va >= g_lo && va < g_hi; }

// binds tables linked directly into the executable (synthetic tests); the Windows runtime uses Load() for the DLL
void SetEmbeddedTables(const X86FuncMapping* maps, const X86ResumeMapping* ranges, const uint32_t* conts, uint32_t code_lo,
                       uint32_t code_hi, uint32_t entry, uint32_t image_lo, uint32_t image_hi, uint32_t kthunk,
                       uint32_t build_stamp) {
    g_ready = false;
    g_table.clear();
    g_continuation.clear();
    g_resume_table.clear();
    g_range_count = g_function_count = g_continuation_count = 0;
    g_mappings = maps;
    g_ranges = ranges;
    g_continuations = conts;
    g_lo = code_lo;
    g_hi = code_hi;
    g_entry = entry;
    g_image_lo = image_lo;
    g_image_hi = image_hi;
    g_kernel_thunk = kthunk;
    g_build_stamp = build_stamp;
}

bool Init() {
#ifdef _WIN32
    // Load() already validated and committed the DLL tables. If Load() was never called there is nothing to bind.
    if (g_ready) return true;
    if (!g_mappings) return false;
#endif
#ifndef _WIN32
    if (!g_mappings) {
        g_mappings = X86FuncMappings;
        g_ranges = X86FuncRanges;
        g_continuations = X86Continuations;
        g_lo = X86CodeBase;
        g_hi = X86CodeEnd;
        g_entry = X86EntryPoint;
        g_image_lo = X86ImageBase;
        g_image_hi = X86ImageEnd;
        g_kernel_thunk = X86KernelThunk;
        g_build_stamp = X86BuildStamp;
    }
#endif
    CandidateTables c;
    c.maps = g_mappings;
    c.ranges = g_ranges;
    c.conts = g_continuations;
    c.lo = g_lo;
    c.hi = g_hi;
    c.entry = g_entry;
    c.image_lo = g_image_lo;
    c.image_hi = g_image_hi;
    c.kthunk = g_kernel_thunk;
    c.stamp = g_build_stamp;
    if (!CommitCandidate(c)) {
        LOGE("dispatch: generated code tables failed validation");
        return false;
    }
    LOGI("dispatch: %u functions over %08X..%08X, %u resume points, %u continuations", g_function_count, g_lo, g_hi,
         g_range_count, g_continuation_count);
    return true;
}

X86Func* Find(uint32_t guest) {
    if (!g_ready || guest < g_lo || guest >= g_hi) return nullptr;
    size_t i = size_t(guest - g_lo);
    return i < g_table.size() ? g_table[i] : nullptr;
}

static size_t LowerBoundResume(uint32_t pc) {
    size_t lo = 0, hi = g_resume_table.size();
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (g_resume_table[mid].point < pc)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

X86Func* FindResumeOwner(uint32_t pc, uint32_t preferred_function) {
    if (!g_ready) return nullptr;
    size_t i = LowerBoundResume(pc);
    if (i >= g_resume_table.size() || g_resume_table[i].point != pc) return nullptr;
    if (!preferred_function) return g_resume_table[i].body;
    for (; i < g_resume_table.size() && g_resume_table[i].point == pc; i++)
        if (g_resume_table[i].function == preferred_function) return g_resume_table[i].body;
    return nullptr;
}

X86Func* FindResumeBody(uint32_t pc) { return FindResumeOwner(pc, 0); }

bool FindResume(uint32_t pc, uint32_t& function, X86Func*& body) {
    if (!g_ready) return false;
    size_t i = LowerBoundResume(pc);
    if (i >= g_resume_table.size() || g_resume_table[i].point != pc) return false;
    function = g_resume_table[i].function;
    body = g_resume_table[i].body;
    return true;
}

// host code the guest may call through a pointer gets an address in this range
constexpr uint32_t kHostThunkBase = 0xFD000000;
static std::vector<X86Func*> g_host_thunks;
static std::mutex g_host_lock;

uint32_t HostThunk(X86Func* fn) {
    std::lock_guard<std::mutex> lock(g_host_lock);
    for (size_t i = 0; i < g_host_thunks.size(); i++)
        if (g_host_thunks[i] == fn) return kHostThunkBase + uint32_t(i) * 4;
    g_host_thunks.push_back(fn);
    return kHostThunkBase + uint32_t(g_host_thunks.size() - 1) * 4;
}

uint32_t KernelThunkAddress(uint32_t ordinal) { return kKernelThunkBase + ordinal * 4; }

}  // namespace dispatch

namespace state {
AbiFingerprint CurrentAbiFingerprint() {
    AbiFingerprint f;
    f.abi_version = kSnapshotAbiVersion;
    f.context_size = uint32_t(sizeof(X86Context));
    f.context_pc_offset = uint32_t(offsetof(X86Context, pc));
    f.context_last_ret_offset = uint32_t(offsetof(X86Context, last_ret));
    f.context_resume_pc_offset = uint32_t(offsetof(X86Context, resume_pc));
    f.context_host_offset = uint32_t(offsetof(X86Context, host));
    f.resume_range_count = g_range_count;
    f.function_count = g_function_count;
    f.continuation_count = g_continuation_count;
    f.code_base = g_lo;
    f.code_end = g_hi;
    f.image_base = g_image_lo;
    f.image_end = g_image_hi;
    f.entry_point = g_entry;
    f.kernel_thunk = g_kernel_thunk;
    f.build_stamp = g_build_stamp;
    return f;
}
}  // namespace state

void x86_icall(X86Context& ctx, uint8_t* base, uint32_t target) {
    ctx.last_icall = target;
    if (g_ready && target >= g_lo && target < g_hi && size_t(target - g_lo) < g_continuation.size() &&
        g_continuation[target - g_lo])
        throw X86Resume{target, ctx.esp};
    if (X86Func* f = dispatch::Find(target)) {
        f(ctx, base);
        return;
    }
    if (target >= kKernelThunkBase && target < kKernelThunkBase + 400 * 4) {
        x86_kernel(ctx, base, (target - kKernelThunkBase) / 4);
        return;
    }
    if (target >= dispatch::kHostThunkBase) {
        size_t i = (target - dispatch::kHostThunkBase) / 4;
        X86Func* f = nullptr;
        {
            std::lock_guard<std::mutex> lock(dispatch::g_host_lock);
            if (i < dispatch::g_host_thunks.size()) f = dispatch::g_host_thunks[i];
        }
        if (f) {
            f(ctx, base);
            return;
        }
    }
    uint32_t ret = kernel::R32(ctx.esp);
    LOGE("indirect call to %08X has no recompiled function (return address %08X, esp %08X)", target, ret, ctx.esp);
    LOGE("add 0x%X to [functions] in the image's config/*.toml and rebuild", target);
    x86_trap(ctx, ret, "indirect call to unknown code");
}

void x86_resume(X86Context& ctx, uint8_t* base, const X86Resume& r) {
    ctx.esp = r.esp;
    X86Func* f = dispatch::Find(r.target);
    if (!f) x86_trap(ctx, r.target, "resume continuation is not a recompiled function");
    state::ExecState& es = state::EnsureExec(ctx);
    state::SuppressAdopt suppress(es);
    f(ctx, base);
}

void x86_kernel(X86Context& ctx, uint8_t* base, uint32_t ordinal) {
    if (ordinal < 400 && g_exports[ordinal].fn) {
        state::ExecState& es = state::EnsureExec(ctx);
        es.kernel_stack.push_back(state::KernelCall{ordinal, ctx.esp, state::KernelReplaySafe(ordinal)});
        struct Pop {
            state::ExecState& es;
            ~Pop() {
                if (!es.kernel_stack.empty()) es.kernel_stack.pop_back();
            }
        } pop{es};
        g_exports[ordinal].fn(ctx, base);
        return;
    }
    LOGE("kernel export %u (%s) is not implemented, return address %08X", ordinal, kernel::ExportName(ordinal),
         kernel::R32(ctx.esp));
    x86_trap(ctx, kernel::R32(ctx.esp), "unimplemented kernel export");
}

namespace kernel {

void RegisterExport(uint32_t ordinal, const char* name, KernelFn fn) {
    g_exports[ordinal].name = name;
    g_exports[ordinal].fn = fn;
}

static uint32_t g_kdata_next = mem::kKernelDataBase + 0x1000;

uint32_t KernelDataNext() { return g_kdata_next; }
void SetKernelDataNext(uint32_t next) { g_kdata_next = next; }

uint32_t RegisterData(uint32_t ordinal, const char* name, uint32_t size) {
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    if (g_exports[ordinal].data) return g_exports[ordinal].data;
    uint32_t a = (g_kdata_next + 15) & ~15u;
    g_kdata_next = a + ((size + 15) & ~15u);
    g_exports[ordinal].name = name;
    g_exports[ordinal].data = a;
    return a;
}

uint32_t DataAddress(uint32_t ordinal) { return ordinal < 400 ? g_exports[ordinal].data : 0; }
const char* ExportName(uint32_t ordinal) { return ordinal < 400 && g_exports[ordinal].name ? g_exports[ordinal].name : OrdinalName(ordinal); }
bool HasExport(uint32_t ordinal) { return ordinal < 400 && (g_exports[ordinal].fn || g_exports[ordinal].data); }

uint32_t CallGuest(X86Context& ctx, uint32_t fn, const uint32_t* args, size_t count) {
    // Host -> guest re-entry under guest/host frames: safepoints defer until this returns, and the full CPU state is
    // restored on normal return so guest callbacks cannot clobber the host caller's guest context.
    state::NestedCallEnter(ctx);
    struct Leave {
        X86Context& ctx;
        ~Leave() { state::NestedCallLeave(ctx); }
    } leave{ctx};
    void* host = ctx.host;
    X86Context saved = ctx;
    for (const uint32_t* p = args + count; p != args;) {
        ctx.esp -= 4;
        W32(ctx.esp, *--p);
    }
    ctx.esp -= 4;
    W32(ctx.esp, 0xFFFFFFF0u);  // never used as a target, calls return through the host stack
    x86_icall(ctx, g_base, fn);
    uint32_t result = ctx.eax;
    ctx = saved;
    ctx.host = host;
    return result;
}

}  // namespace kernel

namespace kernel {
// return addresses found on the guest stack, the cheapest way to place a guest event
void LogGuestStack(X86Context& ctx, int words) {
    LOGE("  eax %08X ecx %08X edx %08X ebx %08X esp %08X ebp %08X esi %08X edi %08X", ctx.eax, ctx.ecx, ctx.edx, ctx.ebx,
         ctx.esp, ctx.ebp, ctx.esi, ctx.edi);
    for (int i = 0; i < words; i++) {
        uint32_t a = ctx.esp + uint32_t(i) * 4;
        if (!mem::IsCommitted(a)) break;
        uint32_t v = R32(a);
        if (dispatch::InCode(v)) LOGE("  [esp+%03X] %08X", i * 4, v);
    }
}
}  // namespace kernel

void x86_trap(X86Context& ctx, uint32_t va, const char* what) {
    LOGE("guest trap at %08X: %s", va, what);
    kernel::LogGuestStack(ctx, 64);
    logx::Flush();
#ifdef _WIN32
    __debugbreak();
#endif
    std::abort();
}

uint32_t x86_trace(X86Context& ctx, uint32_t va, uint32_t ret) {
    using kernel::R32;
    if (!ret) {
        ret = R32(ctx.esp);
        LOGI("trace %08X from %08X (%08X, %08X, %08X, %08X) ecx %08X", va, ret, R32(ctx.esp + 4), R32(ctx.esp + 8),
             R32(ctx.esp + 12), R32(ctx.esp + 16), ctx.ecx);
    } else {
        LOGI("trace %08X returned %08X to %08X", va, ctx.eax, ret);
    }
    return ret;
}

void x86_priv(X86Context& ctx, uint32_t va, const char* what) {
    static std::mutex m;
    static std::unordered_set<uint32_t> seen;
    std::lock_guard<std::mutex> lock(m);
    if (seen.insert(va).second) LOGW("privileged instruction %s at %08X ignored", what, va);
    (void)ctx;
}

// the guest measured time against a 733.33 MHz time stamp counter
namespace {
std::atomic<int64_t> g_tsc_base_ns{INT64_MIN};

int64_t SteadyNs() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t EnsureTscBase() {
    int64_t base = g_tsc_base_ns.load(std::memory_order_acquire);
    if (base == INT64_MIN) {
        int64_t now = SteadyNs();
        int64_t expected = INT64_MIN;
        if (g_tsc_base_ns.compare_exchange_strong(expected, now, std::memory_order_acq_rel))
            base = now;
        else
            base = expected;
    }
    return base;
}
}  // namespace

uint64_t x86_rdtsc() {
    int64_t ns = SteadyNs() - EnsureTscBase();
    if (ns < 0) ns = 0;
    uint64_t sec = uint64_t(ns) / 1000000000ull, rem = uint64_t(ns) % 1000000000ull;
    return sec * 733333333ull + rem * 733333333ull / 1000000000ull;
}

namespace state {
uint64_t RdtscValue() { return x86_rdtsc(); }
void RestoreRdtscValue(uint64_t ticks) {
    if (ticks > kernel::kMaxTscTicks) ticks = kernel::kMaxTscTicks;
    uint64_t sec = ticks / 733333333ull, rem = ticks % 733333333ull;
    uint64_t ns = sec * 1000000000ull + rem * 1000000000ull / 733333333ull;
    g_tsc_base_ns.store(SteadyNs() - int64_t(ns), std::memory_order_release);
}
}  // namespace state

void x86_cpuid(X86Context& ctx) {
    switch (ctx.eax) {
        case 0:
            ctx.eax = 2;
            ctx.ebx = 0x756E6547;  // GenuineIntel
            ctx.edx = 0x49656E69;
            ctx.ecx = 0x6C65746E;
            break;
        case 1:
            ctx.eax = 0x0000068A;  // family 6 model 8, Pentium III Coppermine
            ctx.ebx = 0;
            ctx.ecx = 0;
            ctx.edx = 0x0383F9FF;  // fpu tsc cx8 cmov mmx fxsr sse
            break;
        default:
            ctx.eax = ctx.ebx = ctx.ecx = ctx.edx = 0;
            break;
    }
}
