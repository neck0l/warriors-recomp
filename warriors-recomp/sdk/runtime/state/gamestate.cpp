#include "state/gamestate.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "state/exec.h"
#include "xdk/d3d8.h"
#include "xdk/dsound_host.h"

namespace state {

namespace {

struct HostRegistry {
    std::mutex mu;
    std::vector<const HostStateModule*> modules;
};

HostRegistry& HostModules() {
    static HostRegistry r;
    return r;
}

GameStateResult Result(GameStateError code, std::string msg = {}) {
    GameStateResult r;
    r.code = code;
    r.message = std::move(msg);
    return r;
}

constexpr uint32_t kHostChunkFormat = 1;
constexpr uint32_t kClockChunkFormat = 1;
constexpr uint32_t kMaxHostModules = 1024;
constexpr uint32_t kGpuInactiveFormat = 0x47505530u;  // "GPU0": captured with no GPU backend initialized
constexpr uint32_t kGpuInactiveVersion = 1;

GameStateError ValidateGpuChunk(const SnapshotChunk& c, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        SnapshotReader r(c.data);
        uint32_t format = r.U32();
        if (format == kGpuInactiveFormat) {
            uint32_t version = r.U32();
            if (version != kGpuInactiveVersion) {
                if (error) *error = "GPU chunk has an unsupported inactive-state version";
                return GameStateError::ValidationFailed;
            }
            if (!r.AtEnd()) {
                if (error) *error = "GPU chunk has trailing bytes";
                return GameStateError::ValidationFailed;
            }
            if (d3d::GpuBackendAvailable()) {
                if (error) *error = "snapshot has no GPU state but a GPU backend is active";
                return GameStateError::ValidationFailed;
            }
            return GameStateError::Ok;
        }
        if (!d3d::GpuBackendAvailable()) {
            if (error) *error = "snapshot contains GPU state but no GPU backend is initialized";
            return GameStateError::ValidationFailed;
        }
        SnapshotReader full(c.data);
        if (!d3d::ValidateGpuState(full, map, error)) return GameStateError::ValidationFailed;
        if (!full.AtEnd()) {
            if (error) *error = "GPU chunk has trailing bytes";
            return GameStateError::ValidationFailed;
        }
        return GameStateError::Ok;
    } catch (const SnapshotError& e) {
        if (error) *error = std::string("GPU chunk: ") + e.what();
        return GameStateError::ValidationFailed;
    }
}

GameStateError RestoreGpuChunk(const SnapshotChunk& c, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        SnapshotReader r(c.data);
        uint32_t format = r.U32();
        if (format == kGpuInactiveFormat) {
            uint32_t version = r.U32();
            if (version != kGpuInactiveVersion || !r.AtEnd()) {
                if (error) *error = "GPU chunk is invalid";
                return GameStateError::RestoreFailed;
            }
            if (d3d::GpuBackendAvailable()) {
                if (error) *error = "snapshot has no GPU state but a GPU backend is active";
                return GameStateError::RestoreFailed;
            }
            return GameStateError::Ok;
        }
        if (!d3d::GpuBackendAvailable()) {
            if (error) *error = "snapshot contains GPU state but no GPU backend is initialized";
            return GameStateError::RestoreFailed;
        }
        SnapshotReader full(c.data);
        if (!d3d::RestoreGpuState(full, map, error)) return GameStateError::RestoreFailed;
        if (!full.AtEnd()) {
            if (error) *error = "GPU chunk has trailing bytes";
            return GameStateError::RestoreFailed;
        }
        return GameStateError::Ok;
    } catch (const SnapshotError& e) {
        if (error) *error = std::string("GPU chunk: ") + e.what();
        return GameStateError::RestoreFailed;
    }
}

const HostStateModule* FindHostModule(uint32_t id) {
    auto& reg = HostModules();
    std::lock_guard<std::mutex> lock(reg.mu);
    for (const HostStateModule* m : reg.modules)
        if (m->id == id) return m;
    return nullptr;
}

