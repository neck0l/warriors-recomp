#include "kernel/memory.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace mem {

using state::SnapshotReader;
using state::SnapshotWriter;

static uint8_t* g_base = nullptr;
static std::recursive_mutex g_lock;

uint8_t* Base() { return g_base; }

// physical memory shows at 0x80000000 and again at 0xF0000000 (write combined view)
static bool InPhysical(uint32_t va) {
    return (va >= kContiguousBase && va < kContiguousBase + kPhysicalSize) ||
           (va >= kWriteCombineBase && va < kWriteCombineBase + kPhysicalSize);
}

bool Init() {
    const uint64_t size = 1ull << 32;
#ifdef _WIN32
    HANDLE ram = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kPhysicalSize, nullptr);
    // a fixed base keeps crash dumps comparable between runs
    for (uint64_t hint : {0x100000000ull, 0x200000000ull, 0x300000000ull, 0ull}) {
        uint8_t* b = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(hint), size, MEM_RESERVE, PAGE_NOACCESS));
        if (!b) continue;
        VirtualFree(b, 0, MEM_RELEASE);
        // reserve around the two physical windows, then map the same memory into both
        const uint64_t cuts[][2] = {{0, kContiguousBase},
                                    {kContiguousBase + kPhysicalSize, kWriteCombineBase},
                                    {kWriteCombineBase + kPhysicalSize, size}};
        bool ok = ram != nullptr;
        for (auto& c : cuts)
            ok = ok && VirtualAlloc(b + c[0], size_t(c[1] - c[0]), MEM_RESERVE, PAGE_NOACCESS) == b + c[0];
        ok = ok && MapViewOfFileEx(ram, FILE_MAP_ALL_ACCESS, 0, 0, kPhysicalSize, b + kContiguousBase) == b + kContiguousBase;
        ok = ok && MapViewOfFileEx(ram, FILE_MAP_ALL_ACCESS, 0, 0, kPhysicalSize, b + kWriteCombineBase) == b + kWriteCombineBase;
        if (ok) {
            g_base = b;
            break;
        }
        for (auto& c : cuts) VirtualFree(b + c[0], 0, MEM_RELEASE);
        UnmapViewOfFile(b + kContiguousBase);
        UnmapViewOfFile(b + kWriteCombineBase);
    }
