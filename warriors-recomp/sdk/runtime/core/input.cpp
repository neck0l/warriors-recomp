// Controllers through SDL; optional keyboard/mouse on port 0 (Win32).
// Mouse look matches the usual PC capture model: click to capture, relative deltas, hidden
// cursor — no SetCursorPos recenter (that left a frozen cursor in the middle of the window).
#include "core/input.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <utility>

#include <SDL3/SDL.h>

#include "app/app.h"
#include "common/pc_context.h"
#include "core/log.h"

namespace input {

namespace {

// recursive: ReleaseCapture/SetCapture can re-enter WndProc → HandleWindowMessage on this thread.
std::recursive_mutex g_lock;
bool g_sdl = false;
SDL_Gamepad* g_pads[4] = {};

// ---- mouse capture / look (port 0) ----
// PC layout: focused 3D gameplay captures the mouse automatically. F1 toggles capture; Esc or F1 frees
// the cursor and pauses auto-capture. In gameplay: mouse look, WASD, LMB = attack/X, RMB =
// target/lock-on/RT. With the cursor free: LMB = confirm/A, RMB = back/B, wheel = up/down.
std::atomic<bool> g_captured{false};
bool g_auto_captured = false;  // capture was engaged automatically by focused 3D gameplay
bool g_manual_free = false;    // Esc / F1 escape hatch: do not auto-recapture until F1/re-entering gameplay
bool g_e_down = false, g_e_context = false;  // E press latched as context Y action vs normal B grab/throw
bool g_enter_was_down = false;               // menu-confirm Enter edge state
bool g_raw_registered = false;
int g_acc_dx = 0, g_acc_dy = 0;
float g_look_x = 0.f, g_look_y = 0.f;
double g_last_frame = -1.0;
LARGE_INTEGER g_qpc_freq{};

std::atomic<uint64_t> g_wheel_up_until{0};
std::atomic<uint64_t> g_wheel_down_until{0};
std::atomic<uint64_t> g_esc_menu_until{0};  // one-shot Start pulse queued by Esc in 3D gameplay
bool g_trace = false;

constexpr float kMouseFullSpeed = 1500.f;  // px/s → full stick
constexpr float kMouseDeadzone = 0.15f;
constexpr float kMouseSmooth = 0.05f;

void AddPad(SDL_JoystickID id) {
    for (SDL_Gamepad* pad : g_pads)
        if (pad && SDL_GetGamepadID(pad) == id) return;
    SDL_Gamepad** slot = std::find(std::begin(g_pads), std::end(g_pads), nullptr);
    if (slot == std::end(g_pads)) return;
    *slot = SDL_OpenGamepad(id);
    const char* name = *slot ? SDL_GetGamepadName(*slot) : SDL_GetError();
    LOGI("input: controller %d %s: %s", int(slot - g_pads) + 1, *slot ? "plugged in" : "failed to open", name ? name : "");
}

void RemovePad(SDL_JoystickID id) {
    for (int i = 0; i < 4; i++) {
        if (!g_pads[i] || SDL_GetGamepadID(g_pads[i]) != id) continue;
        SDL_CloseGamepad(g_pads[i]);
        g_pads[i] = nullptr;
        LOGI("input: controller %d unplugged", i + 1);
    }
}

void UpdatePads() {
    static uint64_t last = 0;
    uint64_t now = SDL_GetTicks();
    if (!g_sdl || now == last) return;
    last = now;
    SDL_PumpEvents();
    SDL_Event e;
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1) {
        if (e.type == SDL_EVENT_GAMEPAD_ADDED) AddPad(e.gdevice.which);
        else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) RemovePad(e.gdevice.which);
    }
}

bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

int16_t AxisFromKeys(bool neg, bool pos) {
    if (neg == pos) return 0;
    return pos ? int16_t(32767) : int16_t(-32767);
}

void OrAnalog(uint8_t& dst, uint8_t v) {
    if (v > dst) dst = v;
}

double NowSeconds() {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / double(g_qpc_freq.QuadPart);
}

void HideCursorFully() {
    while (ShowCursor(FALSE) >= 0) {
    }
}

void ShowCursorFully() {
    while (ShowCursor(TRUE) < 0) {
    }
}