bool SaveHostChunk(SnapshotWriter& w, std::string* error) {
    std::vector<const HostStateModule*> mods;
    {
        auto& reg = HostModules();
        std::lock_guard<std::mutex> lock(reg.mu);
        mods = reg.modules;
    }
    std::sort(mods.begin(), mods.end(), [](const HostStateModule* a, const HostStateModule* b) { return a->id < b->id; });
    struct Entry {
        uint32_t id;
        std::vector<uint8_t> data;
    };
    std::vector<Entry> entries;
    for (const HostStateModule* m : mods) {
        std::vector<uint8_t> data;
        std::string err;
        if (!m->save(data, &err)) {
            if (error) *error = std::string("host module ") + (m->name ? m->name : "?") + ": " + err;
            return false;
        }
        entries.push_back({m->id, std::move(data)});
    }
    w.U32(kHostChunkFormat);
    w.U32(uint32_t(entries.size()));
    for (auto& e : entries) {
        w.U32(e.id);
        w.U32(uint32_t(e.data.size()));
        if (!e.data.empty()) w.Raw(e.data.data(), e.data.size());
    }
    return true;
}

GameStateError ValidateHostChunk(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) {
    try {
        SnapshotReader r(data, size);
        uint32_t format = r.U32();
        if (format != kHostChunkFormat) {
            if (error) *error = "HOST chunk has an unsupported format";
            return GameStateError::ValidationFailed;
        }
        uint32_t count = r.U32();
        if (count > kMaxHostModules) {
            if (error) *error = "HOST chunk module count exceeds limit";
            return GameStateError::ValidationFailed;
        }
        std::unordered_set<uint32_t> seen;
        std::vector<const HostStateModule*> mods;
        {
            auto& reg = HostModules();
            std::lock_guard<std::mutex> lock(reg.mu);
            mods = reg.modules;
        }
        auto find_local = [&](uint32_t id) -> const HostStateModule* {
            for (const HostStateModule* m : mods)
                if (m->id == id) return m;
            return nullptr;
        };
        std::unordered_set<uint32_t> present;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t id = r.U32();
            uint32_t len = r.U32();
            if (!seen.insert(id).second) {
                if (error) *error = "HOST chunk has a duplicate module id";
                return GameStateError::ValidationFailed;
            }
            if (len > r.Remaining()) {
                if (error) *error = "HOST chunk module payload is truncated";
                return GameStateError::ValidationFailed;
            }
            const uint8_t* payload = r.Bytes(len);
            const HostStateModule* m = find_local(id);
            if (!m) {
                if (error) *error = "no handler registered for host state module";
                return GameStateError::MissingHostHandler;
            }
            std::string err;
            if (!m->validate(payload, len, map, &err)) {
                if (error) *error = std::string("host module ") + (m->name ? m->name : "?") + ": " + err;
                return GameStateError::ValidationFailed;
            }
            present.insert(id);
        }
        if (!r.AtEnd()) {
            if (error) *error = "HOST chunk has trailing bytes";
            return GameStateError::ValidationFailed;
        }
        if (present.size() != mods.size()) {
            if (error) *error = "HOST chunk is missing a registered host state module";
            return GameStateError::ValidationFailed;
        }
        return GameStateError::Ok;
    } catch (const SnapshotError& e) {
        if (error) *error = std::string("HOST chunk: ") + e.what();
        return GameStateError::ValidationFailed;
    }
}

std::vector<const HostStateModule*> SortedHostModules() {
    std::vector<const HostStateModule*> mods;
    {
        auto& reg = HostModules();
        std::lock_guard<std::mutex> lock(reg.mu);
        mods = reg.modules;
    }
    std::sort(mods.begin(), mods.end(), [](const HostStateModule* a, const HostStateModule* b) { return a->id < b->id; });
    return mods;
}

struct HostEntry {
    uint32_t id = 0;
    const HostStateModule* mod = nullptr;
    const uint8_t* data = nullptr;
    uint32_t len = 0;
    bool legacy_restored = false;
    bool legacy_started = false;
    std::vector<uint8_t> saved_payload;
};

struct HostPending {
    bool prepared = false;
    std::vector<HostEntry> entries;
};

HostPending g_host_pending;

void RollbackHostEntries(HostPending& pending) {
    for (auto it = pending.entries.rbegin(); it != pending.entries.rend(); ++it) {
        auto& e = *it;
        if (!e.legacy_restored || !e.mod || !e.mod->restore) continue;
        std::string err;
        if (!e.mod->restore(e.saved_payload.data(), e.saved_payload.size(), &err))
            LOGE("host module %s rollback failed: %s", e.mod->name ? e.mod->name : "?", err.c_str());
    }
}

