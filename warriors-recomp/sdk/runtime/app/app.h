#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace input {
struct Pad;
}

// the host side: window, settings
namespace app {

enum class DisplayMode : uint32_t { Fullscreen, Borderless, Windowed };

// Present look selected for the final output pass (present_look setting).
enum class PresentLook : uint32_t { Off, Vivid, Filmic };

// present_look: "auto" follows the legacy `filmic` flag (filmic=true → Filmic, false → Vivid), so existing
// configs keep the look they had; "off" bypasses grade, glow, vignette and grain; "vivid"/"filmic" select
// that look directly. Anything else resolves like auto.
inline PresentLook ResolvePresentLook(const std::string& mode, bool filmic) {
    if (mode == "off") return PresentLook::Off;
    if (mode == "vivid") return PresentLook::Vivid;
    if (mode == "filmic") return PresentLook::Filmic;
    return filmic ? PresentLook::Filmic : PresentLook::Vivid;
}

inline const char* PresentLookName(PresentLook look) {
    switch (look) {
        case PresentLook::Off: return "off";
        case PresentLook::Vivid: return "vivid";
        case PresentLook::Filmic: return "filmic";
    }
    return "vivid";
}

// Lowercases and normalizes separators; true when mode names a supported present_look value.
inline bool NormalizePresentLook(std::string& mode) {
    std::string k;
    k.reserve(mode.size());
    for (char c : mode) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c == ' ' || c == '-') c = '_';
        k.push_back(c);
    }
    if (k == "auto" || k == "off" || k == "vivid" || k == "filmic") {
        mode = k;
        return true;
    }
    return false;
}

inline constexpr uint32_t kFpsCapRefresh = 1;  // fps_cap: the monitor's refresh rate