void ResetLook() {
    g_acc_dx = g_acc_dy = 0;
    g_look_x = g_look_y = 0.f;
    g_last_frame = -1.0;
}

void ClearWheel() {
    g_wheel_up_until.store(0, std::memory_order_relaxed);
    g_wheel_down_until.store(0, std::memory_order_relaxed);
}

void ClearPendingInput() {
    ResetLook();
    ClearWheel();
    g_esc_menu_until.store(0, std::memory_order_relaxed);
    g_e_down = false;
    g_e_context = false;
}

// Edge-triggered menu confirm: a press only confirms when Enter was not already down on the previous poll.
bool MenuEnterConfirm(bool enter_now, bool gameplay) {
    const bool enter = enter_now && !g_enter_was_down && !gameplay;
    g_enter_was_down = enter_now;
    return enter;
}

void EnsureRawInput(HWND hwnd) {
    if (g_raw_registered || !hwnd) return;
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;  // generic desktop
    rid.usUsage = 0x02;      // mouse
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = hwnd;
    if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
        g_raw_registered = true;
        LOGI("input: raw mouse registered");
    } else {
        LOGW("input: RegisterRawInputDevices failed (%lu)", GetLastError());
    }
}

void SetCaptured(HWND hwnd, bool on) {
    if (on == g_captured.load()) return;
    if (on) {
        if (!hwnd || !IsWindow(hwnd)) return;
        EnsureRawInput(hwnd);
        ClearPendingInput();
        g_captured.store(true);
        // Win32 may re-enter WndProc from these calls — lock is recursive on purpose.
        SetCapture(hwnd);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(hwnd, &tl);
        ClientToScreen(hwnd, &br);
        RECT clip{tl.x, tl.y, br.x, br.y};
        ClipCursor(&clip);
        HideCursorFully();
        SetCursor(nullptr);
        LOGR("pc: mouse captured - mouse look active (F1 or Esc frees cursor)");
    } else {
        g_captured.store(false);
        ClearPendingInput();
        ClipCursor(nullptr);
        if (GetCapture() == hwnd) ReleaseCapture();
        ShowCursorFully();
        LOGR("pc: mouse released - cursor free");
    }
}

void FocusLost(HWND hwnd) {
    const bool was = g_captured.load(std::memory_order_relaxed);
    SetCaptured(hwnd, false);
    g_auto_captured = false;
    ClearPendingInput();
    if (was) LOGR("pc: focus lost - mouse released, pending input cleared");
}

void UpdateAutoCapture(HWND hwnd) {
    if (!app::Get().keyboard_controls) return;
    if (!hwnd || !IsWindow(hwnd)) return;
    const bool focused = GetForegroundWindow() == hwnd && !IsIconic(hwnd);
    if (!focused) {
        if (g_captured.load(std::memory_order_relaxed)) SetCaptured(hwnd, false);
        g_auto_captured = false;
        return;
    }
    const bool gameplay = pcx::In3DGameplay();
    if (!gameplay) {
        if (g_captured.load(std::memory_order_relaxed) && g_auto_captured) {
            SetCaptured(hwnd, false);
            LOGR("pc: auto-capture released (left focused 3D gameplay)");
        }
        g_auto_captured = false;
        g_manual_free = false;  // re-arm when gameplay starts again
        return;
    }
    if (!g_captured.load(std::memory_order_relaxed) && !g_manual_free) {
        SetCaptured(hwnd, true);
        if (g_captured.load(std::memory_order_relaxed)) {
            g_auto_captured = true;
            LOGR("pc: auto-capture engaged (focused 3D gameplay)");
        }
    }
}

int16_t StickFromLook(float v) {
    float a = std::fabs(v);
    if (a < 0.01f) return 0;
    a = kMouseDeadzone + a * (1.f - kMouseDeadzone);
    if (a > 1.f) a = 1.f;
    return int16_t(std::lrint((v < 0.f ? -a : a) * 32767.f));
}