// Phase 1 host restore: validate/prepare modules without mutating live state. Legacy modules (no prepare callback)
// have their current payload saved and are restored here; rollback restores the saved payloads on any later failure.
GameStateError PrepareHostChunk(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) {
    if (GameStateError ve = ValidateHostChunk(data, size, map, error); ve != GameStateError::Ok) return ve;
    try {
        SnapshotReader r(data, size);
        (void)r.U32();
        uint32_t count = r.U32();
        HostPending pending;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t id = r.U32();
            uint32_t len = r.U32();
            const uint8_t* payload = r.Bytes(len);
            const HostStateModule* m = FindHostModule(id);
            if (!m) {
                if (error) *error = "no handler registered for host state module";
                return GameStateError::MissingHostHandler;
            }
            HostEntry e;
            e.id = id;
            e.mod = m;
            e.data = payload;
            e.len = len;
            pending.entries.push_back(std::move(e));
        }
        if (!r.AtEnd()) {
            if (error) *error = "HOST chunk has trailing bytes";
            return GameStateError::ValidationFailed;
        }
        for (auto& e : pending.entries) {
            if (!e.mod->prepare) continue;
            std::string err;
            if (!e.mod->prepare(e.data, e.len, map, &err)) {
                if (error) *error = std::string("host module ") + (e.mod->name ? e.mod->name : "?") + ": " + err;
                return GameStateError::RestoreFailed;
            }
        }
        for (auto& e : pending.entries) {
            if (e.mod->prepare) continue;
            std::string err;
            if (!e.mod->save(e.saved_payload, &err)) {
                if (error) *error = std::string("host module ") + (e.mod->name ? e.mod->name : "?") + ": " + err;
                RollbackHostEntries(pending);
                return GameStateError::RestoreFailed;
            }
            if (!e.mod->restore(e.data, e.len, &err)) {
                std::string ignored;
                e.mod->restore(e.saved_payload.data(), e.saved_payload.size(), &ignored);
                RollbackHostEntries(pending);
                if (error) *error = std::string("host module ") + (e.mod->name ? e.mod->name : "?") + ": " + err;
                return GameStateError::RestoreFailed;
            }
            e.legacy_restored = true;
        }
        g_host_pending = std::move(pending);
        g_host_pending.prepared = true;
        return GameStateError::Ok;
    } catch (const SnapshotError& e) {
        if (error) *error = std::string("HOST chunk: ") + e.what();
        return GameStateError::RestoreFailed;
    }
}

void RollbackHostChunk() {
    if (!g_host_pending.prepared) return;
    RollbackHostEntries(g_host_pending);
    g_host_pending = HostPending{};
}

// Phase 2 host commit (non-fallible for modules whose prepare succeeded): applies restored state/flags only.
bool CommitHostChunk(std::string* error) {
    if (!g_host_pending.prepared) return true;
    for (auto& e : g_host_pending.entries) {
        if (!e.mod->prepare) continue;
        std::string err;
        bool ok = e.mod->commit ? e.mod->commit(e.data, e.len, &err) : e.mod->restore(e.data, e.len, &err);
        if (!ok) {
            if (error) *error = std::string("host module ") + (e.mod->name ? e.mod->name : "?") + ": " + err;
            return false;
        }
    }
    g_host_pending = HostPending{};
    return true;
}

// Phase 1 worker preparation: prepare_start callbacks create resources paused on gates; legacy start callbacks (no
// prepare_start) are fallible and invoked before commit so an injected failure leaves live state untouched.
bool PrepareHostStarts(std::string* error) {
    auto mods = SortedHostModules();
    std::vector<const HostStateModule*> prepared;
    for (const HostStateModule* m : mods) {
        if (!m->prepare_start) continue;
        const HostEntry* entry = nullptr;
        for (auto& e : g_host_pending.entries)
            if (e.id == m->id) {
                entry = &e;
                break;
            }
        if (!entry) continue;
        std::string err;
        if (!m->prepare_start(entry->data, entry->len, &err)) {
            if (error) *error = std::string("host module ") + (m->name ? m->name : "?") + ": " + err;
            for (auto it = prepared.rbegin(); it != prepared.rend(); ++it)
                if ((*it)->cancel_start) {
                    std::string ig;
                    (*it)->cancel_start(&ig);
                }
            return false;
        }
        prepared.push_back(m);
    }
    std::vector<const HostStateModule*> legacy_started;
    for (const HostStateModule* m : mods) {
        if (m->prepare_start || !m->start) continue;
        std::string err;
        if (!m->start(&err)) {
            if (error) *error = std::string("host module ") + (m->name ? m->name : "?") + ": " + err;
            for (auto it = legacy_started.rbegin(); it != legacy_started.rend(); ++it) {
                if ((*it)->stop) {
                    std::string ig;
                    (*it)->stop(&ig);
                }
                for (auto& e : g_host_pending.entries)
                    if (e.id == (*it)->id) e.legacy_started = false;
            }
            for (auto it = prepared.rbegin(); it != prepared.rend(); ++it)
                if ((*it)->cancel_start) {
                    std::string ig;
                    (*it)->cancel_start(&ig);
                }
            return false;
        }
        legacy_started.push_back(m);
        for (auto& e : g_host_pending.entries)
            if (e.id == m->id) e.legacy_started = true;
    }
    return true;
}