#else
    void* p = mmap(reinterpret_cast<void*>(0x100000000ull), size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g_base = p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
    int fd = g_base ? memfd_create("ram", 0) : -1;
    if (fd < 0 || ftruncate(fd, kPhysicalSize) ||
        mmap(g_base + kContiguousBase, kPhysicalSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED ||
        mmap(g_base + kWriteCombineBase, kPhysicalSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == MAP_FAILED)
        g_base = nullptr;
#endif
    if (!g_base) {
        LOGE("memory: could not reserve the 4 GB guest space");
        return false;
    }
    LOGI("memory: guest space at %p", static_cast<void*>(g_base));
    return true;
}

// page commit map, one byte per 4 KB page
static std::vector<uint8_t> g_committed(0x100000, 0);

bool Commit(uint32_t va, uint32_t size) {
    if (!size || InPhysical(va)) return true;
    uint32_t first = va & ~(kPage - 1);
    uint64_t end = (uint64_t(va) + size + kPage - 1) & ~uint64_t(kPage - 1);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
#ifdef _WIN32
    if (!VirtualAlloc(g_base + first, size_t(end - first), MEM_COMMIT, PAGE_READWRITE)) {
        LOGE("memory: commit %08X+%X failed", first, uint32_t(end - first));
        return false;
    }
#else
    if (mprotect(g_base + first, size_t(end - first), PROT_READ | PROT_WRITE)) {
        LOGE("memory: commit %08X+%X failed", first, uint32_t(end - first));
        return false;
    }
#endif
    for (uint64_t p = first; p < end; p += kPage) g_committed[size_t(p >> 12)] = 1;
    return true;
}

void Decommit(uint32_t va, uint32_t size) {
    if (InPhysical(va)) return;
    uint32_t first = va & ~(kPage - 1);
    uint64_t end = (uint64_t(va) + size + kPage - 1) & ~uint64_t(kPage - 1);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
#ifdef _WIN32
    VirtualFree(g_base + first, size_t(end - first), MEM_DECOMMIT);
#else
    madvise(g_base + first, size_t(end - first), MADV_DONTNEED);
    mprotect(g_base + first, size_t(end - first), PROT_NONE);
#endif
    for (uint64_t p = first; p < end; p += kPage) g_committed[size_t(p >> 12)] = 0;
}

bool IsCommitted(uint32_t va) { return InPhysical(va) || g_committed[va >> 12] != 0; }

bool IsRangeCommitted(uint32_t va, uint32_t size) {
    if (!size) return true;
    uint64_t end = uint64_t(va) + size;
    if (end > (1ull << 32)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (uint64_t p = va >> 12; p <= (end - 1) >> 12; p++) {
        uint32_t page_va = uint32_t(p << 12);
        if (InPhysical(page_va)) continue;
        if (p >= g_committed.size() || !g_committed[size_t(p)]) return false;
    }
    return true;
}

// first fit allocator over a guest range
class Ranges {
public:
    void Init(uint32_t start, uint32_t size) { free_[start] = size; }

    void Remove(uint32_t start, uint32_t size) {
        // carve a fixed range out of the free list
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            uint32_t fs = it->first, fz = it->second;
            if (start >= fs && uint64_t(start) + size <= uint64_t(fs) + fz) {
                free_.erase(it);
                if (start > fs) free_[fs] = start - fs;
                if (uint64_t(start) + size < uint64_t(fs) + fz) free_[start + size] = uint32_t(uint64_t(fs) + fz - start - size);
                return;
            }
        }
    }

    uint32_t Alloc(uint32_t size, uint32_t align, uint32_t lo, uint32_t hi, bool top_down) {
        if (!align) align = 1;
        if (top_down) {
            for (auto it = free_.rbegin(); it != free_.rend(); ++it) {
                uint64_t fs = it->first, fe = fs + it->second;
                uint64_t e = std::min<uint64_t>(fe, uint64_t(hi) + 1);
                if (e < size) continue;
                uint64_t a = (e - size) & ~uint64_t(align - 1);
                if (a < fs || a < lo) continue;
                Take(uint32_t(a), size);
                return uint32_t(a);
            }
            return 0;
        }
        for (auto& [fs, fz] : free_) {
            uint64_t a = std::max<uint64_t>(fs, lo);
            a = (a + align - 1) & ~uint64_t(align - 1);
            if (a + size <= uint64_t(fs) + fz && a + size - 1 <= hi) {
                Take(uint32_t(a), size);
                return uint32_t(a);
            }
        }
        return 0;
    }

    bool IsFree(uint32_t start, uint32_t size) const {
        auto it = free_.upper_bound(start);
        if (it == free_.begin()) return false;
        --it;
        return uint64_t(start) + size <= uint64_t(it->first) + it->second;
    }

    bool Free(uint32_t a, uint32_t* size_out = nullptr) {
        auto it = used_.find(a);
        if (it == used_.end()) return false;
        uint32_t size = it->second;
        used_.erase(it);
        if (size_out) *size_out = size;
        Release(a, size);
        return true;
    }

    void Release(uint32_t a, uint32_t size) {
        auto n = free_.emplace(a, size).first;
        auto next = std::next(n);
        if (next != free_.end() && n->first + n->second == next->first) {
            n->second += next->second;
            free_.erase(next);
        }
        if (n != free_.begin()) {
            auto prev = std::prev(n);
            if (prev->first + prev->second == n->first) {
                prev->second += n->second;
                free_.erase(n);
            }
        }
    }

    void Forget(uint32_t a) { used_.erase(a); }

    uint32_t SizeOf(uint32_t a) const {
        auto it = used_.find(a);
        return it == used_.end() ? 0 : it->second;
    }

    uint64_t Used() const {
        uint64_t n = 0;
        for (auto& u : used_) n += u.second;
        return n;
    }

    const std::map<uint32_t, uint32_t>& FreeMap() const { return free_; }
    const std::map<uint32_t, uint32_t>& UsedMap() const { return used_; }
    void Restore(std::map<uint32_t, uint32_t> free_map, std::map<uint32_t, uint32_t> used_map) {
        free_ = std::move(free_map);
        used_ = std::move(used_map);
    }

private:
    void Take(uint32_t a, uint32_t size) {
        Remove(a, size);
        used_[a] = size;
    }
    std::map<uint32_t, uint32_t> free_;
    std::map<uint32_t, uint32_t> used_;
};

static Ranges g_contig, g_system, g_stacks;
static std::map<uint32_t, uint32_t> g_stack_tops;
static bool g_ranges_ready = false;

struct Reservation {
    uint32_t size;
    uint32_t protect;
    std::vector<uint8_t> commit;  // per page
};
static std::map<uint32_t, Reservation> g_reserved;
static Ranges g_user;

static void EnsureRanges() {
    if (g_ranges_ready) return;
    g_ranges_ready = true;
    g_contig.Init(kContiguousBase + kKernelDataSize, kPhysicalSize - kKernelDataSize);
    g_system.Init(kSystemBase, kSystemSize);
    g_stacks.Init(kStackBase, kStackSize);
    g_user.Init(kUserLow, kUserHigh - kUserLow);
    Commit(kKernelDataBase, kKernelDataSize);
}

void ReserveImage(uint32_t base, uint32_t size) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    uint32_t b = base & ~0xFFFFu;
    uint32_t e = (base + size + 0xFFFF) & ~0xFFFFu;
    g_user.Remove(b, e - b);
    Reservation r{e - b, 4, std::vector<uint8_t>((e - b) / kPage, 1)};  // 4 is PAGE_READWRITE
    g_reserved[b] = std::move(r);
    Commit(b, e - b);
}

static Reservation* FindReservation(uint32_t addr, uint32_t* start) {
    auto it = g_reserved.upper_bound(addr);
    if (it == g_reserved.begin()) return nullptr;
    --it;
    if (addr >= it->first + it->second.size) return nullptr;
    *start = it->first;
    return &it->second;
}

uint32_t AllocateVirtual(uint32_t& base, uint32_t& size, uint32_t type, uint32_t protect) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    if (!size) return 0xC000000D;  // STATUS_INVALID_PARAMETER
    bool reserve = type & kMemReserve;
    bool commit = type & kMemCommit;
    if (!base && commit) reserve = true;
    if (reserve) {
        uint32_t sz = (size + 0xFFFF) & ~0xFFFFu;
        uint32_t a;
        if (base) {
            a = base & ~0xFFFFu;
            sz = ((base + size + 0xFFFF) & ~0xFFFFu) - a;
            if (!g_user.IsFree(a, sz)) return 0xC0000018;  // STATUS_CONFLICTING_ADDRESSES
            g_user.Remove(a, sz);
        } else {
            a = g_user.Alloc(sz, 0x10000, kUserLow, kUserHigh - 1, type & kMemTopDown);
            if (!a) return 0xC0000017;  // STATUS_NO_MEMORY
            g_user.Forget(a);
        }
        g_reserved[a] = Reservation{sz, protect, std::vector<uint8_t>(sz / kPage, 0)};
        base = a;
        size = sz;
    }
    if (commit) {
        uint32_t start;
        Reservation* r = FindReservation(base, &start);
        if (!r) return 0xC0000045;  // STATUS_INVALID_PAGE_PROTECTION stands in for not reserved
        uint32_t first = base & ~(kPage - 1);
        uint32_t end = (base + size + kPage - 1) & ~(kPage - 1);
        if (end > start + r->size) return 0xC0000018;  // STATUS_CONFLICTING_ADDRESSES
        Commit(first, end - first);
        for (uint32_t p = first; p < end; p += kPage) r->commit[(p - start) / kPage] = 1;
        base = first;
        size = end - first;
    }
    return 0;
}

