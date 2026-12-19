# Changelog

## v0.1.4 — 2026-12-19 (alpha / experimental)

Pause-menu input fix on top of v0.1.3. Treat this release as alpha/experimental: visual and audio quirks and unfinished edge cases remain.

- **Esc opens the in-game menu in 3D gameplay:** in active 3D gameplay (`pcx::In3DGameplay()`), a non-repeat `WM_KEYDOWN` for `VK_ESCAPE` releases mouse capture, sets the manual-free latch, and queues a one-shot 120 ms Start pulse (`g_esc_menu_until`). `MergeKeyboardMouse` ORs bit 4 (Start) while that pulse is live, so the title opens its pause/objectives/options menu without a gamepad Start press. Outside active 3D gameplay, Esc only frees a captured cursor, as before. `ClearPendingInput` clears the pulse on focus loss and capture transitions.
- **Enter is reserved for menus and the title prompt:** in active 3D gameplay, `VK_RETURN` no longer sets the Start bit and no longer emits the edge-triggered A confirm; both remain active in cursor-free menus and outside gameplay. This prevents Enter from opening the pause menu or confirming Resume or other entries during captured gameplay, while keeping Enter confirm/OK and title `PRESS ENTER` behavior unchanged. Backspace continues to send B/back; Tab continues to send Back while captured.
- **Clean build:** 494 of 494 steps, 0 errors. 77 compiler warning lines, all in bundled Dear ImGui (72) and SDL3 (5). 27,262 mapped functions, 621 unimplemented-instruction traps, none in `.text`.
- **Verification (clean extracted host archive, no DLL):** the local first-run `Warriors.dll` build took 18.36 s and produced 267 files (201.4 MB) under `compiler\work\Warriors\` with 0 compile-log errors. The scripted run reached the title prompt, created a fresh profile, and reached the Coney Island tutorial. Enter in active 3D gameplay produced no Esc/menu log and no `Enter -> A` trace; Esc opened the pause menu with the cursor freed; Backspace returned to gameplay and re-engaged automatic capture; Esc followed by Enter confirmed in the pause menu and returned to gameplay; a second Enter in gameplay still did not open the menu. Log: 1,333 lines, 0 error-like lines; clean `Exit (0)`.
- **Final modules:** `Warriors.exe` 5,451,264 bytes SHA-256 `0f44bd125a903ebb71dfd14eb74fd4a5c7ff191c60db8094d1ecf5652ed21306`; `Warriors.dll` (clean development build, not shipped) 15,513,600 bytes SHA-256 `261ac7f0109d246be67184d49d9099666e27684d20527f6360218b3d849208f6`. Archive checksum: `SHA256SUMS.txt` on the v0.1.4 release page.

## v0.1.3 — 2026-12-18 (alpha / experimental)

PC input and prompt changes on top of v0.1.2. Treat this release as alpha/experimental: visual and audio quirks and unfinished edge cases remain.

- **Flash-use prompts:** rewrote the composed Flash-use strings in English, Spanish, German, French, and Italian so they name Right Arrow (`VK_RIGHT`). Removed the stale `<DL>` left tag that produced the contradictory `Press Right Arrow ([Left])` wording. A fallback maps any remaining `<DL>` in a Flash-use sentence to `<DR>`.
- **Context E:** while the live HUD action prompt is `Get Weapon`, `Swap Weapons`, `Steal`, or `$20 For Flash` (or a localized equivalent), `E` sends Y for that press and the HUD action tag renders `[E]`. Outside those prompts `E` stays B (grab/throw). `Space` remains Y in all contexts. Static pickup/steal tutorial lines now use `[E]`; the overlay E chip changes label while the context is active.
  - The gate follows the live HUD action prompt, not a direct read of `player + 0x600`. Unlabelled ground pickups handled only by the `CfgPickupIsAction` fallback may still require Space.
- **Automatic focus capture:** the mouse is captured automatically in focused 3D gameplay. `WM_KILLFOCUS` and `WM_ACTIVATE(WA_INACTIVE)` release capture and clear pending look, wheel, and E state. Leaving 3D gameplay releases automatic capture. `Esc` frees the cursor and pauses automatic capture; `F1` toggles capture and recaptures. `Enter` confirm, `Backspace` back, and F4 overlay auto-hide remain unchanged.
- **Car-radio mouse assist:** quarantined. The active unscrew state was not cleanly identified, so no mouse-rotation assist is included. Existing WASD input is unchanged.
- **Clean build:** 494 of 494 steps, 0 errors. 77 compiler warning lines, all in bundled Dear ImGui (72) and SDL3 (5). 27,262 mapped functions, 621 unimplemented-instruction traps, none in `.text`.
- **Smoke test:** scripted boot, menu flow, and tutorial on the final binaries. Overlay auto-hid at 10.5 s; automatic capture engaged on entering 3D gameplay; synthetic focus-loss messages released capture and cleared pending input; Esc freed the cursor and paused auto-capture; F1 recaptured; exit 0. Log: 952 lines, 0 error-like lines. Live Flash prompt display, E pickup/steal/Flash-buy actions, and the car-radio minigame were not reached.
- **Final modules:** `Warriors.exe` 5,451,264 bytes SHA-256 `bf7db4f657e76b036196584b13146461ecc42cef635166c0d716da3f590c5cbc`; `Warriors.dll` 15,513,600 bytes SHA-256 `efa7dc0ec98f118b3d903ea35d295c76d3112f52842428d4597f30ee4e5b5f9f`.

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