struct Settings {
    DisplayMode display_mode = DisplayMode::Borderless;
    uint32_t width = 0, height = 0;  // 0 is the desktop mode
    // Render height as a percentage of the output height (10–400). Every guest target is scaled by
    // output_height × render_percent/100 ÷ 480, so the guest 4:3 frame stays supersampled. When the config omits
    // render_percent and FSR is on, the upscale_quality preset picks it (77/67/59/50); render_percent_explicit
    // records whether the file set the key so Save() keeps an auto-derived value implicit and still following
    // upscale_quality after a reload.
    uint32_t render_percent = 100;
    bool render_percent_explicit = false;
    // fps_cap default follows the dump's guest rate (EUR PAL 50 Hz, USA NTSC 60 Hz; settings.cpp). Presenting a
    // title faster than its guest rate accelerates it (VBlank/logic) until sim is decoupled from present.
    // 0 = unlimited (also accelerates), kFpsCapRefresh = monitor Hz.
    uint32_t fps_cap = 50;
    bool vsync = true;
    // HD movies for the EUR dump from the user's own local USA dump/files (kernel/movie_hd.h): when a valid source
    // is found, the EUR guest's D:\bik_pal\<name>_pal.bik / <name>_w_pal.bik opens are served from the source's
    // bik\<name>_hd.bik (1280x720, refitted to the 16:9 picture area) with the disc's own movie as fallback. With no
    // source (and always on a USA dump, which plays its own bik\ movies natively) nothing changes. movie_hd=false
    // keeps the EUR disc's 640x480 movies.
    bool movie_hd = true;
    // Optional explicit HD source: a USA disc image (.iso) or a folder holding bik\<name>_hd.bik (also accepted:
    // <name>_hd.bik directly in the folder, or bik_pal\<name>_hd.bik). Relative paths are resolved beside the exe.
    // Empty = auto: <assets>\bik\<name>_hd.bik, <assets>\<name>_hd.bik, <assets>\bik_pal\<name>_hd.bik, then any
    // other ISO in assets\. Logs show only a redacted value ("<set>"); snapshots never store it.
    std::string movie_hd_source;
    // FSR 1.0 present upscaler: 0 off, 1 ultra_quality, 2 quality, 3 balanced, 4 performance.
    // Derived from upscaler + upscale_quality, or the legacy `fsr` key. When on, the present path runs RCAS using
    // `sharpness` over FSR1 EASU for pure upscale, else over a per-axis box (1x1 at 1:1 / mixed-axis) into the
    // viewport-sized intermediate; when off, present uses bilinear/per-axis box scaling only.
    uint32_t fsr = 0;
    // Present / upscaler keys (also written by the launcher).
    std::string upscaler = "off";            // off | fsr/fsr1 | dlss/xess (fall back to FSR 1.0 with a log)
    std::string upscale_quality = "quality";  // native/dlaa/off (FSR off) | ultra_quality | quality | balanced | performance
    std::string frame_generation = "off";    // off | fsr | dlss — host support TBD (parsed and logged only)
    std::string dlss_preset = "default";     // reserved: DLSS is not built into this host (parsed/saved only)
    // RCAS sharpness when FSR is on: 0–100 maps directly to RCAS stops (value/100). 0 = sharpest, 20 = AMD's
    // reference 0.2 stops, 100 = 1.0 stop (soft). Has no effect with upscaler = off.
    uint32_t sharpness = 20;
    // Reserved: F10 toggles perf_overlay and saves it, but this host draws no perf overlay window.
    uint32_t perf_overlay = 0;
    uint32_t perf_overlay_scale = 0;
    bool keyboard_controls = true;
    float mouse_sensitivity = 1.0f;  // mouse-look multiplier (0.1..5.0)
    bool pc_hints = true;            // on-screen PC control overlay (F4 toggles)
    float pc_overlay_seconds = 10.0f;  // startup overlay time before auto-hide (0 = stays on)
    bool invert_camera_y = false;
    bool vibration = true;
    uint32_t aniso = 0;              // 0 as the game asks
    bool custom_textures = true;     // images in textures\replacement\ beside the exe replace the game's
    bool dump_textures = false;      // each texture once into textures\dumps\ beside the exe
    uint32_t texture_dump_format = 0;  // 0 PNG, 1 DDS
    // VRAM budget for uploaded replacement pack images (MiB, default 1024, clamped 0..65536): pack images are
    // evicted least-recently-used above the budget and decoded/uploaded again when next drawn. 0 = unlimited.
    uint32_t texture_pack_budget_mb = 1024;
    // write textures\dumps\manifest.json (key, file, guest format, size, levels, flags, use count) with dumps
    bool texture_dump_manifest = true;
    std::string join_ip;                   // co-op: a host past the LAN the system link search also asks
    // Final output look (applied after scaling/FSR, before the ImGui overlay). "auto" follows the legacy `filmic`
    // flag below; "off" is a true passthrough of the scaled frame (no grade, glow, vignette or grain).
    std::string present_look = "auto";  // auto | off | vivid | filmic
    bool filmic = false;                // legacy selector used when present_look = "auto": true = filmic, false = vivid
    uint32_t filmic_strength = 50;      // filmic only, 0–100
    uint32_t filmic_grain = 0;          // filmic only, 0–100 (pixel-locked grain)
    uint32_t filmic_vignette = 35;      // filmic only, 0–100
    // Soft bloom from bright pixels only (not SoftLight). Opt-in; works with vivid and filmic (not with look off).
    bool scene_glow = false;
    uint32_t scene_glow_strength = 40;
    // Mixer rate conversion: linear (baseline) | hq (Hermite).
    std::string audio_resampler = "linear";
    // Persist D3DCompile blobs under shader_cache\ (visuals unchanged).
    bool pipeline_cache = true;
    // Guest Xbox VP already compile to HLSL on GPU; flag reserved / logged (false is ignored with a warning).
    bool gpu_skinning = true;
};

Settings& Get();
void Load();
void Save();
bool PcOverlayShown();     // includes the one-shot startup auto-hide
void TogglePcOverlay();    // F4: show/hide now and persist pc_hints
void LogSettings();  // every setting, as the settings file has them
void LogSystem();    // the machine and the settings, at a run's start
void ApplyDisplay();  // any thread
struct Mode {
    uint32_t width, height;
};
Mode Desktop();
Mode Output();
float RenderScale(uint32_t guest_height);
// the output is 3:2 or wider: the console reports a widescreen TV and the frame is shown 16:9, else 4:3 as on a 4:3 TV
bool Widescreen();
// Guest VBlank / game clock rate of the active dump's region: EUR is PAL-I at 50 Hz, USA is NTSC-M at 60 Hz.
// Faster clocks accelerate gameplay until sim is decoupled from present rate (see FrameTimeScale / roadmap).
uint32_t GuestRefreshHz();
inline uint32_t GuestVBlankUs() { return 1000000u / GuestRefreshHz(); }