uint32_t FreeVirtual(uint32_t& base, uint32_t& size, uint32_t type) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t start;
    Reservation* r = FindReservation(base, &start);
    if (!r) return 0xC000009F;  // STATUS_MEMORY_NOT_ALLOCATED
    if (type & kMemRelease) {
        uint32_t sz = r->size;
        Decommit(start, sz);
        g_reserved.erase(start);
        g_user.Release(start, sz);
        base = start;
        size = sz;
        return 0;
    }
    uint32_t first = base & ~(kPage - 1);
    uint32_t end = size ? (base + size + kPage - 1) & ~(kPage - 1) : start + r->size;
    Decommit(first, end - first);
    for (uint32_t p = first; p < end; p += kPage) r->commit[(p - start) / kPage] = 0;
    base = first;
    size = end - first;
    return 0;
}

bool QueryVirtual(uint32_t addr, RegionInfo& out) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t start;
    Reservation* r = FindReservation(addr, &start);
    std::memset(&out, 0, sizeof(out));
    if (!r) {
        out.base = addr & ~(kPage - 1);
        auto it = g_reserved.upper_bound(addr);
        uint32_t next = it == g_reserved.end() ? kUserHigh : it->first;
        out.size = next > out.base ? next - out.base : kPage;
        out.state = 0x10000;  // MEM_FREE
        out.protect = 1;      // PAGE_NOACCESS
        return addr < kUserHigh;
    }
    uint32_t page = (addr - start) / kPage;
    uint8_t c = r->commit[page];
    uint32_t n = page;
    while (n < r->commit.size() && r->commit[n] == c) n++;
    out.base = start + page * kPage;
    out.alloc_base = start;
    out.alloc_protect = r->protect;
    out.size = (n - page) * kPage;
    out.state = c ? kMemCommit : kMemReserve;
    out.protect = c ? r->protect : 0;
    out.type = 0x20000;  // MEM_PRIVATE
    return true;
}

