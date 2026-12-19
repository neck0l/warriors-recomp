#include "common/pc_context.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>

#include "state/gamestate.h"

namespace pcx {
namespace {

std::atomic<uint64_t> g_action_until{0};
std::atomic<uint64_t> g_world_ms{0};
std::atomic<uint64_t> g_camera_ms{0};

uint64_t Now() { return uint64_t(GetTickCount64()); }

bool Recent(uint64_t t, uint64_t window, uint64_t now) { return t != 0 && now >= t && now - t <= window; }

}  // namespace

void NoteActionPrompt() { g_action_until.store(Now() + 350, std::memory_order_relaxed); }

bool EActionContextActive() {
    const uint64_t until = g_action_until.load(std::memory_order_relaxed);
    return until != 0 && Now() <= until;
}

void NoteWorldUpdate() { g_world_ms.store(Now(), std::memory_order_relaxed); }

void NotePlayCamera() { g_camera_ms.store(Now(), std::memory_order_relaxed); }

bool In3DGameplay() {
    const uint64_t now = Now();
    return Recent(g_world_ms.load(std::memory_order_relaxed), 300, now) &&
           Recent(g_camera_ms.load(std::memory_order_relaxed), 300, now);
}

void ResetTransient() {
    g_action_until.store(0, std::memory_order_relaxed);
    g_world_ms.store(0, std::memory_order_relaxed);
    g_camera_ms.store(0, std::memory_order_relaxed);
}

namespace {
constexpr uint32_t kPcContextModule = state::SnapshotChunkId('P', 'C', 'X', 'T');
bool SavePcContext(std::vector<uint8_t>& out, std::string* error) {
    return state::SaveHostModulePayload(kPcContextModule, [](state::SnapshotWriter&) {}, out, error);
}
bool ValidatePcContext(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    if (size != 0) {
        if (error) *error = "pc_context module must be empty";
        return false;
    }
    (void)data;
    return true;
}
bool PreparePcContext(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    return ValidatePcContext(data, size, nullptr, error);
}
bool RestorePcContext(const uint8_t* data, size_t size, std::string* error) {
    if (!ValidatePcContext(data, size, nullptr, error)) return false;
    ResetTransient();
    return true;
}
const state::HostStateModule kPcContextState = {kPcContextModule, "pc-context", SavePcContext, ValidatePcContext,
                                                RestorePcContext, nullptr, PreparePcContext, RestorePcContext};
const bool kPcContextRegistered = state::RegisterHostStateModule(&kPcContextState);
}  // namespace

}  // namespace pcx