void CancelHostStarts() {
    auto mods = SortedHostModules();
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        const HostStateModule* m = *it;
        if (m->prepare_start && m->cancel_start) {
            std::string ig;
            m->cancel_start(&ig);
        }
    }
    for (auto& e : g_host_pending.entries) {
        if (e.legacy_started && e.mod && e.mod->stop) {
            std::string ig;
            e.mod->stop(&ig);
        }
        e.legacy_started = false;
    }
}

// Phase 3 host start: releases the resources prepared before commit (non-fallible for well-behaved modules).
bool StartHostChunkPostCommit(std::string* error) {
    auto mods = SortedHostModules();
    for (const HostStateModule* m : mods) {
        if (!m->prepare_start || !m->start) continue;
        std::string err;
        if (!m->start(&err)) {
            if (error) *error = std::string("host module ") + (m->name ? m->name : "?") + ": " + err;
            return false;
        }
    }
    return true;
}

// Recovery after a post-commit start failure: reset module flags and cancel any prepared resources.
void StopHostChunk() {
    auto mods = SortedHostModules();
    for (auto it = mods.rbegin(); it != mods.rend(); ++it) {
        const HostStateModule* m = *it;
        if (m->stop) {
            std::string ig;
            m->stop(&ig);
        }
    }
    g_host_pending = HostPending{};
}

struct ClockChunk {
    kernel::GuestClocks guest;
    app::ClockSnapshot app;
};

void WriteClockChunk(SnapshotWriter& w) {
    ClockChunk c;
    c.guest = kernel::CaptureGuestClocks();
    c.app = app::SnapshotClockState();
    w.U32(kClockChunkFormat);
    w.U64(c.guest.rdtsc);
    w.U64(c.guest.interrupt_100ns);
    w.U64(c.guest.perf_counter);
    w.U64(uint64_t(c.guest.system_time_100ns));
    w.U32(c.guest.tick_count);
    w.U64(c.app.guest_frame);
    w.U64(c.app.present_frame);
    w.U64(c.app.block_vb);
    w.U64(c.app.presents);
    w.U64(c.app.last_present_ns);
    uint32_t dt_bits;
    std::memcpy(&dt_bits, &c.app.measured_dt, 4);
    w.U32(dt_bits);
    w.U64(uint64_t(c.app.frame_epoch_offset_ns));
}

bool ParseClockChunk(SnapshotReader& r, ClockChunk* out, std::string* error) {
    try {
        uint32_t format = r.U32();
        if (format != kClockChunkFormat) {
            if (error) *error = "CLCK chunk has an unsupported format";
            return false;
        }
        ClockChunk c;
        c.guest.rdtsc = r.U64();
        c.guest.interrupt_100ns = r.U64();
        c.guest.perf_counter = r.U64();
        c.guest.system_time_100ns = int64_t(r.U64());
        c.guest.tick_count = r.U32();
        c.app.guest_frame = r.U64();
        c.app.present_frame = r.U64();
        c.app.block_vb = r.U64();
        c.app.presents = r.U64();
        c.app.last_present_ns = r.U64();
        uint32_t dt_bits = r.U32();
        std::memcpy(&c.app.measured_dt, &dt_bits, 4);
        c.app.frame_epoch_offset_ns = int64_t(r.U64());
        if (!r.AtEnd()) {
            if (error) *error = "CLCK chunk has trailing bytes";
            return false;
        }
        if (c.guest.rdtsc > kernel::kMaxTscTicks) {
            if (error) *error = "CLCK chunk rdtsc value out of range";
            return false;
        }
        if (c.guest.interrupt_100ns > kernel::kMaxInterrupt100ns) {
            if (error) *error = "CLCK chunk interrupt time out of range";
            return false;
        }
        if (c.guest.perf_counter > kernel::kMaxPerfCounter) {
            if (error) *error = "CLCK chunk performance counter out of range";
            return false;
        }
        if (c.guest.system_time_100ns < 0 || c.guest.system_time_100ns > kernel::kMaxSystemTime100ns) {
            if (error) *error = "CLCK chunk system time out of range";
            return false;
        }
        if (c.guest.tick_count > kernel::kMaxTickCountMs) {
            if (error) *error = "CLCK chunk tick count out of range";
            return false;
        }
        if (c.app.guest_frame > kernel::kMaxClockFrames || c.app.present_frame > kernel::kMaxClockFrames) {
            if (error) *error = "CLCK chunk frame counter out of range";
            return false;
        }
        if (c.app.block_vb > kernel::kMaxClockFrames || c.app.presents > kernel::kMaxClockFrames) {
            if (error) *error = "CLCK chunk statistics counter out of range";
            return false;
        }
        if (c.app.last_present_ns > uint64_t(kernel::kMaxClockOffsetNs)) {
            if (error) *error = "CLCK chunk last present timestamp out of range";
            return false;
        }
        if (c.app.frame_epoch_offset_ns < -kernel::kMaxClockOffsetNs ||
            c.app.frame_epoch_offset_ns > kernel::kMaxClockOffsetNs) {
            if (error) *error = "CLCK chunk frame epoch offset out of range";
            return false;
        }
        if (!std::isfinite(c.app.measured_dt) || c.app.measured_dt < 0.f || c.app.measured_dt > 1.f) {
            if (error) *error = "CLCK chunk has an invalid measured dt";
            return false;
        }
        if (out) *out = c;
        return true;
    } catch (const SnapshotError& e) {
        if (error) *error = std::string("CLCK chunk: ") + e.what();
        return false;
    }
}

}  // namespace