uint32_t AllocContiguous(uint32_t size, uint32_t lowest, uint32_t highest, uint32_t align) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    size = (size + kPage - 1) & ~(kPage - 1);
    if (!size) size = kPage;
    align = std::max<uint32_t>(align, kPage);
    // Titles often pass the retail 64 MB ceiling (0x3FFFFFF / 0x4000000). When the host
    // physical window is larger, treat that as "any physical" so big XACT buffers fit.
    constexpr uint32_t kConsoleRam = 64u << 20;
    if (highest == 0xFFFFFFFFu || highest >= kConsoleRam - 1) highest = kPhysicalSize - 1;
    uint32_t lo = kContiguousBase | (lowest & (kPhysicalSize - 1));
    uint32_t hi = highest >= kPhysicalSize - 1 ? kContiguousBase + kPhysicalSize - 1 : kContiguousBase | highest;
    // highest fit first: low memory stays free for requests limited to it (D3D report pages, first 16 MB)
    uint32_t a = g_contig.Alloc(size, align, lo, hi, true);
    if (!a) {
        // Guest shrink loops can spam hundreds of near-identical failures.
        static uint32_t s_last_logged_size = 0;
        if (size != s_last_logged_size) {
            s_last_logged_size = size;
            LOGE("memory: contiguous allocation of %X bytes failed (%X..%X align %X), %llu KB in use", size, lowest,
                 highest, align, (unsigned long long)(g_contig.Used() >> 10));
        }
        return 0;
    }
    Commit(a, size);
    std::memset(g_base + a, 0, size);
    return a;
}

void FreeContiguous(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t size;
    if (g_contig.Free(va, &size)) Decommit(va, size);
}

uint32_t AllocSystem(uint32_t size, uint32_t align) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    size = (size + 15) & ~15u;
    if (!size) size = 16;
    uint32_t a = g_system.Alloc(size, std::max<uint32_t>(align, 16), kSystemBase, kSystemBase + kSystemSize - 1, false);
    if (!a) return 0;
    Commit(a, size);
    std::memset(g_base + a, 0, size);
    return a;
}

void FreeSystem(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_system.Free(va);
}

uint32_t AllocStack(uint32_t size) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    size = (size + 0xFFFF) & ~0xFFFFu;
    // one uncommitted guard page below the stack
    uint32_t a = g_stacks.Alloc(size + 0x10000, 0x10000, kStackBase, kStackBase + kStackSize - 1, false);
    if (!a) return 0;
    Commit(a + 0x10000, size);
    g_stack_tops[a + 0x10000 + size] = a;
    return a + 0x10000 + size;
}

void FreeStack(uint32_t top) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    auto it = g_stack_tops.find(top);
    if (it == g_stack_tops.end()) return;
    uint32_t size;
    if (g_stacks.Free(it->second, &size)) Decommit(it->second, size);
    g_stack_tops.erase(it);
}

uint32_t AllocationSize(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (uint32_t s = g_contig.SizeOf(va)) return s;
    if (uint32_t s = g_system.SizeOf(va)) return s;
    uint32_t start;
    if (Reservation* r = FindReservation(va, &start)) return r->size - (va - start);
    return 0;
}

uint32_t PhysicalFromVirtual(uint32_t va) {
    if (InPhysical(va)) return va & (kPhysicalSize - 1);
    return va;
}

uint32_t VirtualFromPhysical(uint32_t pa) {
    if (pa < kPhysicalSize) return kContiguousBase | pa;
    return pa;
}