void UpdateMouseLook(int16_t& rx, int16_t& ry) {
    if (!g_captured) {
        rx = ry = 0;
        return;
    }
    double now = NowSeconds();
    double dt = g_last_frame < 0 ? 1.0 / 60.0 : now - g_last_frame;
    g_last_frame = now;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.1) dt = 0.1;

    int dx = g_acc_dx, dy = g_acc_dy;
    g_acc_dx = g_acc_dy = 0;

    const float sens = app::Get().mouse_sensitivity;
    float inv = app::Get().invert_camera_y ? -1.f : 1.f;
    // Screen y down → stick up is negative dy in WR (they negate dy).
    float tx = float(double(dx) / dt / kMouseFullSpeed) * sens;
    float ty = float(double(-dy) / dt / kMouseFullSpeed) * sens * inv;
    float alpha = kMouseSmooth > 0.f ? 1.f - std::exp(float(-dt / kMouseSmooth)) : 1.f;
    g_look_x = std::clamp(g_look_x + (tx - g_look_x) * alpha, -1.f, 1.f);
    g_look_y = std::clamp(g_look_y + (ty - g_look_y) * alpha, -1.f, 1.f);
    rx = StickFromLook(g_look_x);
    ry = StickFromLook(g_look_y);
    if (g_trace && (dx || dy)) {
        static int logged = 0;
        if (logged < 160) {
            logged++;
            LOGR("pc look: raw=(%d,%d) look=(%.3f,%.3f) stick=(%d,%d) sens=%.2f", dx, dy, g_look_x, g_look_y, rx, ry,
                 sens);
        }
    }
}