bool RegisterHostStateModule(const HostStateModule* module) {
    if (!module || !module->id || !module->save || !module->validate) return false;
    if (!module->restore && !(module->prepare && module->commit)) return false;
    if (module->prepare_start && !module->start) return false;
    auto& reg = HostModules();
    std::lock_guard<std::mutex> lock(reg.mu);
    for (const HostStateModule* m : reg.modules)
        if (m->id == module->id) return m == module;
    reg.modules.push_back(module);
    return true;
}

bool SaveHostModulePayload(uint32_t id, const std::function<void(SnapshotWriter&)>& write, std::vector<uint8_t>& out,
                           std::string* error) {
    try {
        SnapshotWriter w(0, {});
        w.BeginChunk(id);
        write(w);
        w.EndChunk();
        Snapshot tmp = w.Finish(Identity{}, AbiFingerprint{}, 1);
        out = std::move(tmp.chunks.front().data);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
}

GameStateResult CaptureGameState(Snapshot& out, const Identity& identity, const AbiFingerprint& abi, uint64_t created_ms) {
    std::vector<SavedGuestState> guests;
    std::string err;
    if (!CollectGuestStates(guests, &err)) {
        GameStateError code = err.find("not paused") != std::string::npos ? GameStateError::NotPaused
                                                                           : GameStateError::CollectFailed;
        return Result(code, err);
    }
    try {
        SnapshotWriter w(0, {});
        w.BeginChunk(kChunkMemory);
        if (!mem::WriteState(w, &err)) return Result(GameStateError::IoError, err);
        w.EndChunk();

        w.BeginChunk(kChunkKernel);
        if (!kernel::SaveKernelState(w, &err)) return Result(GameStateError::IoError, err);
        w.EndChunk();

        w.BeginChunk(kChunkThreads);
        WriteGuestStates(w, guests);
        w.EndChunk();

        w.BeginChunk(kChunkUdata);
        if (!kernel::SaveUdataState(w, &err)) return Result(GameStateError::IoError, err);
        w.EndChunk();

        w.BeginChunk(kChunkClock);
        WriteClockChunk(w);
        w.EndChunk();

        w.BeginChunk(kChunkHost);
        if (!SaveHostChunk(w, &err)) return Result(GameStateError::IoError, err);
        w.EndChunk();

        w.BeginChunk(kChunkGpu);
        if (d3d::GpuBackendAvailable()) {
            if (!d3d::CaptureGpuState(w, &err))
                return Result(GameStateError::CollectFailed, "GPU state capture failed: " + err);
        } else {
            w.U32(kGpuInactiveFormat);
            w.U32(kGpuInactiveVersion);
        }
        w.EndChunk();

        w.BeginChunk(kChunkAudio);
        if (!xdk::SaveAudioState(w, &err))
            return Result(GameStateError::CollectFailed, "audio state capture failed: " + err);
        w.EndChunk();

        out = w.Finish(identity, abi, created_ms);
        return Result(GameStateError::Ok);
    } catch (const SnapshotError& e) {
        return Result(GameStateError::IoError, e.what());
    } catch (const std::exception& e) {
        return Result(GameStateError::IoError, e.what());
    }
}

GameStateResult ValidateGameState(const Snapshot& in, const Identity& identity, const AbiFingerprint& abi) {
    if (in.version != kSnapshotVersion) return Result(GameStateError::InvalidSnapshot, "snapshot format version mismatch");
    if (!(in.identity == identity))
        return Result(GameStateError::IdentityMismatch, "snapshot XBE identity mismatch (saved for a different region or dump)");
    if (!(in.abi == abi)) return Result(GameStateError::AbiMismatch, "snapshot generated-code ABI fingerprint mismatch");
    std::string err;
    if (!in.Validate(identity, abi, &err)) return Result(GameStateError::InvalidSnapshot, err);

    const SnapshotChunk* mem_chunk = nullptr;
    const SnapshotChunk* kernel_chunk = nullptr;
    const SnapshotChunk* thread_chunk = nullptr;
    const SnapshotChunk* udata_chunk = nullptr;
    const SnapshotChunk* clock_chunk = nullptr;
    const SnapshotChunk* host_chunk = nullptr;
    const SnapshotChunk* gpu_chunk = nullptr;
    const SnapshotChunk* audio_chunk = nullptr;
    for (const auto& c : in.chunks) {
        auto take = [&](const SnapshotChunk*& slot, const char* name) -> GameStateResult {
            if (slot) return Result(GameStateError::DuplicateChunk, std::string("duplicate ") + name + " chunk");
            slot = &c;
            return Result(GameStateError::Ok);
        };
        GameStateResult r = Result(GameStateError::Ok);
        if (c.id == kChunkMemory)
            r = take(mem_chunk, "MEM");
        else if (c.id == kChunkKernel)
            r = take(kernel_chunk, "KRNL");
        else if (c.id == kChunkThreads)
            r = take(thread_chunk, "THRD");
        else if (c.id == kChunkUdata)
            r = take(udata_chunk, "UDAT");
        else if (c.id == kChunkClock)
            r = take(clock_chunk, "CLCK");
        else if (c.id == kChunkHost)
            r = take(host_chunk, "HOST");
        else if (c.id == kChunkGpu)
            r = take(gpu_chunk, "GPU");
        else if (c.id == kChunkAudio)
            r = take(audio_chunk, "AUDIO");
        else
            return Result(GameStateError::UnsupportedChunk, "snapshot contains an unknown chunk");
        if (!r.ok()) return r;
    }
    if (!mem_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the MEM chunk");
    if (!kernel_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the KRNL chunk");
    if (!thread_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the THRD chunk");
    if (!udata_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the UDAT chunk");
    if (!clock_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the CLCK chunk");
    if (!host_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the HOST chunk");
    if (!gpu_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the GPU chunk");
    if (!audio_chunk) return Result(GameStateError::MissingChunk, "snapshot is missing the AUDIO chunk");

    mem::GuestMemoryMap map;
    {
        SnapshotReader r(mem_chunk->data);
        if (!mem::ParseState(r, &map, &err)) return Result(GameStateError::ValidationFailed, err);
    }
    std::vector<SavedGuestState> guests;
    {
        SnapshotReader r(thread_chunk->data);
        if (!ReadGuestStates(r, guests, &err, &map)) return Result(GameStateError::ValidationFailed, err);
    }
    {
        SnapshotReader r(kernel_chunk->data);
        if (!kernel::ValidateKernelState(r, guests, &err, &map)) return Result(GameStateError::ValidationFailed, err);
    }
    {
        SnapshotReader r(udata_chunk->data);
        if (!kernel::ValidateUdataState(r, &err)) return Result(GameStateError::ValidationFailed, err);
    }
    {
        SnapshotReader r(clock_chunk->data);
        if (!ParseClockChunk(r, nullptr, &err)) return Result(GameStateError::ValidationFailed, err);
    }
    if (GameStateError he = ValidateHostChunk(host_chunk->data.data(), host_chunk->data.size(), &map, &err);
        he != GameStateError::Ok)
        return Result(he, err);
    if (GameStateError ge = ValidateGpuChunk(*gpu_chunk, &map, &err); ge != GameStateError::Ok) return Result(ge, err);
    {
        SnapshotReader r(audio_chunk->data);
        if (!xdk::ValidateAudioState(r, &map, &err))
            return Result(GameStateError::ValidationFailed, "AUDIO chunk: " + err);
    }
    return Result(GameStateError::Ok);
}

GameStateResult RestoreGameState(const Snapshot& in, const Identity& identity, const AbiFingerprint& abi) {
    if (GameStateResult v = ValidateGameState(in, identity, abi); !v.ok()) return v;
    const SnapshotChunk* mem_chunk = in.Find(kChunkMemory);
    const SnapshotChunk* kernel_chunk = in.Find(kChunkKernel);
    const SnapshotChunk* thread_chunk = in.Find(kChunkThreads);
    const SnapshotChunk* udata_chunk = in.Find(kChunkUdata);
    const SnapshotChunk* clock_chunk = in.Find(kChunkClock);
    const SnapshotChunk* host_chunk = in.Find(kChunkHost);
    const SnapshotChunk* gpu_chunk = in.Find(kChunkGpu);
    const SnapshotChunk* audio_chunk = in.Find(kChunkAudio);
    std::string err;
    mem::GuestMemoryMap map;
    {
        SnapshotReader r(mem_chunk->data);
        if (!mem::ParseState(r, &map, &err)) return Result(GameStateError::RestoreFailed, err);
    }
    std::vector<SavedGuestState> guests;
    {
        SnapshotReader r(thread_chunk->data);
        if (!ReadGuestStates(r, guests, &err, &map)) return Result(GameStateError::RestoreFailed, err);
    }
    ClockChunk clocks;
    {
        SnapshotReader r(clock_chunk->data);
        if (!ParseClockChunk(r, &clocks, &err)) return Result(GameStateError::RestoreFailed, err);
    }
    if (!state::WaitUnwound(0))
        return Result(GameStateError::RestoreFailed, "live guest/host threads must be aborted and unwound before restore");
    if (state::AbortRequested())
        return Result(GameStateError::RestoreFailed,
                      "abort is still pending (recovery quarantine); wait for unwind and finish abort before restore");

    // Phase 1: non-destructive preparation. Nothing live is destroyed or modified until every fallible step passes.
    // Restore Xbox links first (rollback restores the previous link table on any later failure); device mounts are
    // the current remapped host paths and are never taken from the snapshot.
    bool udata_staged = false;
    bool udata_committed = false;
    bool file_handles_suspended = false;
    std::shared_ptr<mem::RestorePlan> mem_plan;
    bool host_prepared = false;
    bool host_starts_prepared = false;
    std::shared_ptr<kernel::HostThreadStart> tick_start, timer_start, dpc_start;
    bool kernel_workers_prepared = false;
    bool guest_threads_prepared = false;

    auto fail_precommit = [&](GameStateError code, const std::string& msg) {
        if (guest_threads_prepared) {
            kernel::CancelRestoredThreads();
            guest_threads_prepared = false;
        }
        if (kernel_workers_prepared) {
            kernel::CancelKernelTickWorker(tick_start);
            kernel::CancelTimerDpcWorkers(timer_start, dpc_start);
            tick_start.reset();
            timer_start.reset();
            dpc_start.reset();
            kernel_workers_prepared = false;
        }
        if (host_starts_prepared) {
            CancelHostStarts();
            host_starts_prepared = false;
        }
        if (host_prepared) {
            RollbackHostChunk();
            host_prepared = false;
        }
        if (mem_plan) {
            mem::RollbackRestore(mem_plan);
            mem_plan.reset();
        }
        kernel::RollbackKernelRestorePlan();
        if (udata_staged || udata_committed) {
            kernel::RollbackUdataRestore();
            udata_staged = udata_committed = false;
        }
        if (file_handles_suspended) {
            kernel::ResumeOldFileHandlesAfterFailedRestore();
            file_handles_suspended = false;
        }
        return Result(code, msg);
    };

    {
        SnapshotReader r(kernel_chunk->data);
        if (!kernel::PrepareKernelLinks(r, &err)) return Result(GameStateError::RestoreFailed, err);
    }
    {
        SnapshotReader r(udata_chunk->data);
        if (!kernel::StageUdataRestore(r, &err)) return fail_precommit(GameStateError::RestoreFailed, err);
        udata_staged = true;
    }
    // Old File handles must be closed before the UDATA directory swap; they are reopened if any later step fails.
    kernel::SuspendOldFileHandlesForRestore();
    file_handles_suspended = true;
    if (!kernel::CommitUdataRestore(&err)) return fail_precommit(GameStateError::RestoreFailed, err);
    udata_committed = true;
    {
        SnapshotReader r(kernel_chunk->data);
        if (!kernel::PrepareKernelRestorePlan(r, guests, &map, &err))
            return fail_precommit(GameStateError::RestoreFailed, err);
    }
    {
        SnapshotReader r(mem_chunk->data);
        if (!mem::PrepareRestore(r, mem_plan, &err)) return fail_precommit(GameStateError::RestoreFailed, err);
    }
    if (GameStateError he = PrepareHostChunk(host_chunk->data.data(), host_chunk->data.size(), &map, &err);
        he != GameStateError::Ok)
        return fail_precommit(he, err);
    host_prepared = true;
    if (!PrepareHostStarts(&err)) return fail_precommit(GameStateError::RestoreFailed, err);
    host_starts_prepared = true;
    if (!kernel::PrepareKernelTickWorker(tick_start, &err)) return fail_precommit(GameStateError::RestoreFailed, err);
    if (!kernel::PrepareTimerDpcWorkers(timer_start, dpc_start, &err)) {
        kernel::CancelKernelTickWorker(tick_start);
        tick_start.reset();
        return fail_precommit(GameStateError::RestoreFailed, err);
    }
    kernel_workers_prepared = true;
    if (!kernel::PrepareRestoredThreads(guests, &err)) return fail_precommit(GameStateError::RestoreFailed, err);
    guest_threads_prepared = true;

    // Phase 2: commit. No fallible operations remain here.
    kernel::ResetKernelTickWorker();
    kernel::ResetTimerDpcWorkers();
    kernel::ResetTimerDpcWorkerFlags();
    kernel::CommitKernelRestorePlan();
    mem::CommitRestore(mem_plan);
    mem_plan.reset();
    // Snapshot memory overwrote the dispatcher serial/stamp fields; re-stamp pointer bindings so FromPointer keeps
    // object identity after the memory commit.
    kernel::RestampObjectBindings();
    kernel::RestoreGuestClocks(clocks.guest);
    app::RestoreClockState(clocks.app);
    kernel::FinalizeUdataRestore();
    udata_staged = udata_committed = false;

    // Phase 3: apply host state, release prepared workers/threads, and wait for the restored guest threads to
    // acknowledge their initial resume. If any post-commit start/resume step fails, abort/unwind everything and
    // reset host worker flags (recovery policy: restored snapshot state remains committed but quiescent).
    auto recover = [&](const std::string& msg) {
        state::CancelRestoreResume();
        if (guest_threads_prepared) {
            kernel::CancelRestoredThreads();
            guest_threads_prepared = false;
        }
        if (tick_start) {
            kernel::CancelKernelTickWorker(tick_start);
            tick_start.reset();
        }
        if (timer_start || dpc_start) {
            kernel::CancelTimerDpcWorkers(timer_start, dpc_start);
            timer_start.reset();
            dpc_start.reset();
        }
        // Request abort before stopping host modules so paused/active workers unwind instead of blocking module stop
        // (e.g. DirectSound PauseOutput/StopOutput waiting on an audio worker). Then cancel prepared module
        // workers/gates and reset host flags before waiting for participants to unwind.
        state::RequestAbort();
        StopHostChunk();
        bool unwound = state::WaitUnwound(5000);
        if (unwound) state::FinishAbort();
        kernel::ClearRestoredThreadRegistry();
        kernel::ResetKernelTickWorker();
        kernel::ResetTimerDpcWorkerFlags();
        if (!unwound) {
            return Result(GameStateError::RestoreFailed,
                          msg + "; recovery abort remains pending: live threads/workers did not unwind within 5s");
        }
        return Result(GameStateError::RestoreFailed, msg);
    };
    if (!CommitHostChunk(&err)) return recover(err);
    if (GameStateError ge = RestoreGpuChunk(*gpu_chunk, &map, &err); ge != GameStateError::Ok) return recover(err);
    {
        SnapshotReader r(audio_chunk->data);
        if (!xdk::RestoreAudioState(r, &map, &err))
            return recover("audio state restore failed: " + err);
    }
    if (!StartHostChunkPostCommit(&err)) return recover(err);
    if (!kernel::CommitKernelTickWorker(tick_start)) return recover("kernel tick worker could not be started");
    if (!kernel::CommitTimerDpcWorkers(timer_start, dpc_start)) return recover("timer/dpc worker could not be started");
    tick_start.reset();
    timer_start.reset();
    dpc_start.reset();
    state::BeginRestoreResume(uint32_t(guests.size()));
    kernel::CommitRestoredThreads();
    guest_threads_prepared = false;
    if (!state::WaitRestoreResume(5000, &err)) return recover(err);
    return Result(GameStateError::Ok);
}

}  // namespace state
