// MCPX APU global sample counter (NV_PAPU_XGSCNT @ 0xFE80200C).
// XACT reads this MMIO directly for timing; the stock host does not map FE80xxxx,
// so we commit that page and keep a 48 kHz counter ticking on a pause-aware host worker.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "core/log.h"
#include "kernel/memory.h"
#include "state/exec.h"
#include "state/gamestate.h"

namespace warriors {

namespace {

constexpr uint32_t kSampleCounter = 0xFE80200C;
constexpr uint64_t kSampleRate = 48000;
constexpr uint32_t kPage = kSampleCounter & ~(mem::kPage - 1);

std::mutex g_apu_mu;
bool g_apu_started = false;
std::atomic<bool> g_apu_worker_running{false};

void RunApuClock(X86Context& ctx) {
    struct ClearOnExit {
        ~ClearOnExit() { g_apu_worker_running.store(false, std::memory_order_release); }
    } clear;
    auto* counter = reinterpret_cast<std::atomic<uint32_t>*>(mem::Base() + kSampleCounter);
    uint32_t base = counter->load(std::memory_order_relaxed);
    auto start = std::chrono::steady_clock::now();
    for (;;) {
        auto before = std::chrono::steady_clock::now();
        state::HostPausePoint(ctx);
        auto after = std::chrono::steady_clock::now();
        // Freeze the counter while the pause barrier holds the worker parked.
        start += after - before;
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
        counter->store(base + static_cast<uint32_t>(static_cast<uint64_t>(us.count()) * kSampleRate / 1000000ull),
                       std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

bool StartWorkerLocked() {
    if (g_apu_worker_running.load(std::memory_order_acquire)) return true;
    g_apu_worker_running.store(true, std::memory_order_release);
    if (!state::StartHostWorkerThread("apu clock", RunApuClock)) {
        g_apu_worker_running.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

}  // namespace

void StartApuClock() {
    std::lock_guard<std::mutex> lock(g_apu_mu);
    if (g_apu_started) return;
    if (!mem::Commit(kPage, mem::kPage)) return;
    auto* counter = reinterpret_cast<std::atomic<uint32_t>*>(mem::Base() + kSampleCounter);
    counter->store(0, std::memory_order_relaxed);
    g_apu_started = true;
    if (!StartWorkerLocked()) LOGE("apu clock: host worker could not be spawned");
}

// After a load abort the old worker has unwound (WaitUnwound). The restored guest page already holds the snapshot
// counter value, so restart from that value without zeroing it.
void RestartApuClockWorker() {
    std::lock_guard<std::mutex> lock(g_apu_mu);
    if (!g_apu_started) return;
    if (!mem::IsCommitted(kPage)) {
        if (!mem::Commit(kPage, mem::kPage)) return;
    }
    g_apu_worker_running.store(false, std::memory_order_release);
    if (!StartWorkerLocked()) LOGE("apu clock: host worker could not be restarted");
}

namespace {
constexpr uint32_t kApuModule = state::SnapshotChunkId('A', 'P', 'U', 'C');
std::shared_ptr<state::HostWorkerStart> g_apu_prepared;

bool ParseApuStarted(const uint8_t* data, size_t size, uint8_t& started, std::string* error) {
    try {
        state::SnapshotReader r(data, size);
        started = r.U8();
        if (started > 1 || !r.AtEnd()) {
            if (error) *error = "apu clock module payload is invalid";
            return false;
        }
        return true;
    } catch (const state::SnapshotError& e) {
        if (error) *error = e.what();
        return false;
    }
}
bool SaveApu(std::vector<uint8_t>& out, std::string* error) {
    std::lock_guard<std::mutex> lock(g_apu_mu);
    return state::SaveHostModulePayload(kApuModule, [&](state::SnapshotWriter& w) { w.U8(g_apu_started ? 1 : 0); }, out,
                                        error);
}
bool ValidateApu(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    uint8_t started = 0;
    return ParseApuStarted(data, size, started, error);
}
bool PrepareApu(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    uint8_t started = 0;
    return ParseApuStarted(data, size, started, error);
}
bool CommitApu(const uint8_t* data, size_t size, std::string* error) {
    uint8_t started = 0;
    if (!ParseApuStarted(data, size, started, error)) return false;
    std::lock_guard<std::mutex> lock(g_apu_mu);
    g_apu_started = started != 0;
    g_apu_worker_running.store(false, std::memory_order_release);
    return true;
}
bool PrepareApuStart(const uint8_t* data, size_t size, std::string* error) {
    uint8_t started = 0;
    if (!ParseApuStarted(data, size, started, error)) return false;
    std::lock_guard<std::mutex> lock(g_apu_mu);
    if (g_apu_prepared) state::CancelHostWorkerThread(g_apu_prepared);
    g_apu_prepared.reset();
    if (!started) return true;
    if (!state::PrepareHostWorkerThread("apu clock", RunApuClock, g_apu_prepared)) {
        if (error) *error = "apu clock worker could not be prepared";
        return false;
    }
    return true;
}
bool StartApuAfterRestore(std::string* error) {
    std::shared_ptr<state::HostWorkerStart> start;
    {
        std::lock_guard<std::mutex> lock(g_apu_mu);
        start = std::move(g_apu_prepared);
    }
    if (start) {
        state::CommitHostWorkerThread(std::move(start));
        return true;
    }
    (void)error;
    return true;
}
void CancelApuStart(std::string*) {
    std::shared_ptr<state::HostWorkerStart> start;
    {
        std::lock_guard<std::mutex> lock(g_apu_mu);
        start = std::move(g_apu_prepared);
    }
    if (start) state::CancelHostWorkerThread(std::move(start));
}
void StopApu(std::string*) {
    CancelApuStart(nullptr);
    std::lock_guard<std::mutex> lock(g_apu_mu);
    g_apu_started = false;
    g_apu_worker_running.store(false, std::memory_order_release);
}
const state::HostStateModule kApuState = {kApuModule, "apu-clock", SaveApu, ValidateApu, CommitApu, StartApuAfterRestore,
                                          PrepareApu, CommitApu, PrepareApuStart, CancelApuStart, StopApu};
const bool kApuRegistered = state::RegisterHostStateModule(&kApuState);
}  // namespace

}  // namespace warriors
