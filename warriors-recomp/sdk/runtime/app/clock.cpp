// Host frame clock: display timing, guest VBlank pacing and present pacing. Kept separate from the window code so
// the savestate tests can link and exercise the clock rebase without the GUI dependencies.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "app/app.h"
#include "core/log.h"

namespace app {
namespace {

using Clock = std::chrono::steady_clock;

// the game window's monitor's refresh rate, read again each second (a mode change, a move to another monitor); 0
// when unreadable
uint32_t RefreshRate() {
    static uint32_t rate = 0;
    static ULONGLONG next = 0;
    if (ULONGLONG now = GetTickCount64(); now >= next) {
        next = now + 1000;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        rate = GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY), &mi) &&
                       EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1
                   ? mode.dmDisplayFrequency
                   : 0;
    }
    return rate;
}

// One epoch for guest VBlank + Pace while sim is still locked to the guest rate (PAL 50 Hz EUR, NTSC 60 Hz USA).
// Stored in steady-clock nanoseconds so RestoreClockState can rebase it atomically while the guest is quiesced.
const int64_t kEpochInitNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
std::atomic<int64_t> g_frame_epoch_ns{kEpochInitNs};
std::atomic<uint64_t> g_guest_frame{0};
std::atomic<uint64_t> g_present_frame{0};
std::atomic<uint64_t> g_block_vb{0};
std::atomic<uint64_t> g_presents{0};
std::atomic<uint64_t> g_last_present_ns{0};
std::atomic<float> g_measured_dt{0.f};

int64_t SteadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

Clock::time_point Epoch() { return Clock::time_point(std::chrono::nanoseconds(g_frame_epoch_ns.load(std::memory_order_acquire))); }

std::chrono::nanoseconds HzPeriod(uint32_t hz) {
    if (!hz) hz = GuestRefreshHz();
    return std::chrono::nanoseconds(1000000000ull / hz);
}

void WaitUntil(Clock::time_point target) {
    for (;;) {
        auto left = target - Clock::now();
        if (left <= std::chrono::nanoseconds(0)) break;
        if (left > std::chrono::milliseconds(2)) Sleep(1);
        else std::this_thread::yield();
    }
}

// Timing baselines are reset with the clock on load: saved frame counters can be far below the live ones.
Clock::time_point g_timing_next{};
bool g_timing_initialized = false;
uint64_t g_timing_prev_p = 0, g_timing_prev_b = 0;

void LogTimingStats() {
    auto now = Clock::now();
    if (!g_timing_initialized) {
        g_timing_initialized = true;
        g_timing_next = now + std::chrono::seconds(5);
        return;
    }
    if (now < g_timing_next) return;
    g_timing_next = now + std::chrono::seconds(5);
    uint64_t p = g_presents.load(std::memory_order_relaxed);
    uint64_t b = g_block_vb.load(std::memory_order_relaxed);
    double sec = 5.0;
    LOGR("timing: present=%.1f Hz block_vb=%.1f Hz scale=%.3f target=%u guest=%u vsync_present=%d refresh=%u",
         (p >= g_timing_prev_p ? p - g_timing_prev_p : 0) / sec,
         (b >= g_timing_prev_b ? b - g_timing_prev_b : 0) / sec, FrameTimeScale(), TargetDisplayHz(),
         GuestRefreshHz(), PresentUseVsync() ? 1 : 0, RefreshRate());
    g_timing_prev_p = p;
    g_timing_prev_b = b;
}

}  // namespace

uint32_t TargetDisplayHz() {
    uint32_t cap = Get().fps_cap;
    if (cap == kFpsCapRefresh) cap = RefreshRate();
    const uint32_t guest = GuestRefreshHz();
    if (cap == 0) {
        // Uncapped: pace to the panel if known, else leave guest rate (hooks still see measured dt).
        uint32_t ref = RefreshRate();
        return ref > 1 ? ref : guest;
    }
    if (cap > 240) cap = 240;
    // The guest runs at its region's VBlank rate (EUR PAL 50 Hz, USA NTSC 60 Hz). Presenting at 120+
    // (scale <= 0.5) makes fog/XACT frame-count logic wobble — brightness flash + sticky cues. Cap paced
    // presents at 60 until sim is decoupled from present (frame_generation is not wired yet).
    constexpr uint32_t kMaxStableHz = 60;
    if (cap > kMaxStableHz) {
        static bool once = false;
        if (!once) {
            once = true;
            LOGR("timing: fps_cap=%u clamped to %u for %s stability (fog/audio); set %u or lower", cap, kMaxStableHz,
                 ActiveRegion().label, kMaxStableHz);
        }
        cap = kMaxStableHz;
    }
    return cap;
}

float FrameTimeScale() {
    uint32_t disp = TargetDisplayHz();
    uint32_t guest = GuestRefreshHz();
    if (!disp || disp <= guest) return 1.f;
    return float(guest) / float(disp);
}

float MeasuredFrameDt() { return g_measured_dt.load(std::memory_order_relaxed); }

uint32_t DisplayFrameUs() {
    uint32_t hz = TargetDisplayHz();
    if (!hz) hz = GuestRefreshHz();
    return 1000000u / hz;
}

