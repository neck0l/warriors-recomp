#include "state/controller.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "app/app.h"
#include "app/identity.h"
#include "core/input.h"
#include "core/log.h"
#include "state/exec.h"
#include "state/gamestate.h"
#include "state/snapshot.h"

namespace state::controller {

namespace {

constexpr uint32_t kQuiesceTimeoutMs = 5000;
constexpr uint32_t kUnwindTimeoutMs = 5000;
constexpr size_t kMaxPending = 4;

struct ControllerState {
    std::mutex mu;
    std::condition_variable worker_cv;
    std::condition_variable idle_cv;
    std::thread worker;
    std::deque<Action> queue;
    Status status;
    bool active = false;
    bool stop = false;
    bool quarantined = false;
    bool logged_path = false;
    Action current_action = Action::None;

    ~ControllerState() {
        {
            std::lock_guard lk(mu);
            stop = true;
            queue.clear();
            worker_cv.notify_all();
        }
        if (worker.joinable()) worker.join();
    }
};

ControllerState& C() {
    static ControllerState c;
    return c;
}

void SetStatusLocked(ControllerState& c, Phase phase, Action action, std::string message) {
    c.status.phase = phase;
    c.status.action = action;
    c.status.message = std::move(message);
    c.status.timestamp_ms = state::NowUnixMs();
    c.status.sequence++;
    c.idle_cv.notify_all();
}

void FinishSuccess(Action action, Phase phase) {
    ControllerState& c = C();
    {
        std::lock_guard lk(c.mu);
        c.quarantined = false;
        SetStatusLocked(c, phase, action, {});
    }
}

void FinishError(Action action, const std::string& message) {
    ControllerState& c = C();
    {
        std::lock_guard lk(c.mu);
        SetStatusLocked(c, Phase::Error, action, message);
    }
    LOGE("savestate: %s", FormatStatusLine(GetStatus()).c_str());
}

void WorkerLoop();

bool EnsureWorkerLocked(ControllerState& c) {
    if (c.worker.joinable()) return true;
    if (c.stop) return false;
    try {
        c.worker = std::thread(WorkerLoop);
    } catch (const std::exception& e) {
        LOGE("savestate: controller worker could not start: %s", e.what());
        SetStatusLocked(c, Phase::Error, Action::None, "controller worker could not start");
        return false;
    }
    return true;
}

struct PauseGuard {
    bool active = false;
    ~PauseGuard() {
        if (active) state::ResumeFromPause();
    }
    void Resume() {
        if (!active) return;
        state::ResumeFromPause();
        active = false;
    }
};

void DoSave() {
    ControllerState& c = C();
    bool quarantined = false;
    {
        std::lock_guard lk(c.mu);
        quarantined = c.quarantined;
    }
    if (quarantined) {
        FinishError(Action::Save, "game is not running after a failed load; load a snapshot or restart");
        return;
    }
    if (state::AbortRequested()) {
        FinishError(Action::Save, "abort is still pending (recovery quarantine)");
        return;
    }

    const state::Identity id = app::SnapshotIdentity();
    const state::AbiFingerprint abi = app::SnapshotAbiFingerprint();
    const std::filesystem::path path = QuickSlotPath();

    if (!state::RequestPause()) {
        FinishError(Action::Save, "could not pause game (pause already active or abort pending)");
        return;
    }
    PauseGuard pause;
    pause.active = true;
    if (!state::WaitQuiesced(kQuiesceTimeoutMs)) {
        pause.Resume();
        FinishError(Action::Save, "game did not quiesce in time");
        return;
    }

    state::Snapshot snap;
    state::GameStateResult cap = state::CaptureGameState(snap, id, abi, 0);
    // Resume before validation/serialization/write so the game is paused only for the in-memory capture.
    pause.Resume();
    if (!cap.ok()) {
        FinishError(Action::Save, "capture failed: " + cap.message);
        return;
    }
    state::GameStateResult val = state::ValidateGameState(snap, id, abi);
    if (!val.ok()) {
        FinishError(Action::Save, "captured snapshot is invalid: " + val.message);
        return;
    }

    std::error_code ec;
    const auto dir = path.parent_path();
    if (!dir.empty()) {
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            FinishError(Action::Save, "cannot create savestate directory: " + ec.message());
            return;
        }
    }
    std::string err;
    if (!snap.WriteFileAtomic(path, &err)) {
        FinishError(Action::Save, "could not write quick save: " + err);
        return;
    }
    FinishSuccess(Action::Save, Phase::Saved);
    LOGI("savestate: quick save written to %ls", path.c_str());
}

void DoLoad() {
    ControllerState& c = C();
    if (state::AbortRequested()) {
        FinishError(Action::Load, "abort is still pending (recovery quarantine)");
        return;
    }
    const std::filesystem::path path = QuickSlotPath();
    state::Snapshot snap;
    std::string err;
    if (!state::Snapshot::ReadFile(path, snap, &err)) {
        FinishError(Action::Load, "could not read quick save: " + err);
        return;
    }
    const state::Identity id = app::SnapshotIdentity();
    const state::AbiFingerprint abi = app::SnapshotAbiFingerprint();
    // Full validation before pausing/aborting: a bad file leaves the live game untouched.
    state::GameStateResult val = state::ValidateGameState(snap, id, abi);
    if (!val.ok()) {
        FinishError(Action::Load, "quick save is not valid: " + val.message);
        return;
    }

    if (!state::RequestPause()) {
        FinishError(Action::Load, "could not pause game (pause already active or abort pending)");
        return;
    }
    if (!state::WaitQuiesced(kQuiesceTimeoutMs)) {
        state::ResumeFromPause();
        FinishError(Action::Load, "game did not quiesce in time");
        return;
    }

    state::RequestAbort();
    if (!state::WaitUnwound(kUnwindTimeoutMs)) {
        // Leave abort pending: recovery quarantine; do not FinishAbort while participants are still unwinding.
        {
            std::lock_guard lk(c.mu);
            c.quarantined = true;
        }
        FinishError(Action::Load, "live threads did not unwind; abort remains pending");
        return;
    }
    state::FinishAbort();

    state::GameStateResult rr = state::RestoreGameState(snap, id, abi);
    if (!rr.ok()) {
        // Restore is transactional; on any failure the game is left quiescent (or recovery-quarantined if abort is
        // still pending). Retrying a load is allowed; saving a dead/quiescent state is not.
        {
            std::lock_guard lk(c.mu);
            c.quarantined = true;
        }
        FinishError(Action::Load, "restore failed: " + rr.message);
        return;
    }
    input::OnStateLoaded();
    FinishSuccess(Action::Load, Phase::Loaded);
    LOGI("savestate: quick load restored from %ls", path.c_str());
}

void WorkerLoop() {
    ControllerState& c = C();
    for (;;) {
        Action action = Action::None;
        {
            std::unique_lock lk(c.mu);
            c.worker_cv.wait(lk, [&] { return c.stop || !c.queue.empty(); });
            if (c.stop) break;
            action = c.queue.front();
            c.queue.pop_front();
            c.active = true;
            c.current_action = action;
            c.status.phase = action == Action::Save ? Phase::Saving : Phase::Loading;
            c.status.action = action;
            c.status.message.clear();
            c.status.timestamp_ms = state::NowUnixMs();
            c.status.sequence++;
            c.idle_cv.notify_all();
        }
        try {
            if (action == Action::Save)
                DoSave();
            else
                DoLoad();
        } catch (const std::exception& e) {
            if (action == Action::Load) {
                std::lock_guard lk(c.mu);
                c.quarantined = true;
            }
            FinishError(action, std::string("unexpected error: ") + e.what());
        } catch (...) {
            if (action == Action::Load) {
                std::lock_guard lk(c.mu);
                c.quarantined = true;
            }
            FinishError(action, "unexpected error");
        }
        {
            std::lock_guard lk(c.mu);
            c.active = false;
            c.current_action = Action::None;
            c.idle_cv.notify_all();
        }
    }
    {
        std::lock_guard lk(c.mu);
        c.active = false;
        c.current_action = Action::None;
        c.idle_cv.notify_all();
    }
}

}  // namespace