Stats Query() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Stats s{};
    s.total_pages = kPhysicalSize / kPage;
    uint64_t vc = 0;
    for (auto& [a, r] : g_reserved)
        for (uint8_t c : r.commit) vc += c;
    s.virtual_committed = uint32_t(vc);
    s.contiguous_used = uint32_t(g_contig.Used() / kPage);
    s.system_used = uint32_t(g_system.Used() / kPage);
    uint64_t used = vc + s.contiguous_used + s.system_used;
    s.available_pages = used >= s.total_pages ? 0 : uint32_t(s.total_pages - used);
    return s;
}

// M2 memory savestate ---------------------------------------------------------------------------------------------

namespace {

constexpr uint32_t kMemoryStateFormat = 1;
constexpr size_t kCommitBytes = 0x100000;  // one byte per 4 KB page of the 4 GB address space
constexpr uint32_t kMaxReservations = 65536;
constexpr uint32_t kMaxRangeEntries = 1u << 20;

using RangeMap = std::map<uint32_t, uint32_t>;

struct ParsedMemory {
    const uint8_t* physical = nullptr;
    const uint8_t* pages = nullptr;
    std::vector<uint8_t> committed;
    std::map<uint32_t, Reservation> reserved;
    RangeMap user_free, user_used, contig_free, contig_used, system_free, system_used, stacks_free, stacks_used;
    std::map<uint32_t, uint32_t> stack_tops;
    bool ranges_ready = false;
    uint32_t kernel_data_next = 0;
};

bool Fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

bool ValidateRangeMap(const RangeMap& m, uint32_t lo, uint32_t hi, const char* name, std::string* error) {
    uint64_t prev_end = 0;
    bool first = true;
    for (auto& [start, size] : m) {
        if (!size) return Fail(error, std::string("memory: zero-sized range entry in ") + name);
        if (start < lo || uint64_t(start) + size > hi)
            return Fail(error, std::string("memory: range entry outside allocator bounds in ") + name);
        if (!first && start < prev_end) return Fail(error, std::string("memory: overlapping range entries in ") + name);
        prev_end = uint64_t(start) + size;
        first = false;
    }
    return true;
}

bool ValidateAllocator(const RangeMap& free_map, const RangeMap& used_map, uint32_t lo, uint32_t hi, const char* name,
                       std::string* error) {
    if (!ValidateRangeMap(free_map, lo, hi, name, error)) return false;
    if (!ValidateRangeMap(used_map, lo, hi, name, error)) return false;
    // free and used must not overlap
    auto f = free_map.begin(), u = used_map.begin();
    while (f != free_map.end() && u != used_map.end()) {
        uint64_t fs = f->first, fe = fs + f->second, us = u->first, ue = us + u->second;
        if (fs < ue && us < fe) return Fail(error, std::string("memory: free/used overlap in ") + name);
        if (fe <= us)
            ++f;
        else
            ++u;
    }
    return true;
}

bool ParseMemory(SnapshotReader& r, ParsedMemory& out, std::string* error) {
    try {
        uint32_t format = r.U32();
        if (format != kMemoryStateFormat) return Fail(error, "memory: unsupported state format");
        uint32_t physical_size = r.U32();
        if (physical_size != kPhysicalSize) return Fail(error, "memory: physical size mismatch");
        out.physical = r.Bytes(kPhysicalSize);
        const uint8_t* committed = r.Bytes(kCommitBytes);
        out.committed.assign(committed, committed + kCommitBytes);
        for (size_t p = 0; p < kCommitBytes; p++) {
            uint8_t c = out.committed[p];
            if (c > 1) return Fail(error, "memory: commit bitmap has a non-boolean byte");
            if (c && InPhysical(uint32_t(p) << 12)) return Fail(error, "memory: physical page marked committed in bitmap");
        }
        uint32_t reserved_count = r.U32();
        if (reserved_count > kMaxReservations) return Fail(error, "memory: reservation count exceeds limit");
        uint64_t prev_end = 0;
        bool first = true;
        for (uint32_t i = 0; i < reserved_count; i++) {
            uint32_t base = r.U32(), size = r.U32(), protect = r.U32();
            if (!size || (base & (kPage - 1)) || (size & (kPage - 1)))
                return Fail(error, "memory: reservation is not page aligned");
            if (base < kUserLow || uint64_t(base) + size > kUserHigh)
                return Fail(error, "memory: reservation outside user address space");
            if (!first && base < prev_end) return Fail(error, "memory: overlapping reservations");
            prev_end = uint64_t(base) + size;
            first = false;
            Reservation res;
            res.size = size;
            res.protect = protect;
            size_t pages = size / kPage;
            const uint8_t* bits = r.Bytes(pages);
            res.commit.assign(bits, bits + pages);
            for (size_t k = 0; k < pages; k++) {
                if (res.commit[k] > 1) return Fail(error, "memory: reservation commit bitmap is not boolean");
                if (out.committed[(base >> 12) + k] != res.commit[k])
                    return Fail(error, "memory: reservation commit bitmap disagrees with global commit map");
            }
            out.reserved.emplace(base, std::move(res));
        }
        auto read_map = [&](RangeMap& m, const char* name) -> bool {
            uint32_t count = r.U32();
            if (count > kMaxRangeEntries) return Fail(error, std::string("memory: range count exceeds limit in ") + name);
            for (uint32_t i = 0; i < count; i++) {
                uint32_t start = r.U32(), size = r.U32();
                if (!m.emplace(start, size).second) return Fail(error, std::string("memory: duplicate range entry in ") + name);
            }
            return true;
        };
        if (!read_map(out.user_free, "user free") || !read_map(out.user_used, "user used") ||
            !read_map(out.contig_free, "contig free") || !read_map(out.contig_used, "contig used") ||
            !read_map(out.system_free, "system free") || !read_map(out.system_used, "system used") ||
            !read_map(out.stacks_free, "stacks free") || !read_map(out.stacks_used, "stacks used"))
            return false;
        if (!ValidateAllocator(out.user_free, out.user_used, kUserLow, kUserHigh, "user", error) ||
            !ValidateAllocator(out.contig_free, out.contig_used, kContiguousBase + kKernelDataSize,
                               kContiguousBase + kPhysicalSize, "contiguous", error) ||
            !ValidateAllocator(out.system_free, out.system_used, kSystemBase, kSystemBase + kSystemSize, "system", error) ||
            !ValidateAllocator(out.stacks_free, out.stacks_used, kStackBase, kStackBase + kStackSize, "stacks", error))
            return false;
        // Reservations are carved out of the user allocator: they must not overlap user free/used ranges (otherwise
        // AllocateVirtual could reserve the same address twice after restore).
        auto overlaps_reserved = [&](uint32_t start, uint32_t size) {
            uint64_t end = uint64_t(start) + size;
            auto it = out.reserved.upper_bound(start);
            if (it != out.reserved.begin()) {
                auto prev = std::prev(it);
                if (uint64_t(prev->first) + prev->second.size > start) return true;
            }
            if (it != out.reserved.end() && it->first < end) return true;
            return false;
        };
        for (auto& [start, size] : out.user_free)
            if (overlaps_reserved(start, size))
                return Fail(error, "memory: user free range overlaps a reservation");
        for (auto& [start, size] : out.user_used)
            if (overlaps_reserved(start, size))
                return Fail(error, "memory: user used range overlaps a reservation");
        uint32_t stack_count = r.U32();
        if (stack_count > kMaxRangeEntries) return Fail(error, "memory: stack top count exceeds limit");
        for (uint32_t i = 0; i < stack_count; i++) {
            uint32_t top = r.U32(), base = r.U32();
            if (!out.stack_tops.emplace(top, base).second) return Fail(error, "memory: duplicate stack top");
            auto it = out.stacks_used.find(base);
            if (it == out.stacks_used.end() || uint64_t(base) + it->second != top || it->second < 0x10000)
                return Fail(error, "memory: stack top does not match stack allocation");
        }
        uint8_t ready = r.U8();
        if (ready > 1) return Fail(error, "memory: invalid ranges_ready flag");
        out.ranges_ready = ready != 0;
        if (!out.ranges_ready) {
            if (!out.reserved.empty() || !out.user_free.empty() || !out.user_used.empty() || !out.contig_free.empty() ||
                !out.contig_used.empty() || !out.system_free.empty() || !out.system_used.empty() ||
                !out.stacks_free.empty() || !out.stacks_used.empty() || !out.stack_tops.empty())
                return Fail(error, "memory: ranges_ready is false but allocator maps/reservations are non-empty");
        }
        out.kernel_data_next = r.U32();
        if (out.kernel_data_next < kKernelDataBase || out.kernel_data_next > kKernelDataBase + kKernelDataSize)
            return Fail(error, "memory: kernel data cursor out of range");
        if (out.kernel_data_next & 15) return Fail(error, "memory: kernel data cursor is not 16-byte aligned");
        uint64_t page_count = 0;
        for (size_t p = 0; p < kCommitBytes; p++)
            if (out.committed[p] && !InPhysical(uint32_t(p) << 12)) page_count++;
        uint64_t expected = page_count * kPage;
        if (r.Remaining() != expected) return Fail(error, "memory: committed page bytes length mismatch");
        out.pages = r.Bytes(size_t(expected));
        if (!r.AtEnd()) return Fail(error, "memory: trailing bytes");
        return true;
    } catch (const state::SnapshotError& e) {
        return Fail(error, std::string("memory: ") + e.what());
    }
}

void WriteRangeMap(state::SnapshotWriter& w, const RangeMap& m) {
    w.U32(uint32_t(m.size()));
    for (auto& [start, size] : m) {
        w.U32(start);
        w.U32(size);
    }
}

}  // namespace

