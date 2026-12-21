// the host side without a window: settings at their defaults, the run folder as the exe folder
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>

#include "app/app.h"

namespace app {

Settings& Get() {
    static Settings s;
    return s;
}
void Load() {}
void Save() {}
void ApplyDisplay() {}
Mode Desktop() { return {1280, 720}; }
Mode Output() { return Desktop(); }
float RenderScale(uint32_t) { return 1.0f; }
bool Widescreen() { return true; }

std::filesystem::path ExeDir() {
    static const std::filesystem::path dir = std::filesystem::current_path();
    return dir;
}
int Instance() {
    static const int n = [] {
        const char* e = std::getenv("INSTANCE");
        return e ? std::atoi(e) : 0;
    }();
    return n;
}
void* Window() { return nullptr; }

bool OpenSplash() { return false; }
void SplashFirstFrame() {}
void CloseSplash() {}
void OpenGameWindow(bool) {}
bool StartHandover() { return false; }
bool HandingOver() { return false; }
void FinishHandover() {}

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

void Pace() {}
// runtime/app/region.cpp is not part of the headless harness: PAL defaults stand in for the active region
const Region& ActiveRegion() {
    static const Region pal = {"eur",  "EUR",          "",   4, "", 0, 50, 0x00400300, 4, 2,
                               L"settings.toml", L"hdd", L"savestate/quick.wrs", "warriors", L"Warriors"};
    return pal;
}
uint32_t GuestRefreshHz() { return ActiveRegion().guest_refresh_hz; }
uint32_t TargetDisplayHz() { return GuestRefreshHz(); }
float FrameTimeScale() { return 1.f; }
float MeasuredFrameDt() { return 0.f; }
uint32_t DisplayFrameUs() { return GuestVBlankUs(); }
std::chrono::steady_clock::time_point FrameEpoch() { return std::chrono::steady_clock::now(); }
void FrameClockWaitGuest() {}
void NoteBlockUntilVBlank() {}
void NotePresentedFrame() {}
bool PresentUseVsync() { return false; }

}  // namespace app
