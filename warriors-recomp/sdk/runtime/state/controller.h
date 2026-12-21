#pragma once
// M4 F5/F6 quick save/load controller. A single background worker serializes save/load requests so the window thread
// never blocks in WndProc. The quick slot is per region: <exe dir>/savestate/quick.wrs (EUR) or quick_usa.wrs (USA),
// a v3 Snapshot container written atomically. Snapshots carry the loaded XBE's SHA-1, so they do not cross regions.
#include <cstdint>
#include <filesystem>
#include <string>

namespace state::controller {

enum class Phase : uint8_t { Idle, Saving, Loading, Saved, Loaded, Error };
enum class Action : uint8_t { None, Save, Load };

struct Status {
    Phase phase = Phase::Idle;
    Action action = Action::None;
    std::string message;      // error detail for Error; empty for success/busy phases
    uint64_t timestamp_ms = 0;  // wall-clock Unix ms of the last status change
    uint64_t sequence = 0;    // increments on every status change (overlay can detect repeats)
};

// Exact quick slot path of the active region: <exe dir>/savestate/quick.wrs (EUR) or quick_usa.wrs (USA).
std::filesystem::path QuickSlotPath();

// Starts the worker lazily / logs the quick slot path once. Safe to call repeatedly.
void Init();
// Stops and joins the worker; drops queued requests. Safe to call at app shutdown and repeatedly.
void Shutdown();

// Queue a quick save/load. Returns false only when the controller cannot accept the request (worker start failure or
// queue full). Requests are serialized; a duplicate of the running action or the last queued action is coalesced.
bool RequestQuickSave();
bool RequestQuickLoad();

Status GetStatus();
// Waits until no request is running or queued. Returns true when idle, false on timeout.
bool WaitIdle(uint32_t timeout_ms = 30000);

// Overlay helpers: plain status line and recency check (busy phases always visible; final phases for hold_ms).
std::string FormatStatusLine(const Status& status);
bool StatusIsRecent(const Status& status, uint64_t now_ms, uint32_t hold_ms = 4000);
uint64_t NowMs();

}  // namespace state::controller