class RestorePlan {
public:
    ParsedMemory parsed;
    std::vector<uint32_t> newly_committed;
};

bool ParseState(state::SnapshotReader& r, GuestMemoryMap* map, std::string* error) {
    ParsedMemory parsed;
    if (!ParseMemory(r, parsed, error)) return false;
    if (map) {
        map->committed = parsed.committed;
        map->page_offsets.assign(kCommitBytes, UINT32_MAX);
        uint32_t offset = 0;
        for (size_t p = 0; p < kCommitBytes; p++) {
            uint32_t va = uint32_t(p) << 12;
            if (parsed.committed[p] && !InPhysical(va)) {
                map->page_offsets[p] = offset;
                offset += kPage;
            }
        }
        map->physical = parsed.physical;
        map->pages = parsed.pages;
        map->contig_used = parsed.contig_used;
        map->system_used = parsed.system_used;
        map->stacks_used = parsed.stacks_used;
    }
    return true;
}

bool ReadBytes(const GuestMemoryMap& map, uint32_t va, void* out, uint32_t size) {
    if (!size) return true;
    if (!out || !map.physical || !map.pages) return false;
    if (!IsRangeCommitted(map, va, size)) return false;
    uint8_t* dst = static_cast<uint8_t*>(out);
    uint32_t cur = va;
    uint32_t left = size;
    while (left) {
        if (InPhysical(cur)) {
            uint32_t pa = cur & (kPhysicalSize - 1);
            uint32_t chunk = std::min<uint32_t>(left, kPhysicalSize - pa);
            std::memcpy(dst, map.physical + pa, chunk);
            dst += chunk;
            cur += chunk;
            left -= chunk;
        } else {
            uint32_t page = cur >> 12;
            if (page >= map.page_offsets.size() || map.page_offsets[page] == UINT32_MAX) return false;
            uint32_t in_page = cur & (kPage - 1);
            uint32_t chunk = std::min<uint32_t>(left, kPage - in_page);
            std::memcpy(dst, map.pages + map.page_offsets[page] + in_page, chunk);
            dst += chunk;
            cur += chunk;
            left -= chunk;
        }
    }
    return true;
}