Clock::time_point FrameEpoch() { return Epoch(); }

void FrameClockWaitGuest() {
    uint64_t i = g_guest_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    WaitUntil(Epoch() + HzPeriod(TargetDisplayHz()) * i);
}

void NoteBlockUntilVBlank() { g_block_vb.fetch_add(1, std::memory_order_relaxed); }

void NotePresentedFrame() {
    using namespace std::chrono;
    auto now = Clock::now();
    uint64_t ns = uint64_t(duration_cast<nanoseconds>(now.time_since_epoch()).count());
    uint64_t prev = g_last_present_ns.exchange(ns, std::memory_order_relaxed);
    if (prev) {
        float dt = float(ns - prev) * 1e-9f;
        if (dt > 0.f && dt < 0.25f) g_measured_dt.store(dt, std::memory_order_relaxed);
    }
    g_presents.fetch_add(1, std::memory_order_relaxed);
    LogTimingStats();
}

bool PresentUseVsync() {
    if (!Get().vsync) return false;
    uint32_t target = TargetDisplayHz();
    uint32_t ref = RefreshRate();
    // VSync only when the panel divides the target evenly — else Present(1) on e.g. 164 Hz fights Pace at the guest rate.
    return ref && target && (ref % target) == 0;
}

void Pace() {
    uint32_t hz = TargetDisplayHz();
    if (!hz) hz = GuestRefreshHz();
    uint64_t i = g_present_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    auto period = HzPeriod(hz);
    auto epoch = Epoch();
    auto target = epoch + period * i;
    auto now = Clock::now();
    // Late by a full period or more: skip whole periods (no catch-up burst of presents).
    if (target + period < now) {
        uint64_t behind = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now - epoch).count() /
                                   std::max<int64_t>(period.count(), 1)) +
                          1;
        g_present_frame.store(behind, std::memory_order_relaxed);
        target = epoch + period * behind;
    }
    WaitUntil(target);
}

ClockSnapshot SnapshotClockState() {
    ClockSnapshot s;
    s.guest_frame = g_guest_frame.load(std::memory_order_relaxed);
    s.present_frame = g_present_frame.load(std::memory_order_relaxed);
    s.block_vb = g_block_vb.load(std::memory_order_relaxed);
    s.presents = g_presents.load(std::memory_order_relaxed);
    s.last_present_ns = g_last_present_ns.load(std::memory_order_relaxed);
    s.measured_dt = g_measured_dt.load(std::memory_order_relaxed);
    s.frame_epoch_offset_ns = g_frame_epoch_ns.load(std::memory_order_acquire) - SteadyNs();
    return s;
}

void RestoreClockState(const ClockSnapshot& s) {
    constexpr uint64_t kMaxFrames = 1000000000ull;
    constexpr int64_t kMaxOffsetNs = 10ll * 365 * 24 * 3600 * 1000000000ll;
    uint64_t guest_frame = std::min(s.guest_frame, kMaxFrames);
    uint64_t present_frame = std::min(s.present_frame, kMaxFrames);
    uint64_t block_vb = std::min(s.block_vb, kMaxFrames);
    uint64_t presents = std::min(s.presents, kMaxFrames);
    uint64_t last_present_ns = std::min(s.last_present_ns, uint64_t(kMaxOffsetNs));
    int64_t offset = std::clamp(s.frame_epoch_offset_ns, -kMaxOffsetNs, kMaxOffsetNs);
    float dt = std::isfinite(s.measured_dt) && s.measured_dt >= 0.f && s.measured_dt <= 1.f ? s.measured_dt : 0.f;
    g_guest_frame.store(guest_frame, std::memory_order_relaxed);
    g_present_frame.store(present_frame, std::memory_order_relaxed);
    g_block_vb.store(block_vb, std::memory_order_relaxed);
    g_presents.store(presents, std::memory_order_relaxed);
    g_last_present_ns.store(last_present_ns, std::memory_order_relaxed);
    g_measured_dt.store(dt, std::memory_order_relaxed);
    // Drop the pre-load timing baselines so the next report measures presents since the restore.
    g_timing_initialized = true;
    g_timing_next = Clock::now() + std::chrono::seconds(5);
    g_timing_prev_p = presents;
    g_timing_prev_b = block_vb;
    // Rebase the shared epoch to the current steady clock preserving the saved phase offset: the next guest VBlank
    // and present pace wait the remaining part of the frame instead of bursting or sleeping for the paused time.
    int64_t now = SteadyNs();
    int64_t epoch = now + offset;
    int64_t period = HzPeriod(TargetDisplayHz()).count();
    if (period <= 0) period = 20000000;
    uint64_t max_frame = std::max(guest_frame, present_frame);
    int64_t next_target = epoch + period * int64_t(max_frame + 1);
    // If the saved epoch was already behind (a clock that had not been waited on yet, or a mismatched frame count),
    // place the next frame one period ahead instead of letting the first wait return immediately in a burst. Also
    // clamp a far-future target so a load cannot sleep for many periods.
    if (next_target <= now || next_target - now > 2 * period) epoch = now - period * int64_t(max_frame);
    g_frame_epoch_ns.store(epoch, std::memory_order_release);
}

}  // namespace app