std::filesystem::path QuickSlotPath() {
    // per-region slot: EUR savestate/quick.wrs (unchanged), USA savestate/quick_usa.wrs
    const wchar_t* slot = app::ActiveRegion().quick_slot;
    return app::ExeDir() / (slot ? slot : L"savestate/quick.wrs");
}

void Init() {
    ControllerState& c = C();
    std::filesystem::path path;
    bool log = false;
    {
        std::lock_guard lk(c.mu);
        EnsureWorkerLocked(c);
        if (!c.logged_path) {
            c.logged_path = true;
            log = true;
            path = QuickSlotPath();
        }
    }
    if (log) LOGI("savestate: quick slot %ls", path.c_str());
}

void Shutdown() {
    ControllerState& c = C();
    std::thread th;
    {
        std::lock_guard lk(c.mu);
        c.stop = true;
        c.queue.clear();
        c.worker_cv.notify_all();
        th = std::move(c.worker);
    }
    if (th.joinable()) th.join();
    {
        std::lock_guard lk(c.mu);
        c.stop = false;
        c.active = false;
        c.current_action = Action::None;
        c.idle_cv.notify_all();
    }
}

bool RequestQuickSave() {
    Init();
    ControllerState& c = C();
    std::lock_guard lk(c.mu);
    if (!c.worker.joinable() || c.stop) return false;
    if (c.active && c.current_action == Action::Save && c.queue.empty()) return true;
    if (!c.queue.empty() && c.queue.back() == Action::Save) return true;
    if (c.queue.size() >= kMaxPending) return false;
    c.queue.push_back(Action::Save);
    c.worker_cv.notify_one();
    return true;
}