bool ReadU32(const GuestMemoryMap& map, uint32_t va, uint32_t& out) {
    return ReadBytes(map, va, &out, 4);
}

bool IsRangeCommitted(const GuestMemoryMap& map, uint32_t va, uint32_t size) {
    if (!size) return true;
    uint64_t end = uint64_t(va) + size;
    if (end > (1ull << 32)) return false;
    if (map.committed.size() != kCommitBytes) return false;
    for (uint64_t p = va >> 12; p <= (end - 1) >> 12; p++) {
        uint32_t page_va = uint32_t(p << 12);
        if (InPhysical(page_va)) continue;
        if (!map.committed[size_t(p)]) return false;
    }
    return true;
}

bool WriteState(state::SnapshotWriter& w, std::string* error) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!g_base) return Fail(error, "memory: guest memory is not initialized");
    if (g_committed.size() != kCommitBytes) return Fail(error, "memory: commit map is not initialized");
    w.U32(kMemoryStateFormat);
    w.U32(kPhysicalSize);
    w.Raw(g_base + kContiguousBase, kPhysicalSize);
    w.Raw(g_committed.data(), kCommitBytes);
    w.U32(uint32_t(g_reserved.size()));
    for (auto& [base, res] : g_reserved) {
        w.U32(base);
        w.U32(res.size);
        w.U32(res.protect);
        w.Raw(res.commit.data(), res.commit.size());
    }
    WriteRangeMap(w, g_user.FreeMap());
    WriteRangeMap(w, g_user.UsedMap());
    WriteRangeMap(w, g_contig.FreeMap());
    WriteRangeMap(w, g_contig.UsedMap());
    WriteRangeMap(w, g_system.FreeMap());
    WriteRangeMap(w, g_system.UsedMap());
    WriteRangeMap(w, g_stacks.FreeMap());
    WriteRangeMap(w, g_stacks.UsedMap());
    w.U32(uint32_t(g_stack_tops.size()));
    for (auto& [top, base] : g_stack_tops) {
        w.U32(top);
        w.U32(base);
    }
    w.U8(g_ranges_ready ? 1 : 0);
    w.U32(kernel::KernelDataNext());
    for (size_t p = 0; p < kCommitBytes; p++) {
        uint32_t va = uint32_t(p) << 12;
        if (g_committed[p] && !InPhysical(va)) w.Raw(g_base + va, kPage);
    }
    return true;
}

