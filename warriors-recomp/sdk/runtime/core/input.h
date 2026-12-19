#pragma once
#include <cstdint>

namespace input {

// the console controller's report, analog buttons are 0-255
struct Pad {
    bool connected = false;
    uint16_t buttons = 0;  // dpad up/down/left/right, start, back, left thumb, right thumb
    uint8_t analog[8] = {};  // A B X Y black white left trigger right trigger
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

void Init();  // window thread, before boot; the game code window starts it earlier
uint16_t HeldOnAnyController();  // face buttons as XINPUT_GAMEPAD_A/B/X/Y masks, GameInfo::pad left out
// the controller on that port, then GameInfo::pad
Pad Poll(int port);
void Rumble(int port, uint16_t left, uint16_t right);

// F1 toggles mouse-look capture; Escape or focus loss releases it.
// Returns true when the message was consumed (do not pass it to the game / DefWindowProc).
bool HandleWindowMessage(void* hwnd, unsigned msg, std::uintptr_t wp, std::intptr_t lp);

bool MouseCaptured();

// Savestate load: clear pending look/wheel/E/Esc pulses and sync the menu-confirm edge to the physical Enter key so
// a held Enter cannot fire a stale menu confirm after the load. Capture state (F1/Esc auto-capture) is left intact.
void OnStateLoaded();
void ClearPendingInputForLoad();  // alias for OnStateLoaded

}  // namespace input