// Display target Hz from settings (0 → uncapped / monitor; may exceed guest when dt hooks active).
uint32_t TargetDisplayHz();
// guest_hz / display_hz — 1 at the guest rate; <1 when presenting faster (fixed-step scale).
float FrameTimeScale();
// Last Swap period in seconds (0 until two presents); used to feed real dt when unlocked.
float MeasuredFrameDt();
// Shared frame epoch: VBlank + Pace phase-lock (both follow TargetDisplayHz).
std::chrono::steady_clock::time_point FrameEpoch();
void FrameClockWaitGuest();   // VerticalBlank thread: next blank (display-timed)
void NoteBlockUntilVBlank();  // stats: title waited on VB
void NotePresentedFrame();    // stats + measured dt
// M2 savestate: frame counters and the shared epoch phase. Restore rebases the epoch to the current steady clock
// using the saved offset so the next FrameClockWaitGuest/Pace waits normally instead of bursting or sleeping long.
struct ClockSnapshot {
    uint64_t guest_frame = 0, present_frame = 0, block_vb = 0, presents = 0, last_present_ns = 0;
    float measured_dt = 0.f;
    int64_t frame_epoch_offset_ns = 0;  // g_frame_epoch - steady_clock::now() at snapshot time
};
ClockSnapshot SnapshotClockState();
void RestoreClockState(const ClockSnapshot& state);
// Prefer Present(0)+Pace when monitor Hz does not divide evenly by the target (e.g. 50 on 164).
bool PresentUseVsync();
// Microseconds for one display frame (BlockUntil / raster); follows TargetDisplayHz.
uint32_t DisplayFrameUs();

std::filesystem::path ExeDir();
// the game in assets (game_files.cpp): its folder and this executable's xbe, from the extracted files or a disc
// image (.iso), which it mounts as D:; false after telling the player what is missing
// --region on the command line: given=false when absent; given=true with an empty or unknown value is an error.
struct RegionArg {
    bool given = false;
    std::string value;  // lower-cased argument
};
struct GameFiles {
    std::filesystem::path dir;
    std::vector<uint8_t> xbe;
    std::vector<std::filesystem::path> other_isos;  // readable disc images in assets other than the active dump
};
// Picks the dump in assets (extracted default.xbe first, then sorted disc images) and selects its region. A dump is
// accepted when its XBE SHA-1 is in GameInfo::regions, its certificate game region and title id match that entry and
// its sections hash to the entry's shared code digest (EUR and USA are the same program; only header and movies
// differ). With both dumps present the primary region (EUR, index 0) wins unless --region names one ("eur" / "usa");
// an unknown release keeps the "Start it anyway?" warning fallback using the primary region.
bool FindGame(GameFiles& game, const RegionArg& region = {});
// Region FindGame would pick, without logging, mounting or selecting it: the log file name depends on it.
int PeekRegion(const RegionArg& region = {});
// Chooses the movie HD source for this run (kernel/movie_hd.h) from the active region, Settings::movie_hd_source and
// the other disc images; call after Load() and before Boot.
void InitMovieHd(const GameFiles& game);
std::string Sha1(const std::vector<uint8_t>& data);  // lower case hex
// the recompiled code, <exe>.dll, built from the game in assets when missing or out of date (game_code.cpp) and
// loaded; false after telling the player why the game cannot start, or when they chose not to start it yet
bool PrepareGameCode(const GameFiles& game);
int Instance();  // --instance N on the command line, 0 without: a second copy on this PC for system link tests
void* Window();  // HWND
// boot splash: GameInfo::splash .bmp or .png beside the exe, up before the game window
bool OpenSplash();        // window thread, at launch; false without one, and the game window opens at once
void SplashFirstFrame();  // the game's first Swap: waits out the splash's minimum, then opens the game window
void CloseSplash();       // window thread
void OpenGameWindow(bool apply = true);  // any thread but the window thread's; returns once the window is up
// relaunched: the previous instance keeps its window up until this one has shown its first frames (handover.cpp)
bool StartHandover();   // window thread, at launch; true: the game window starts hidden
bool HandingOver();
void FinishHandover();  // any thread but the window thread's: opens the game window, lets the old instance go

// held around ImGui: the window thread's messages and the renderer's frame
std::recursive_mutex& UiLock();

