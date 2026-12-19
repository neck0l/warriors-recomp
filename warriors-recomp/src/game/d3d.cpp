#include <cstdint>
#include <cstring>
#include <mutex>

#include "kernel/memory.h"
#include "state/exec.h"
#include "state/gamestate.h"
#include "xdk/hle.h"

using namespace kernel;

// D3DDevice_DrawIndexedVerticesUP — host device has no lazy VS state at +0x794; expand indices and draw via
// DrawVerticesUP so light/particle style indexed UP batches do not skip or corrupt.
namespace {

std::mutex g_up_lock;
uint32_t g_up_scratch = 0, g_up_size = 0;

}  // namespace

X86_EXTERN_FUNC(sub_0035EFE0);
X86_FUNC(sub_0035F150) {
    state::HostOverrideScope host_override(ctx);
    uint32_t ret = R32(ctx.esp), prim = R32(ctx.esp + 4), count = R32(ctx.esp + 8), indices = R32(ctx.esp + 12),
             vertices = R32(ctx.esp + 16), stride = R32(ctx.esp + 20);
    std::lock_guard<std::mutex> lock(g_up_lock);
    uint32_t bytes = count * stride;
    if (!g_up_scratch || bytes > g_up_size) {
        if (g_up_scratch) mem::FreeContiguous(g_up_scratch);
        uint32_t want = (bytes + 0xFFFF) & ~0xFFFFu;
        uint32_t got = mem::AllocContiguous(want, 0, 0xFFFFFFFF, 0x1000);
        g_up_scratch = got;
        g_up_size = got ? want : 0;
    }
    if (!g_up_scratch || !count || !stride || !indices || !vertices) {
        Return(ctx, 0, 5);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint16_t index;
        std::memcpy(&index, base + indices + i * 2, 2);
        std::memcpy(base + g_up_scratch + i * stride, base + vertices + uint32_t(index) * stride, stride);
    }
    ctx.last_ret = ret;
    ctx.esp += 24;
    X86_PUSH32(stride);
    X86_PUSH32(g_up_scratch);
    X86_PUSH32(count);
    X86_PUSH32(prim);
    X86_PUSH32(ret);
    sub_0035EFE0(ctx, base);
}

// M2 host state: the contiguous scratch allocation used by the indexed-UP expansion lives in guest memory (restored
// by the MEM chunk); only its base/size statics need saving so the next call reuses the restored allocation.
namespace {
constexpr uint32_t kD3dScratchModule = state::SnapshotChunkId('D', '3', 'D', 'S');
bool SaveD3dScratch(std::vector<uint8_t>& out, std::string* error) {
    std::lock_guard<std::mutex> lock(g_up_lock);
    return state::SaveHostModulePayload(kD3dScratchModule, [&](state::SnapshotWriter& w) {
        w.U32(g_up_scratch);
        w.U32(g_up_size);
    }, out, error);
}
bool ValidateD3dScratch(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        state::SnapshotReader r(data, size);
        uint32_t scratch = r.U32(), sz = r.U32();
        if (!r.AtEnd()) {
            if (error) *error = "D3D scratch module has trailing bytes";
            return false;
        }
        if (!scratch) {
            if (sz != 0) {
                if (error) *error = "D3D scratch size is non-zero with a null base";
                return false;
            }
        } else {
            if (!sz || (scratch & 0xFFF)) {
                if (error) *error = "D3D scratch base/size is invalid";
                return false;
            }
            if (map) {
                auto it = map->contig_used.find(scratch);
                if (it == map->contig_used.end() || it->second != sz) {
                    if (error) *error = "D3D scratch does not match a restored contiguous allocation";
                    return false;
                }
            } else if (mem::AllocationSize(scratch) != sz) {
                if (error) *error = "D3D scratch does not match a live contiguous allocation";
                return false;
            }
        }
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = e.what();
        return false;
    }
}
bool PrepareD3dScratch(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) {
    return ValidateD3dScratch(data, size, map, error);
}
bool RestoreD3dScratch(const uint8_t* data, size_t size, std::string* error) {
    try {
        state::SnapshotReader r(data, size);
        uint32_t scratch = r.U32(), sz = r.U32();
        if (!r.AtEnd()) {
            if (error) *error = "D3D scratch module has trailing bytes";
            return false;
        }
        std::lock_guard<std::mutex> lock(g_up_lock);
        g_up_scratch = scratch;
        g_up_size = sz;
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = e.what();
        return false;
    }
}
const state::HostStateModule kD3dScratchState = {kD3dScratchModule, "d3d-up-scratch", SaveD3dScratch, ValidateD3dScratch,
                                                  RestoreD3dScratch, nullptr, PrepareD3dScratch, RestoreD3dScratch};
const bool kD3dScratchRegistered = state::RegisterHostStateModule(&kD3dScratchState);
}  // namespace