void MergeKeyboardMouse(int port, Pad& p) {
    if (port != 0 || !app::Get().keyboard_controls) return;

    HWND hwnd = static_cast<HWND>(app::Window());
    if (!hwnd || !IsWindow(hwnd)) return;

    // Keep port 0 connected even when unfocused: alt-tabbing should not look like a controller unplug.
    p.connected = true;
    if (GetForegroundWindow() != hwnd) return;

    const bool captured = g_captured.load(std::memory_order_relaxed);
    const uint64_t now = GetTickCount64();
    const bool wheel_up = now < g_wheel_up_until.load(std::memory_order_relaxed);
    const bool wheel_down = now < g_wheel_down_until.load(std::memory_order_relaxed);
    const bool esc_menu = now < g_esc_menu_until.load(std::memory_order_relaxed);
    const bool gameplay = pcx::In3DGameplay();

    // D-pad / Start / Back are common to menus and gameplay. In active 3D gameplay Esc owns
    // opening the pause/objectives/options menu; Enter must not send Start or menu A there.
    if (KeyDown(VK_UP) || wheel_up) p.buttons |= 1u << 0;
    if (KeyDown(VK_DOWN) || wheel_down) p.buttons |= 1u << 1;
    if (KeyDown(VK_LEFT)) p.buttons |= 1u << 2;
    if (KeyDown(VK_RIGHT)) p.buttons |= 1u << 3;
    if ((KeyDown(VK_RETURN) && !gameplay) || esc_menu) p.buttons |= 1u << 4;
    if (captured && (KeyDown(VK_BACK) || KeyDown(VK_TAB))) p.buttons |= 1u << 5;

    const bool enter_raw = KeyDown(VK_RETURN);
    if (!captured) {
        // Cursor/menu mode: Enter/Space/LMB confirm (A), Backspace/RMB/Shift back (B), wheel scrolls.
        // Enter keeps its Start bit above for title/Start prompts. Its A confirm is edge-triggered so
        // holding Enter on the title cannot auto-confirm the next menu.
        const bool enter_now = enter_raw;
        const bool enter = MenuEnterConfirm(enter_now, gameplay);
        const bool space = KeyDown(VK_SPACE);
        const bool lmb = KeyDown(VK_LBUTTON);
        const bool backspace = KeyDown(VK_BACK);
        const bool rmb = KeyDown(VK_RBUTTON);
        const bool shift = KeyDown(VK_LSHIFT) || KeyDown(VK_RSHIFT);
        if (enter || space || lmb) OrAnalog(p.analog[0], 0xFF);
        if (backspace || rmb || shift) OrAnalog(p.analog[1], 0xFF);
        if (g_trace) {
            static bool last_a = false, last_b = false, last_u = false, last_d = false;
            const bool a_down = enter || space || lmb;
            const bool b_down = backspace || rmb || shift;
            if (a_down && !last_a) {
                if (enter) LOGR("pc trace: Enter -> A (menu confirm/OK)");
                else if (space) LOGR("pc trace: Space -> A (menu confirm)");
                else LOGR("pc trace: LMB -> A (menu click)");
            }
            if (b_down && !last_b) {
                if (backspace) LOGR("pc trace: Backspace -> B (menu back)");
                else if (rmb) LOGR("pc trace: RMB -> B (menu click back)");
                else LOGR("pc trace: Shift -> B (menu back)");
            }
            if (wheel_up && !last_u) LOGR("pc trace: wheel up -> D-pad up");
            if (wheel_down && !last_d) LOGR("pc trace: wheel down -> D-pad down");
            last_a = a_down;
            last_b = b_down;
            last_u = wheel_up;
            last_d = wheel_down;
        }
        return;
    }
    g_enter_was_down = enter_raw;  // keep edge state in sync while captured

    // Captured gameplay: WASD move, mouse look, LMB attack, RMB target/lock-on.
    int16_t kx = AxisFromKeys(KeyDown('A'), KeyDown('D'));
    int16_t ky = AxisFromKeys(KeyDown('S'), KeyDown('W'));
    if (std::abs(kx) > std::abs(p.lx)) p.lx = kx;
    if (std::abs(ky) > std::abs(p.ly)) p.ly = ky;

    const bool lmb = KeyDown(VK_LBUTTON), rmb = KeyDown(VK_RBUTTON), mmb = KeyDown(VK_MBUTTON);
    if (lmb) OrAnalog(p.analog[2], 0xFF);                                        // X: light attack
    if (rmb) OrAnalog(p.analog[7], 0xFF);                                        // RT: target / lock-on / aim
    if (mmb || KeyDown('R')) OrAnalog(p.analog[0], 0xFF);                        // A: heavy attack / charge
    // E is Y only while the live HUD action prompt is Get Weapon / Swap Weapons / Steal /
    // $20 For Flash. Latch the choice for the whole press so it cannot flip mid-hold.
    const bool e_down = KeyDown('E');
    if (e_down && !g_e_down) g_e_context = pcx::EActionContextActive();
    if (!e_down) g_e_context = false;
    g_e_down = e_down;
    const bool e_as_action = e_down && g_e_context;
    if (KeyDown(VK_SPACE) || e_as_action) OrAnalog(p.analog[3], 0xFF);           // Y: action (Space always)
    if (e_down && !e_as_action) OrAnalog(p.analog[1], 0xFF);                     // B: grab / throw
    if (KeyDown('F')) OrAnalog(p.analog[4], 0xFF);                               // Black: block
    if (KeyDown('Q')) OrAnalog(p.analog[5], 0xFF);                               // White
    if (KeyDown(VK_LSHIFT) || KeyDown(VK_RSHIFT) || KeyDown('Z')) OrAnalog(p.analog[6], 0xFF);  // LT: sprint / let go
    if (KeyDown('Z')) OrAnalog(p.analog[7], 0xFF);                               // Z: both triggers (rage)
    if (KeyDown('C')) p.buttons |= 1u << 6;                                      // left stick click: gang commands
    if (KeyDown('V')) p.buttons |= 1u << 7;                                      // right stick click
    if (KeyDown(VK_TAB)) p.buttons |= 1u << 5;                                   // Back

    if (g_trace) {
        static bool last_l = false, last_r = false, last_space = false, last_e = false;
        auto edge = [](const char* what, bool now_down, bool& prev) {
            if (now_down && !prev) LOGR("pc trace: %s", what);
            prev = now_down;
        };
        edge("LMB -> X light attack", lmb, last_l);
        edge("RMB -> RT target/lock-on", rmb, last_r);
        edge("Space -> Y action", KeyDown(VK_SPACE), last_space);
        if (e_down && !last_e)
            LOGR("pc trace: E -> %s", e_as_action ? "Y context action (pickup/steal/buy)" : "B grab/throw");
        last_e = e_down;
    }

    int16_t mx = 0, my = 0;
    UpdateMouseLook(mx, my);
    if (std::abs(mx) > std::abs(p.rx)) p.rx = mx;
    if (std::abs(my) > std::abs(p.ry)) p.ry = my;
}

}  // namespace

