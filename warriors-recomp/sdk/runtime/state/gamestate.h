#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "state/snapshot.h"

namespace mem {
struct GuestMemoryMap;
}

// M2/M3 full guest/kernel/memory/UDATA/clock/GPU/audio savestate orchestration. The controller pauses and quiesces
// all guest and host worker threads (RequestPause + WaitQuiesced) before CaptureGameState; for a load it aborts and
// unwinds the current guest threads (RequestAbort + WaitUnwound + FinishAbort) before RestoreGameState. GPU and
// AUDIO chunks are required; the GPU chunk records an explicit inactive marker when no GPU backend is initialized.
namespace state {

enum class GameStateError : uint32_t {
    Ok = 0,
    InvalidArgument,
    InvalidSnapshot,
    IdentityMismatch,
    AbiMismatch,
    MissingChunk,
    DuplicateChunk,
    UnsupportedChunk,
    CorruptChunk,
    MissingHostHandler,
    NotPaused,
    CollectFailed,
    ValidationFailed,
    RestoreFailed,
    IoError,
};

struct GameStateResult {
    GameStateError code = GameStateError::Ok;
    std::string message;
    bool ok() const { return code == GameStateError::Ok; }
    explicit operator bool() const { return ok(); }
};

// Host-specific state modules (game hooks, prompt cache, APU clock, VBlank worker, ...). Each module owns a stable
// 4-character id and serializes a small self-contained payload inside the HOST chunk. Modules are registered by
// static initializers; every snapshot carries the exact set of registered modules.
struct HostStateModule {
    uint32_t id = 0;
    const char* name = nullptr;
    bool (*save)(std::vector<uint8_t>& out, std::string* error) = nullptr;
    bool (*validate)(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) = nullptr;
    // Legacy restore (used when prepare/commit are not provided): fallible and mutating; the orchestrator saves the
    // module's current payload first and rolls it back if a later module fails.
    bool (*restore)(const uint8_t* data, size_t size, std::string* error) = nullptr;
    // start (optional): with prepare_start, releases the resources prepared before commit (must be non-fallible);
    // without prepare_start it is a legacy fallible start invoked before commit.
    bool (*start)(std::string* error) = nullptr;
    // Two-phase state restore: prepare validates/prepares without mutating live state (fallible, pre-commit); commit
    // applies the restored state (non-fallible, post-commit).
    bool (*prepare)(const uint8_t* data, size_t size, const mem::GuestMemoryMap* map, std::string* error) = nullptr;
    bool (*commit)(const uint8_t* data, size_t size, std::string* error) = nullptr;
    // Two-phase worker start: prepare_start creates/prepares worker resources before commit (fallible, no live state
    // mutation); cancel_start releases them if restore aborts before commit; stop resets flags/cancels resources
    // during recovery after a post-commit start failure.
    bool (*prepare_start)(const uint8_t* data, size_t size, std::string* error) = nullptr;
    void (*cancel_start)(std::string* error) = nullptr;
    void (*stop)(std::string* error) = nullptr;
};
bool RegisterHostStateModule(const HostStateModule* module);
// Helper for module save callbacks: runs write on a SnapshotWriter using id as a temporary chunk tag and returns
// the chunk payload bytes.
bool SaveHostModulePayload(uint32_t id, const std::function<void(SnapshotWriter&)>& write, std::vector<uint8_t>& out,
                           std::string* error = nullptr);

// Capture all M2 chunks (MEM, KRNL, THRD, UDAT, CLCK, HOST) into out. Requires the pause barrier to be active and
// all participants quiesced (CollectGuestStates enforces this).
GameStateResult CaptureGameState(Snapshot& out, const Identity& identity, const AbiFingerprint& abi, uint64_t created_ms = 0);
// Strict validation without mutating live state: format/identity/ABI, required chunks, structural validation of
// every chunk (memory bounds, kernel object table, guest states, UDATA paths, clocks, host modules).
GameStateResult ValidateGameState(const Snapshot& in, const Identity& identity, const AbiFingerprint& abi);
// Validate then restore everything. Requires all guest/host threads to have been aborted and unwound first.
// Restore is transactional: all fallible preparation (including host module state/worker preparation and restored
// thread/worker OS-thread creation) happens before commit, and a failure before commit leaves live state untouched.
// Recovery policy for a post-commit failure (a host module start callback returning false or a restored guest thread
// failing its initial resume handshake): all started threads/workers are aborted and unwound, host worker flags are
// reset, and RestoreFailed is returned. The restored snapshot state remains committed but quiescent; the caller may
// retry RestoreGameState or load another snapshot.
GameStateResult RestoreGameState(const Snapshot& in, const Identity& identity, const AbiFingerprint& abi);

}  // namespace state
