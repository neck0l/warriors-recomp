#include "common/pc_context.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>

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

}  // namespace pcx
