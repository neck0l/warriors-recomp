# Changelog

## v0.1.2 — 2026-12-18 (alpha / experimental)

PC prompt and HUD localization pass on top of v0.1.1, plus menu and overlay UX fixes. Treat this release as alpha/experimental: visual/audio quirks and unfinished edge cases remain.

- Added `src/game/pc_prompts.cpp`: rewrites gamepad wording in game text at draw/measure time and maps button tags/menu glyphs to the verified PC keys (`[LMB]`, `[RMB]`, `[WASD]`, `[R]`, `[E]`, `[Space]`, `[Shift]`, `[Q]`, `[C]`, `[V]`, arrows, `[Enter]`, `[Backspace]`); Lua/localization data on disc stays untouched.
- Updated tutorial hints, trigger/stick wording, controller-disconnect/no-input messages, and direct START labels across the English, German, Spanish, French, and Italian string packs.
- **Menu prompts:** cursor-free menus now show `Enter` for OK and `Backspace` for back (`[Enter] ok` / `[Backspace] back`). Enter confirms as a one-frame A edge and keeps its Start bit for title/Start prompts; Backspace maps to B/back and Back while captured. Mouse clicks still work where the game accepts them.
- **Overlay auto-hide:** the PC overlay appears for 10 seconds at startup (`pc_overlay_seconds = 10.0`, configurable; `0` keeps it on), then hides cleanly. F4 shows/hides it at any time.
- Overlay shows the full gameplay mapping (Q White, Z Rage, C Commands, V Camera Centre); first-run progress labels read `Start (Enter)`, `Exit (Esc)`, and `Delete compiler files, … MB (Space)`.
- Added `XBE_PC_TRACE` raw-input/look logging (`pc raw input`, `pc look`).
- Clean build: 492 steps, 0 errors, 77 third-party warning lines only (Dear ImGui 72, SDL3 5); 27,262 mapped functions, 621 unimplemented-instruction traps, 0 in `.text`.
- Smoke-checked release candidate (immediately before the final Enter/Backspace menu mapping): boot, `PRESS ENTER`, overlay auto-hide at 10.382 s, F4 toggles, tutorial prompt rewrite, F1 raw mouse-look, WASD, LMB/RMB, Esc release, clean exit. The final binaries below add the Enter/Backspace menu mapping and were compiled cleanly, but were not re-run in-game afterward (manual check pending).
- Final modules: `Warriors.exe` 5,436,928 bytes SHA-256 `9662189689c75434a91223b41f8019085b1bae30aaaaf39e284c4245f27835cd`; `Warriors.dll` 15,513,088 bytes SHA-256 `94ec276e02a8ba7df9b9d53349db0e1ad1d04dbfc3380999efa679edf5510da7`.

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
