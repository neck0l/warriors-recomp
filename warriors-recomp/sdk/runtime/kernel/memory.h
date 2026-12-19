#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "state/snapshot.h"

namespace mem {

constexpr uint32_t kPage = 0x1000;
constexpr uint32_t kUserLow = 0x00010000;
constexpr uint32_t kUserHigh = 0x7FFE0000;
constexpr uint32_t kContiguousBase = 0x80000000;  // guest VA = kContiguousBase | physical
// 128 MB host physical window (console is 64 MB). The Warriors EUR asks for a
// ~45 MB contiguous block while ~18 MB is already held; on 64 MB the guest's
// shrink loop never fits and burns ~25s logging failures before D3D init.
constexpr uint32_t kPhysicalSize = 128u << 20;
constexpr uint32_t kWriteCombineBase = 0xF0000000;
constexpr uint32_t kKernelDataBase = 0x80000000;   // first physical megabyte holds kernel variables
constexpr uint32_t kKernelDataSize = 0x00100000;
constexpr uint32_t kSystemBase = 0xB0000000;       // pool, system memory, thread blocks
constexpr uint32_t kSystemSize = 0x10000000;
constexpr uint32_t kStackBase = 0xD0000000;
constexpr uint32_t kStackSize = 0x10000000;

// NT allocation flags
constexpr uint32_t kMemCommit = 0x1000, kMemReserve = 0x2000, kMemDecommit = 0x4000, kMemRelease = 0x8000,
                   kMemTopDown = 0x100000, kMemNoZero = 0x800000;

bool Init();
uint8_t* Base();
bool Commit(uint32_t va, uint32_t size);
void Decommit(uint32_t va, uint32_t size);
bool IsCommitted(uint32_t va);

// user virtual space, NTSTATUS results
uint32_t AllocateVirtual(uint32_t& base, uint32_t& size, uint32_t type, uint32_t protect);
uint32_t FreeVirtual(uint32_t& base, uint32_t& size, uint32_t type);
struct RegionInfo {
    uint32_t base, alloc_base, alloc_protect, size, state, protect, type;
};
bool QueryVirtual(uint32_t addr, RegionInfo& out);
void ReserveImage(uint32_t base, uint32_t size);

uint32_t AllocContiguous(uint32_t size, uint32_t lowest, uint32_t highest, uint32_t align);
void FreeContiguous(uint32_t va);
uint32_t AllocationSize(uint32_t va);  // any allocator, 0 if unknown

uint32_t AllocSystem(uint32_t size, uint32_t align = 16);
void FreeSystem(uint32_t va);

uint32_t AllocStack(uint32_t size);  // returns the top, guard below the bottom
void FreeStack(uint32_t top);

uint32_t PhysicalFromVirtual(uint32_t va);
uint32_t VirtualFromPhysical(uint32_t pa);

struct Stats {
    uint32_t total_pages, available_pages, virtual_committed, contiguous_used, system_used;
};
Stats Query();

// M2 savestate: full guest memory image (physical RAM once, commit bitmap, reservations, allocator maps, stack tops,
// committed non-physical page bytes including stale committed pages after FreeSystem, and the kernel-data cursor).
bool WriteState(state::SnapshotWriter& w, std::string* error = nullptr);
bool ValidateState(state::SnapshotReader& r, std::string* error = nullptr);
bool RestoreState(state::SnapshotReader& r, std::string* error = nullptr);

// Address map extracted from a MEM chunk without mutating live memory; used to validate guest pointers/thread/context
// fields against the snapshot's commit map before destructive restore.
struct GuestMemoryMap {
    std::vector<uint8_t> committed;  // one byte per 4 KB page of the 4 GB address space
    std::vector<uint32_t> page_offsets;  // per page: byte offset into pages, UINT32_MAX when absent
    const uint8_t* physical = nullptr;   // snapshot physical RAM image (kPhysicalSize bytes)
    const uint8_t* pages = nullptr;      // snapshot committed non-physical page bytes
    std::map<uint32_t, uint32_t> contig_used, system_used, stacks_used;
};
bool ParseState(state::SnapshotReader& r, GuestMemoryMap* map, std::string* error = nullptr);
bool IsRangeCommitted(uint32_t va, uint32_t size);  // live commit map
bool IsRangeCommitted(const GuestMemoryMap& map, uint32_t va, uint32_t size);
// Read snapshot memory without touching live memory. Returns false when the range is not committed in the snapshot.
bool ReadBytes(const GuestMemoryMap& map, uint32_t va, void* out, uint32_t size);
bool ReadU32(const GuestMemoryMap& map, uint32_t va, uint32_t& out);

// Transactional restore: PrepareRestore parses/validates and pre-commits all needed pages (rolling back on failure,
// live memory unchanged); CommitRestore performs the non-fallible decommit/copy/map swap; RollbackRestore releases
// pages pre-committed by a prepared plan.
class RestorePlan;
bool PrepareRestore(state::SnapshotReader& r, std::shared_ptr<RestorePlan>& plan, std::string* error = nullptr);
void CommitRestore(std::shared_ptr<RestorePlan> plan);
void RollbackRestore(std::shared_ptr<RestorePlan> plan);

}  // namespace mem