bool RequestQuickLoad() {
    Init();
    ControllerState& c = C();
    std::lock_guard lk(c.mu);
    if (!c.worker.joinable() || c.stop) return false;
    if (c.active && c.current_action == Action::Load && c.queue.empty()) return true;
    if (!c.queue.empty() && c.queue.back() == Action::Load) return true;
    if (c.queue.size() >= kMaxPending) return false;
    c.queue.push_back(Action::Load);
    c.worker_cv.notify_one();
    return true;
}

Status GetStatus() {
    ControllerState& c = C();
    std::lock_guard lk(c.mu);
    return c.status;
}

bool WaitIdle(uint32_t timeout_ms) {
    ControllerState& c = C();
    std::unique_lock lk(c.mu);
    auto idle = [&] { return !c.active && c.queue.empty(); };
    if (idle()) return true;
    return c.idle_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), idle);
}

std::string FormatStatusLine(const Status& status) {
    switch (status.phase) {
        case Phase::Idle: return {};
        case Phase::Saving: return "Quick Save: saving...";
        case Phase::Loading: return "Quick Load: loading...";
        case Phase::Saved: return "Quick Save: saved";
        case Phase::Loaded: return "Quick Load: loaded";
        case Phase::Error: {
            const char* prefix = status.action == Action::Save   ? "Quick Save failed: "
                                 : status.action == Action::Load ? "Quick Load failed: "
                                                                 : "Savestate failed: ";
            return std::string(prefix) + (status.message.empty() ? "unknown error" : status.message);
        }
    }
    return {};
}

bool StatusIsRecent(const Status& status, uint64_t now_ms, uint32_t hold_ms) {
    if (status.phase == Phase::Idle) return false;
    if (status.phase == Phase::Saving || status.phase == Phase::Loading) return true;
    if (!status.timestamp_ms) return false;
    if (now_ms < status.timestamp_ms) return true;  // clock moved backwards; keep showing briefly
    return now_ms - status.timestamp_ms <= hold_ms;
}

uint64_t NowMs() { return state::NowUnixMs(); }

}  // namespace state::controller
