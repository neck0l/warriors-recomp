# Changelog

## v0.1.1 — 2026-12-18

PC keyboard and mouse release, built from source on top of Matt-code-d/TheWarriorsRecomp `ab1d106` (EUR).

### Input

- F1 toggles mouse capture. Menus start cursor-free; Esc or F1 releases the mouse.
- Menu mode: LMB confirms (A), RMB backs (B), wheel scrolls lists, arrows navigate, Enter starts/confirms, Space confirms, Backspace goes back.
- Gameplay mode: mouse look, WASD movement, LMB light attack (X), RMB target/lock-on/aim (RT), Space action (Y), E grab/throw (B), R or middle mouse heavy/charge (A), Shift sprint/let go (LT), F block, Q white, Z both triggers, C/V stick clicks, Enter pause, Tab back.
- Added `mouse_sensitivity` (0.1–5.0) and `pc_hints` to `settings.toml`.

### Overlay

- Bottom-right ImGui overlay shows the active mode, keycap chips for the current controls, and highlights held keys.
- Holding RMB switches the overlay header and border to gold `LOCK-ON / AIM`.
- F4 hides or shows the overlay and saves the setting.

### Packaging and verification

- Host `Warriors.exe` rebuilt from source with Clang 22.1.0-rc3, LLD 22.1.0, CMake, and Ninja.
- Host-only release archive added. It contains no `Warriors.dll`, no generated C++, and no game data; the first launch builds the DLL locally from the player's EUR XBE.
- Verified in the Coney Island tutorial: mouse menus, F1 capture, WASD movement, mouse look, LMB punch, RMB lock-on overlay and target marker, Esc release, F4 toggle, PAL 50 Hz pacing, DirectSound mixing, and clean shutdown. See [docs/BUILDING.md](docs/BUILDING.md#verification).