bool ValidateState(state::SnapshotReader& r, std::string* error) {
    ParsedMemory parsed;
    return ParseMemory(r, parsed, error);
}

bool PrepareRestore(state::SnapshotReader& r, std::shared_ptr<RestorePlan>& plan, std::string* error) {
    auto p = std::make_shared<RestorePlan>();
    if (!ParseMemory(r, p->parsed, error)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!g_base) return Fail(error, "memory: guest memory is not initialized");
    if (g_committed.size() != kCommitBytes) return Fail(error, "memory: commit map is not initialized");
    // Pre-commit every page the snapshot needs. This is the only fallible step; on failure decommit the pages
    // committed here so live memory stays exactly as it was before the restore attempt.
    for (size_t i = 0; i < kCommitBytes; i++) {
        uint32_t va = uint32_t(i) << 12;
        if (InPhysical(va)) continue;
        if (p->parsed.committed[i] && !g_committed[i]) {
            if (!Commit(va, kPage)) {
                for (uint32_t added : p->newly_committed) Decommit(added, kPage);
                p->newly_committed.clear();
                return Fail(error, "memory: failed to commit a snapshot page");
            }
            p->newly_committed.push_back(va);
        }
    }
    plan = std::move(p);
    return true;
}

void RollbackRestore(std::shared_ptr<RestorePlan> plan) {
    if (!plan) return;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (uint32_t va : plan->newly_committed) Decommit(va, kPage);
    plan->newly_committed.clear();
}

void CommitRestore(std::shared_ptr<RestorePlan> plan) {
    if (!plan) return;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    ParsedMemory& parsed = plan->parsed;
    // Decommit pages that were uncommitted at snapshot time. Newly committed pages are committed in the snapshot,
    // so they are never in this set. Physical alias windows are skipped (always mapped, restored by copying).
    for (size_t i = 0; i < kCommitBytes; i++) {
        uint32_t va = uint32_t(i) << 12;
        if (InPhysical(va)) continue;
        if (g_committed[i] && !parsed.committed[i]) Decommit(va, kPage);
    }
    std::memcpy(g_base + kContiguousBase, parsed.physical, kPhysicalSize);
    size_t page_index = 0;
    for (size_t i = 0; i < kCommitBytes; i++) {
        uint32_t va = uint32_t(i) << 12;
        if (parsed.committed[i] && !InPhysical(va)) {
            std::memcpy(g_base + va, parsed.pages + page_index * kPage, kPage);
            page_index++;
        }
    }
    g_committed.swap(parsed.committed);
    g_reserved.swap(parsed.reserved);
    g_user.Restore(std::move(parsed.user_free), std::move(parsed.user_used));
    g_contig.Restore(std::move(parsed.contig_free), std::move(parsed.contig_used));
    g_system.Restore(std::move(parsed.system_free), std::move(parsed.system_used));
    g_stacks.Restore(std::move(parsed.stacks_free), std::move(parsed.stacks_used));
    g_stack_tops.swap(parsed.stack_tops);
    g_ranges_ready = parsed.ranges_ready;
    kernel::SetKernelDataNext(parsed.kernel_data_next);
    plan->newly_committed.clear();
}

bool RestoreState(state::SnapshotReader& r, std::string* error) {
    std::shared_ptr<RestorePlan> plan;
    if (!PrepareRestore(r, plan, error)) return false;
    CommitRestore(std::move(plan));
    return true;
}

}  // namespace mem