void Init() {
    QueryPerformanceFrequency(&g_qpc_freq);
    if (g_sdl) return;
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        LOGE("input: SDL failed to start, no controllers: %s", SDL_GetError());
        return;
    }
    int v = SDL_GetVersion();
    LOGI("input: SDL %d.%d.%d", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
    std::lock_guard lock(g_lock);
    g_sdl = true;
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; i++) AddPad(ids[i]);
        SDL_free(ids);
    }
    g_trace = std::getenv("XBE_PC_TRACE") != nullptr;
    LOGI("input: keyboard+mouse on (PC layout: WASD move, mouse look, LMB attack, RMB target/lock-on; F1/Esc free cursor, F4 hints)");
}

bool MouseCaptured() { return g_captured.load(std::memory_order_relaxed); }

void OnStateLoaded() {
    std::lock_guard lock(g_lock);
    ClearPendingInput();
    // Sync the edge to the physical key: if Enter is still held across the load it cannot fire a stale confirm;
    // after it is released a fresh press confirms normally. Capture/manual-free state is intentionally untouched.
    g_enter_was_down = KeyDown(VK_RETURN);
}

void ClearPendingInputForLoad() { OnStateLoaded(); }

bool HandleWindowMessage(void* hwnd_v, unsigned msg, std::uintptr_t wp, std::intptr_t lp) {
    if (!app::Get().keyboard_controls) return false;
    HWND hwnd = static_cast<HWND>(hwnd_v);
    std::lock_guard lock(g_lock);

    switch (msg) {
        case WM_SETCURSOR:
            if (g_captured.load() && LOWORD(lp) == HTCLIENT) {
                SetCursor(nullptr);
                return true;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) FocusLost(hwnd);
            break;

        case WM_KILLFOCUS:
            FocusLost(hwnd);
            break;

        case WM_CAPTURECHANGED:
            // Capture stolen (or our own ReleaseCapture): clear look state without calling
            // ReleaseCapture again (that would recurse forever / deadlock on a non-recursive mutex).
            if (g_captured.load() && reinterpret_cast<HWND>(lp) != hwnd) {
                g_captured.store(false);
                ClearPendingInput();
                g_auto_captured = false;
                ClipCursor(nullptr);
                ShowCursorFully();
                LOGR("pc: mouse capture lost");
            }
            break;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            // When captured these clicks are gameplay (LMB attack / RMB target / MMB heavy) and are
            // polled with GetAsyncKeyState; when the cursor is free they reach polling as menu A/B.
            return g_captured.load();

        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (delta) {
                const uint64_t until = GetTickCount64() + 160;
                if (delta > 0) g_wheel_up_until.store(until);
                else g_wheel_down_until.store(until);
            }
            return g_captured.load();  // menus read the wheel as D-pad up/down
        }

        case WM_KEYDOWN:
            if (wp == VK_F1 && (lp & (1 << 30)) == 0) {
                if (g_captured.load()) {
                    SetCaptured(hwnd, false);
                    g_auto_captured = false;
                    g_manual_free = true;
                    LOGR("pc: F1 -> free cursor (auto-capture paused)");
                } else {
                    SetCaptured(hwnd, true);
                    g_manual_free = false;
                    g_auto_captured = g_captured.load() && pcx::In3DGameplay();
                }
                return true;
            }
            if (wp == VK_F4 && (lp & (1 << 30)) == 0) {
                app::TogglePcOverlay();
                LOGR("pc overlay: F4 -> %s", app::PcOverlayShown() ? "shown" : "hidden");
                return true;
            }
            // Esc in active 3D gameplay frees the cursor and pulses Start once to open the in-game
            // pause/objectives/options menu. Outside gameplay it only frees a captured cursor.
            if (wp == VK_ESCAPE) {
                if ((lp & (1 << 30)) == 0) {
                    const bool was_captured = g_captured.load();
                    const bool gameplay = pcx::In3DGameplay();
                    if (was_captured) {
                        SetCaptured(hwnd, false);
                        g_auto_captured = false;
                        g_manual_free = true;
                    }
                    if (gameplay) {
                        g_auto_captured = false;
                        g_manual_free = true;
                        g_esc_menu_until.store(GetTickCount64() + 120, std::memory_order_relaxed);
                        LOGR("pc: Esc -> in-game menu (Start pulse, cursor free)");
                    } else if (was_captured) {
                        LOGR("pc: Esc -> free cursor (auto-capture paused)");
                    }
                }
                return true;
            }
            break;

        case WM_INPUT: {
            if (!g_captured.load()) break;
            UINT size = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
            if (!size || size > 256) break;
            alignas(RAWINPUT) uint8_t buf[256];
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) ==
                UINT(-1))
                break;
            auto* raw = reinterpret_cast<RAWINPUT*>(buf);
            if (raw->header.dwType != RIM_TYPEMOUSE) break;
            const RAWMOUSE& m = raw->data.mouse;
            if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                g_acc_dx += m.lLastX;
                g_acc_dy += m.lLastY;
                if (g_trace) {
                    static int logged = 0;
                    if (logged < 160) {
                        logged++;
                        LOGR("pc raw input: dx=%d dy=%d", int(m.lLastX), int(m.lLastY));
                    }
                }
            }
            return false;  // still let DefWindowProc clean up
        }
    }
    return false;
}