// One accepted retail dump. EUR and USA ship the same program (identical XBE sections, Title ID 0x5454009B, entry
// 0x347897, XDK 5849); only the XBE header/certificate and the disc's movie folder differ, so one recompiled code
// image, hook set and config serve both. The XBE SHA-1 identifies the dump; the certificate game region, title id and
// section digest are cross-checked when it is selected (game_files.cpp). The profile then picks the console values
// the title runs under (PAL-I 50 Hz vs NTSC-M 60 Hz, AV/EEPROM regions) and keeps per-region runtime files apart.
struct Region {
    const char* id;                // "eur" | "usa": --region argument and logs
    const char* label;             // "EUR" | "USA": logs and messages
    const char* xbe_sha1;          // lower-case SHA-1 of the accepted default.xbe
    uint32_t cert_game_region;     // XBE certificate game region (0x4 rest of world, 0x1 North America)
    const char* code_sha1;         // SHA-1 over every section's raw bytes: the shared-code equivalence guard
    uint32_t title_id;             // XBE certificate title id the recompiled code was made for
    uint32_t guest_refresh_hz;     // guest VBlank / clock rate and default fps_cap: 50 PAL (EUR), 60 NTSC (USA)
    uint32_t av_standard;          // XC_FACTORY_AV_REGION: 0x00400300 PAL-I, 0x00400100 NTSC-M (each with component pack)
    uint32_t factory_game_region;  // XC_FACTORY_GAME_REGION: 4 Europe, 1 North America
    uint32_t dvd_region;           // XC_DVD_REGION: 2 Europe, 1 North America
    const wchar_t* settings;       // settings file beside the exe
    const wchar_t* hdd;            // save/profile folder beside the exe (--instance N above 1 appends N)
    const wchar_t* quick_slot;     // F5/F6 quick slot, relative to the exe dir
    const char* log;               // log file prefix in logs/
    const wchar_t* work;           // compiler/work subfolder for this region's local DLL build
};

// Dump regions (region.cpp). The primary region (index 0, EUR) is active until FindGame selects one; a runtime
// linked without the game's region table (tests, headless harness) sees a PAL 50 Hz default profile.
int RegionCount();
const Region& RegionAt(int index);
int FindRegionBySha1(const std::string& sha1);  // -1 when unknown; case-insensitive
int FindRegionById(const std::string& id);      // -1 when unknown; matches id or label, case-insensitive
int ActiveRegionIndex();
void SelectRegion(int index);                   // out of range selects the primary region (0)
void SetActiveDump(int region_index, std::string xbe_sha1);  // FindGame: region + SHA-1 of the XBE actually loaded
const Region& ActiveRegion();
std::string ActiveXbeSha1();                    // SHA-1 of the loaded dump (the region's own before FindGame)
// Selection policy shared by FindGame and PeekRegion: an accepted extracted default.xbe wins before any disc
// image; otherwise among disc images the lowest region index wins, then the first one in scan (sorted path) order.
// forced_region (index, -1 for none) accepts only that region. Returns the winning candidate index or -1.
struct RegionCandidate {
    int region = -1;        // accepted region index, -1 for another release
    bool extracted = false; // assets/default.xbe rather than a disc image
};
int ChooseRegionCandidate(const std::vector<RegionCandidate>& candidates, int forced_region);

// what the game repo defines once
struct Option {  // a setting in the settings file, flag or value
    const char* key;
    bool* flag;
    uint32_t* value;
};
struct GameInfo {
    const wchar_t* title;        // window and splash
    const wchar_t* short_title;  // message boxes
    const wchar_t* name;         // window classes, crash dumps, handover event
    const char* log;             // log prefix
    const char* settings;        // settings file beside the exe
    const wchar_t* splash;       // .bmp or .png beside the exe
    const wchar_t* missing;      // message when neither the game files nor a disc image are found
    std::vector<std::pair<const char*, const char*>> images;  // xbe file name, executable name
    std::vector<Region> regions;  // accepted dumps, primary (EUR) first; empty in partial test harnesses
    std::vector<Option> options;
    // the settings file's toml::table, for what options cannot hold
    void (*load)(const void* table);
    void (*save)(void* table);
    void (*init)();                // after the settings load, before the window and boot
    void (*loaded)();              // image in memory, before its entry runs
    void (*window)(void* hwnd);    // the game window is up, before boot
    // window thread, each message after ImGui's; true returns result instead of the host's handling
    bool (*message)(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
    void (*ui)(double fps);        // each frame inside the ImGui frame, UiLock held
    void (*pad)(int port, input::Pad& pad);  // a polled pad before the game gets it
    void (*rumble)(int port, uint16_t& left, uint16_t& right);
};
extern const GameInfo kGame;

// waits out the rest of the display frame (same epoch as the guest VBlank while locked to the guest rate)
void Pace();

}  // namespace app
