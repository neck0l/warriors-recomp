# Build and verification notes

Build details and test results behind the **v0.1.4 alpha / experimental** release. It is a PC keyboard/mouse build of the MIT-licensed `warriors-recomp` source (upstream `Matt-code-d/TheWarriorsRecomp` at `ab1d106`, plus the local PC layer described in [PROVENANCE.md](PROVENANCE.md)). v0.1.4 adds the 3D-gameplay Esc pause-menu pulse and reserves Enter for menus.

## Clean build

**Environment used**

- Windows x64, Visual Studio Build Tools with MSVC 14.44.35207 and Windows SDK 10.0.26100
- CMake 4.4.4, Ninja
- Clang 22.1.0-rc3 and LLD 22.1.0 (matching upstream compiler bundle)
- LLVM 22.1.0-rc3 `clang/lib/Headers` placed in the compiler's resource directory

**Commands (equivalent to the clean build)**

```powershell
# From warriors-recomp/, with assets/default.xbe present for code generation
cmake -S . -B out\build_final\release -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_TOOLCHAIN_FILE=<toolchain-dir>\win64-clang.cmake `
  -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2 `
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DFETCHCONTENT_UPDATES_DISCONNECTED=ON
cmake --build out\build_final\release --target Warriors Warriors_code -j 16
```

`win64-clang.cmake` points CMake at `clang.exe` / `clang++.exe`, `lld-link.exe`, the `llvm-ar.bat` shim, and the standard-library line that adds `clang_rt.builtins-x86_64`. `FETCHCONTENT_FULLY_DISCONNECTED=ON` keeps a local rebuild from trying to git-update already-populated `_deps` sources. The normal route with Visual Studio's installed Clang component is still `warriors-recomp\build.bat`.

### Clang / LLD / CMake workarounds

The slim upstream compiler bundle ships `clang.exe` and `lld-link.exe` without `llvm-ar` or Clang's builtin headers. Three local fixes made the clean build succeed:

1. **`CMAKE_AR-NOTFOUND`.** CMake's Clang/Ninja static-library rule expects a GNU-style archiver. A small `llvm-ar.bat` shim accepts the usual `qc` / `rcs` flags and forwards to MSVC `lib.exe /nologo /OUT:<lib> <objects>`. `CMAKE_AR`, `CMAKE_C_COMPILER_AR`, and `CMAKE_CXX_COMPILER_AR` point at the shim.
2. **Missing `_mm_*` / standard builtin headers.** The bare compiler had no resource-dir headers, so Clang could not find headers such as `stddef.h` / `immintrin.h`. The matching LLVM 22.1.0-rc3 `clang/lib/Headers` set was placed under `<compiler>/lib/clang/22/include`. Do not mix header versions.
3. **Compiler runtime builtins.** Lowering of `wmemcmp` and similar helpers referenced `clang_rt.builtins-x86_64` symbols. The MSVC toolchain's `clang_rt.builtins-x86_64.lib` was added to the link through `CMAKE_C_STANDARD_LIBRARIES` and `CMAKE_CXX_STANDARD_LIBRARIES` (`-lclang_rt.builtins-x86_64`).

### Result

- Clean Ninja build after `clean` (629 built files removed): **494 of 494 steps, exit 0, 0 errors, 0 FAILED**.
- Compiler warnings: **77 warning lines**, all in bundled third-party sources: 72 in Dear ImGui (`_deps/imgui-src`) and 5 in SDL3 (`_deps/sdl3-src`). There were no warnings in the host, SDK runtime, PC layer, or generated game-code units.
- Code generation for the EUR `default.xbe`: title `5454009B`, entry `00347897`, kernel thunk `0040FB20`; 128 partitions, **27,262 mapped functions**, and **621 unimplemented-instruction trap sites**, all in library sections with none in `.text`.

| Module | Bytes | SHA-256 | Origin |
|---|---:|---|---|
| `Warriors.exe` | 5,451,264 | `0f44bd125a903ebb71dfd14eb74fd4a5c7ff191c60db8094d1ecf5652ed21306` | Host + PC layer, built from this tree |
| `Warriors.dll` (development build, not shipped) | 15,513,600 | `261ac7f0109d246be67184d49d9099666e27684d20527f6360218b3d849208f6` | Recompiled from the EUR XBE during the clean build |