Pad Poll(int port) {
    Pad p;
    {
        std::lock_guard lock(g_lock);
        UpdatePads();
        if (port == 0) UpdateAutoCapture(static_cast<HWND>(app::Window()));
        if (SDL_Gamepad* pad = port >= 0 && port < 4 ? g_pads[port] : nullptr) {
            p.connected = true;
            constexpr SDL_GamepadButton kButtons[] = {
                SDL_GAMEPAD_BUTTON_DPAD_UP,   SDL_GAMEPAD_BUTTON_DPAD_DOWN,  SDL_GAMEPAD_BUTTON_DPAD_LEFT,
                SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_START,     SDL_GAMEPAD_BUTTON_BACK,
                SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
            for (int i = 0; i < 8; i++) p.buttons |= uint16_t(SDL_GetGamepadButton(pad, kButtons[i]) << i);
            constexpr SDL_GamepadButton kAnalog[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
                                                     SDL_GAMEPAD_BUTTON_WEST,  SDL_GAMEPAD_BUTTON_NORTH,
                                                     SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER};
            for (int i = 0; i < 6; i++) p.analog[i] = SDL_GetGamepadButton(pad, kAnalog[i]) ? 0xFF : 0;
            auto axis = [&](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(pad, a)); };
            p.analog[6] = uint8_t(std::max(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), 0) >> 7);
            p.analog[7] = uint8_t(std::max(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), 0) >> 7);
            p.lx = int16_t(axis(SDL_GAMEPAD_AXIS_LEFTX));
            p.ly = int16_t(-1 - axis(SDL_GAMEPAD_AXIS_LEFTY));
            p.rx = int16_t(axis(SDL_GAMEPAD_AXIS_RIGHTX));
            p.ry = int16_t(-1 - axis(SDL_GAMEPAD_AXIS_RIGHTY));
        }
        MergeKeyboardMouse(port, p);
    }
    if (app::kGame.pad) app::kGame.pad(port, p);
    return p;
}

uint16_t HeldOnAnyController() {
    constexpr std::pair<SDL_GamepadButton, uint16_t> kFaceButtons[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000}, {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
        {SDL_GAMEPAD_BUTTON_WEST, 0x4000},  {SDL_GAMEPAD_BUTTON_NORTH, 0x8000}};
    std::lock_guard lock(g_lock);
    UpdatePads();
    uint16_t held = 0;
    for (SDL_Gamepad* pad : g_pads)
        for (auto [button, mask] : kFaceButtons)
            if (pad && SDL_GetGamepadButton(pad, button)) held |= mask;
    if (app::Get().keyboard_controls) {
        if (KeyDown(VK_SPACE)) held |= 0x1000;
        if (KeyDown(VK_LSHIFT) || KeyDown(VK_RSHIFT)) held |= 0x2000;
        if (KeyDown('E')) held |= 0x4000;
        if (KeyDown('F') || KeyDown('R')) held |= 0x8000;
    }
    return held;
}

void Rumble(int port, uint16_t left, uint16_t right) {
    if (app::kGame.rumble) app::kGame.rumble(port, left, right);
    if (!app::Get().vibration) return;
    std::lock_guard lock(g_lock);
    if (port >= 0 && port < 4 && g_pads[port]) SDL_RumbleGamepad(g_pads[port], left, right, 0);
}

}  // namespace input