The host release archive ships `Warriors.exe` and the compiler/toolchain only. It does not ship `Warriors.dll`; each player builds their own DLL locally from their own XBE.

## First-run build from the host-only layout

The host-only layout (host + compiler without `work/`, no `Warriors.dll`, no `hdd`, no `logs`) was validated from a clean folder on v0.1.1 with the read-only EUR ISO in `assets/`:

- `Game code: building Warriors.dll`; `compiling 129 files, 16 at a time`; DLL built in 19.0 s; D3D12 initialised at 20.957 s.
- `compiler/work/Warriors/` held 267 files (201.4 MB); `logs/compile.log` had 0 errors/warnings; `warriors.log` had 92 lines with 0 errors.
- The exact v0.1.1 zip re-extracted to a clean folder also built its DLL in 19.0 s, reached D3D12 with the overlay active, logged 0 errors, and exited 0.

The v0.1.4 host archive was re-extracted to a clean folder with no DLL and built its DLL locally in 18.36 s (267 files, 201.4 MB under `compiler/work/Warriors/`; `logs/compile.log` had 40 lines with 0 errors/warnings); the resulting archive run reached the title and tutorial with 0 error-like log lines. The v0.1.3 archive was not separately re-extracted for a first-start build check.

## Verification

### v0.1.4 clean-build and clean-archive smoke

Run on the final clean binaries (`Warriors.exe` `0f44bd12…`, `Warriors.dll` `261ac7f0…`) and on the clean extracted `Warriors-v0.1.4-host.zip` without a DLL, with `XBE_PC_TRACE=1` and `XBE_PROMPT_TRACE=1`:

- Clean build: 494 of 494 steps, 0 errors, 77 third-party warning lines; 27,262 mapped functions, 621 unimplemented-instruction traps, none in `.text`.
- Clean archive first run: `Warriors.dll` built locally in 18.36 s; 267 files (201.4 MB) under `compiler\work\Warriors\`; `logs\compile.log` 40 lines with 0 errors/warnings. The game reached the title prompt (`PRESS START` to `PRESS ENTER`), completed the fresh-profile flow, and entered the Coney Island tutorial.
- Enter in active 3D gameplay: no new Esc pulse/menu log, no `Enter -> A (menu confirm/OK)` trace, and no capture change.
- Esc in active 3D gameplay: logged `pc: Esc -> in-game menu (Start pulse, cursor free)`, released the cursor, and showed the pause menu (`Coney / New Blood`, `Objectives Stats Options`, `Controls Restart Resume Quit`, `[Enter] ok [Backspace] back`).
- Backspace in the pause menu: returned to gameplay and re-engaged automatic capture.
- Esc then Enter in the pause menu: Enter logged `Enter -> A (menu confirm/OK)` and returned to gameplay with automatic capture re-engaged; a second Enter in gameplay still produced no Esc pulse.
- Clean exit: window close logged `Exit (0)`; `warriors.log` had 1,333 lines and 0 error-like lines.
- Not exercised live in v0.1.4: Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame, full missions, minigames, long sessions, audio by ear.

### Earlier v0.1.3 clean-build smoke

Run on the final clean binaries (`Warriors.exe` `bf7db4f6…`, `Warriors.dll` `efa7dc0e…`) with `XBE_PC_TRACE=1` and `XBE_PROMPT_TRACE=1`:

- Boot/title: `PRESS START` rewrote to `PRESS ENTER`; Enter advanced the title, story, profile-manager, and profile-selection screens.
- Overlay auto-hidden at 10.502 s after the 10.0 s startup timer.
- Entered the Coney Island tutorial without moving the player. Tutorial prompt rewrote to `Use WASD to move. Move into the yellow marker.` at 73.061 s.
- Automatic capture engaged when the game entered focused 3D gameplay (`pc: auto-capture engaged`, `pc: mouse captured`). It released and re-engaged during load/camera transitions before settling in the tutorial.
- Synthetic focus loss (`WM_ACTIVATE` with `WA_INACTIVE`, then `WM_KILLFOCUS`) logged `pc: focus lost - mouse released, pending input cleared`. The process stayed focused for the test, so the game re-captured on the next poll. A real Alt+Tab foreground change was not exercised by this script.
- Esc logged `pc: Esc -> free cursor (auto-capture paused)` and released the cursor. No automatic recapture occurred while paused. F1 logged `pc: mouse captured` again.
- Window close logged `pc: mouse capture lost` and `Exit (0)`.
- Log: 952 lines, 0 error-like lines. The log is at `out\v013\test_run\logs\warriors.log` in the build workspace and is not committed.
- Not exercised live: Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame, full missions, long sessions, audio by ear.

### Earlier v0.1.2 release-candidate smoke

Run on the clean candidate binaries immediately before the v0.1.2 Enter/Backspace menu mapping change (`Warriors.exe` `598f032f…`, `Warriors.dll` `ef0d0471…`) with `XBE_PC_TRACE=1`, 1920x1200 display:

- Boot/title: `pc prompt: 'PRESS START' -> 'PRESS ENTER'` at 20.321 s.
- Overlay: first call at 0.344 s (`auto_hide=10.0s`); **auto-hidden once at 10.382 s** after 10.0 s; F4 logs `shown` → `hidden` → `shown` at 25.020 / 26.154 / 27.286 s; overlay stayed visible afterward.
- Tutorial prompt: `Use WASD to move. Move into the yellow marker.` logged at 46.041 s.
- F1: mouse captured at 47.883 s. 52 `pc raw input` events (`dx=600` ×24, `dx=-600` ×24) and 25 `pc look` conversions (`raw=600 → look=1.000, stick=32767`; `raw=-600 → look=-1.000, stick=-32767`). Camera image diff before→right **10.441**; WASD hold screenshot and move diff **10.272** with the `WASD` chip highlighted.
- LMB/RMB: `pc trace: LMB -> X light attack` at 53.920 s; `pc trace: RMB -> RT target/lock-on` at 54.660 s; RMB screenshot shows gold `LOCK-ON / AIM`.
- Esc released the mouse at 55.774 s; window closed via WM_CLOSE; process exit code 0.
- 919 log lines, **0 error-like lines**; PAL timing median 50.0 Hz (last five samples 50.0, 43.6, 50.2, 50.0, 50.2); DirectSound mix nonzero in 58 of 100 samples (max peak 0.1041). Log-level audio check only.

The v0.1.2 final rebuild after that smoke added the **Enter = OK / Backspace = Back** menu mapping and label changes (plus overlay chip wording). It compiled cleanly (492/492, 0 errors) but was not re-run in-game at the time.

### Screenshots in docs/media

The four gameplay captures come from the v0.1.2 candidate smoke run. `05-pc-controls.png` and `06-build-pipeline.png` are diagrams from v0.1.2. They were not regenerated for v0.1.3 or v0.1.4; the README captions note the automatic-capture and pause-menu changes.

- `01-title-and-menus.png`: title with overlay re-shown via F4; shows `PRESS ENTER`, `Enter Confirm / OK`, `Backspace Back`.
- `02-coney-island.png`: Coney Island tutorial, prompt `Use WASD to move. Move into the yellow marker.`, `WASD` highlighted.
- `03-lmb-attack.png`: player mid-punch at the tutorial marker.
- `04-rmb-lock-on.png`: RMB held; gold `LOCK-ON / AIM` overlay, RMB highlighted, target ring visible.

### Not verified

- Live Flash-use prompt display in the hurt or dealer state.
- Live E pickup, steal, and Flash-buy actions; unlabelled ground pickups through the `CfgPickupIsAction` fallback.
- Car-radio mouse assist (quarantined; not implemented).
- Full mission completion, all minigames, and multi-hour stability.
- Audio by ear.
- Gamepad input and the upstream WPF launcher (launcher not included).
- Non-English prompt rules were audited at the word-row level; live runs exercised English only.
- Legacy PS2 memory-card save copy and non-text/baked art were not rewritten.

## Prompt and input layer notes

- `warriors-recomp/src/game/pc_prompts.cpp` hooks the text parser (`[[hook]] at 0x000E2F05` -> `PcPromptTagGlyph`), text object draw/measure (`X86_FUNC(sub_000E3B50)`, `X86_FUNC(sub_000E3CD0)`), and front-end run draw/measure (`X86_FUNC(sub_00096660)`, `X86_FUNC(sub_000964A0)`).
- Rewritten strings are allocated in guest system memory at draw/measure time. Disc Lua chunks and localization tables stay read-only.
- Inventory: 503 Lua chunks scanned, 67 prompt-bearing chunks, 1,321 rows (1,099 tag rows, 222 word rows; 211 word rows rewritten, 10 legacy PS2 save-copy rows quarantined, 1 narrative false positive). Tag table at VA `0x45A610` (raw offset `0x44D590`).
- Flash-use fixes cover the TT_13 tutorial line and Flash pickup popup in English, Spanish, German, French, and Italian. The composed strings now name Right Arrow and remove the stale `<DL>` tag.
- Context E matches the live HUD action label (`Get Weapon`, `Swap Weapons`, `Steal`, `$20 For Flash`, and localized equivalents) with a 350 ms timeout, and overrides the `<ST>` action tag to `[E]` while active. The gate follows the prompt state, not a direct read of `player + 0x600`; unlabelled ground pickups through `CfgPickupIsAction` may still need Space.
- `warriors-recomp/src/common/pc_context.{h,cpp}` stores action-prompt and gameplay timestamps. `warriors-recomp/src/game/pc_context_hooks.cpp` wraps `sub_0016D8D0` (world update) and `sub_0003EEC0` (camera update, port 0). Focused 3D gameplay auto-captures in `input.cpp`; `WM_KILLFOCUS` / `WM_ACTIVATE(WA_INACTIVE)` release capture and clear pending look, wheel, and E state. Esc sets a manual-free latch; F1 toggles capture and clears or sets that latch.
- In `warriors-recomp/sdk/runtime/core/input.cpp`, Esc in active 3D gameplay frees the cursor, sets the manual-free latch, and queues a 120 ms one-shot Start pulse (`g_esc_menu_until`) that `MergeKeyboardMouse` adds to bit 4. `ClearPendingInput` clears the pulse. In active 3D gameplay, Enter no longer sets bit 4 or the edge-triggered A confirm, keeping pause-menu opening on Esc and menu confirmation on cursor-free menus/title prompts. Backspace remains B/back and Tab remains Back while captured.
- Car-radio mouse assist is not implemented. The active unscrew state hook was not pinned; WASD remains the only minigame input.

## Ghidra and symbol notes

- `warriors-recomp/config/game.toml` is the upstream recompiler configuration produced by `xbe_symbols` for this EUR XBE (XDK 5849). It holds addresses, section names, symbol names, and the local prompt hook entry — no game code or data.
- The SDK provides `sdk/tools/symbols/xbe2pe.py` to export a flat PE with the recompiled functions for Ghidra. Static-analysis work on this port used Ghidra 12.2 with an Xbox XBE loader and `xb_symbol_database` v4.0.166; that tooling is not vendored here.
- EUR hooks live in `warriors-recomp/src/game/`; the overlay is in `warriors-recomp/src/common/pc_overlay.cpp`; game metadata and the `.ui` hook are in `warriors-recomp/src/common/game_info.cpp`.

## Local cleanup and rollback

- Save/profile files live in `hdd/` beside `Warriors.exe`; logs live in `logs/`.
- Delete `Warriors.dll` and `compiler/work/` to force a local rebuild from the XBE.
- After the first launch, `compiler/` can be deleted to reclaim space; keep it if you want to rebuild the DLL later. Do not delete `Warriors.dll` after removing the compiler.
- Nothing is written to the registry or installed as a service. To remove the port, delete its folder.
