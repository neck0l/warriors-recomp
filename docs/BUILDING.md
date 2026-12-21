# Build and verification notes

Build details and test results behind the **v0.3.0 alpha / experimental** release. It is a PC keyboard/mouse build of the MIT-licensed `warriors-recomp` source (upstream `Matt-code-d/TheWarriorsRecomp` at `ab1d106`, plus the local PC layer described in [PROVENANCE.md](PROVENANCE.md)). v0.3.0 adds **graphics present-chain quick wins** — the FSR 1.0 EASU + RCAS path with `sharpness`, selectable `present_look` modes, and per-axis box downscaling — on top of v0.2.0's **Quick Save / Quick Load (F5 / F6)**, v0.1.4's 3D-gameplay Esc pause-menu pulse, and Enter-reserved menus.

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

### Result (v0.3.0 clean build)

- Clean Ninja build after a fresh configure in a temp tree from the merged release source archive (populated `_deps` source dirs, `FETCHCONTENT_FULLY_DISCONNECTED=ON`): **502 of 502 build edges, exit 0, 0 errors, 0 FAILED**.
- Compiler warnings: **79 warning lines** — 72 in bundled Dear ImGui (`_deps/imgui-src`), 5 in SDL3 (`_deps/sdl3-src`), and 2 Microsoft-extension cast warnings in `warriors-recomp/sdk/runtime/cpu/dispatch.cpp` (`-Wmicrosoft-cast`, implicit pointer-to-function/object conversion in the safepoint/abort dispatch path). There were no warnings in the changed v0.3.0 files, the PC layer, generated game-code units, or other host/SDK runtime sources.
- Code generation for the EUR `default.xbe` (counts identical to v0.2.0): title `5454009B`, entry `00347897`, kernel thunk `0040FB20`; 128 partitions, **27,262 mapped functions**, **191 SEH functions** with `X86SehGuard`, **3 EH continuations**, and **621 unimplemented-instruction trap sites**, all in library sections with none in `.text`.
- Resumable code generation (`[[savestate]]`): **175,643 resume points**, **190,720 owner entries** (**15,077 shared by overlapping bodies**), **190,720 total safepoints emitted** across 128 partitions.
- Module linkage: `Warriors.dll` links CRT-free (`/nodefaultlib`) and its only dependent module is `Warriors.exe`. The compiler bundle's `include/cpu/x86_ops.h` (12,992 bytes, SHA-256 `241743196a908713562f1223e8ef73f502dc9c992ea6714912951da7933019e0`) contains the `noexcept` `x86_seh_leave` / `X86SehGuard` fix.

| Module | Bytes | SHA-256 | Origin |
|---|---:|---|---|
| `Warriors.exe` | 6,407,168 | `e49d09883bd47c637bb24ee544536aaccb0c929abde0bdf23b7d39798bbdc58a` | Host + PC layer, built from this tree |
| `Warriors.dll` (clean development build, not shipped) | 42,852,352 | `61d40c80dab0ab37f79adff2650a2c00ac62e2a2e714160b663a40feb42034c7` | Recompiled from the EUR XBE during the clean build |
| `Warriors.dll` (built locally from the clean extracted archive, not shipped) | 42,851,840 | varies per fresh local build (e.g. `ceeeb9e2…` in the v0.3.0 smoke) | First-run local build in the clean-archive verification below |

The host release archive ships `Warriors.exe` and the compiler/toolchain only. It does not ship `Warriors.dll`; each player builds their own DLL locally from their own XBE.

## First-run build from the host-only layout

The host-only layout (host + compiler without `work/`, no `Warriors.dll`, no `hdd`, no `logs`) was validated from a clean folder on v0.1.1 with the read-only EUR ISO in `assets/`:

- `Game code: building Warriors.dll`; `compiling 129 files, 16 at a time`; DLL built in 19.0 s; D3D12 initialised at 20.957 s.
- `compiler/work/Warriors/` held 267 files (201.4 MB); `logs/compile.log` had 0 errors/warnings; `warriors.log` had 92 lines with 0 errors.
- The exact v0.1.1 zip re-extracted to a clean folder also built its DLL in 19.0 s, reached D3D12 with the overlay active, logged 0 errors, and exited 0.

The v0.1.4 host archive was re-extracted to a clean folder with no DLL and built its DLL locally in 18.36 s (267 files, 201.4 MB under `compiler/work/Warriors/`; `logs/compile.log` had 40 lines with 0 errors/warnings); the resulting archive run reached the title and tutorial with 0 error-like log lines. The v0.1.3 archive was not separately re-extracted for a first-start build check.

The v0.3.0 host archive was re-extracted to a clean folder (33 entries, no `Warriors.dll`, no `hdd`, no `logs`; read-only EUR assets junction) and built its DLL locally in **30.59 s** in the final run: 42,851,840 bytes (SHA-256 `ceeeb9e2aedc60cbc5c0ace33dbb92526ed3178957066a2c436bff16afb1b3aa` for that build; local-build hashes vary between fresh builds), **267 files (275,022,044 bytes, about 262.3 MB)** under `compiler/work/Warriors/`, and `logs/compile.log` had **41 lines with 0 errors**. The shipped `settings.toml` loaded with the legacy filmic auto look (`present look=filmic (present_look=auto, filmic=1)`), `upscaler=off`, `fsr=0`, `render_percent=100`; the run reached the title and the Coney Island tutorial and passed the F5/F6 and graphics smoke below.

The earlier v0.2.0 host archive was re-extracted to a clean folder (33 entries, no `Warriors.dll`, no `hdd`, no `logs`; read-only EUR assets junction) and built its DLL locally in **32.33 s** in the final run: 42,851,840 bytes (SHA-256 `102a87f52f05e962ec2282a567dc4d99556002ddc716dd77af018f8765d5fa86` for that build; local-build hashes vary between fresh builds, with earlier clean runs taking 32.79–33.45 s), **267 files (275,022,044 bytes, about 262.3 MB)** under `compiler/work/Warriors/`, and `logs/compile.log` had **41 lines with 0 errors**. The run then reached the title and the Coney Island tutorial and passed the F5/F6 smoke.

## Verification

### Unreleased post-v0.3.0 main: Coverage Phase A and Graphics Phase 2

These post-release changes are merged on `main` after the v0.3.0 tag (`7008192`); they are not in the published v0.3.0 host archive.

- **Coverage Phase A (baseline at commit `5232b2c`, before the Phase 2 texture changes below):** fresh LLVM source-based line coverage measured **20,887 / 29,796 executable lines (70.1%)** across **11 of 15** tracked module groups, all `partial` (new first-class `runtime-state` 2,517/2,743 = 91.8%; `recompiler` 2,241/2,588 = 86.6% measured by a full `xbe_recomp` run on the EUR XBE with 135 generated files byte-identical to the v0.3.0 clean build; `tools-symbols` 730/1,098 = 66.5% by a C++ `xbe_symbols` run on the EUR XBE). The runtime/game modules used the instrumented live host (all 55 tracked runtime/game `.cpp`; one Coney Island tutorial smoke run with shipped v0.3.0 defaults, clean exit 0) plus the temp M0/M1/M3/M4/audio harnesses (43/55 subset; 172/0 obs=1, 597/0, 2,328/0, 3,282/0, 1,020/0) and targeted `PRESENT_HELPERS` 96/0 and `SETTINGS_TEST` 113/0. Three non-runtime groups (`sdk-config`, `coverage-ci`, `docs`) are `not_applicable`; `sdk-harness` stays untracked (Linux-only POSIX harness, not runnable on Windows). Independent verification rebuilt/re-ran fresh and reproduced 70.1% (70.05%–70.10% depending on live resize/focus path). Limits: single default-settings live tutorial run; FSR EASU/RCAS shader branches, non-default modes and rare resize paths were not live-exercised; tracked HLSL shaders are excluded from C++ LLVM totals; **the Phase 2 lines below are newer than this baseline and are not included in 70.1%**.
- **Graphics Phase 2 texture-pack hardening (`exp/gfx-phase2`, merged `91f6b5c`):** new `gpu/texturepack.h` and updates to `gpu/texturedumper.{h,cpp}`, `gpu/d3d12.cpp`, `app/app.h`, `app/settings.cpp`, `README.md`. Clean Release build from fresh archive: **502/502 edges, 0 errors, 79 warning lines** (Dear ImGui 72, SDL3 5, `dispatch.cpp` 2), 0 warnings in changed files. Targeted tests: `TEXTUREPACK 3118/0`, `TEXTUREDUMPER 155/0`, `PRESENT_HELPERS 96/0`, `SETTINGS_TEST 129/0`, runtime relist 29/0; independent verifier added oracle tests (75,209/0 mips; 81,024/0 DDS/LRU/manifest). Fresh-object regressions: M0 172/0 obs=1, M1 597/0, M3 2,328/0, M4 3,282/0, audio 1,020/0, factory/cursor PASS. Live smoke on clean-built Release binaries (temp-only dumps/packs, read-only assets junction): baseline tutorial + F5/F6; 152-entry dump manifest; synthetic PNG/BC1/BC3/BC5/BC7 pack loads and visual diff; duplicate first-wins; legacy cube/volume and truncated DDS rejected with reasons and guest fallback; hot reload; 1 MB budget eviction/reload; F5/F6 with pack active; Phase 1 look/FSR regression checks — clean exits 0, ~49.8–50 Hz, 0 non-diagnostic errors. Limits: BC mips manual, synchronous render-thread upload, guest `textures_` cache count-based, cube/linear/3D/depth replacements excluded, P8 palette capture unwired (probe only; `p8=0` on tested route), no full-game/4K/soak/perf measurement. Evidence: `gfx-phase2-build\REPORT.md`, `FOLLOWUP_REPORT.md`, `gfx-verify\phase2-f3cd959\VERIFY_REPORT.md`, `coverage-v030-full\REPORT.md`, `coverage-verify\VERIFY_REPORT.md` (temp workspaces).

### v0.3.0 clean build, targeted/regression tests, clean-archive F5/F6, and graphics smoke

Source/build results on the merged v0.3.0 tree (`release/v0.3.0`, merging `exp/gfx-phase1` `bd8de47` + `141ceca`):

- Clean Release build from an archive extract of the merged tree: **502 of 502 edges, exit 0, 0 errors, 79 warning lines** (Dear ImGui 72, SDL3 5, `sdk/runtime/cpu/dispatch.cpp` 2), 0 warnings in changed files; 27,262 mapped functions / 128 partitions / 191 SEH functions / 3 EH continuations / 621 traps (none in `.text`) / 175,643 resume points / 190,720 owner entries. Modules: `Warriors.exe` 6,407,168 bytes SHA-256 `e49d09883bd47c637bb24ee544536aaccb0c929abde0bdf23b7d39798bbdc58a`; `Warriors.dll` (not shipped) 42,852,352 bytes SHA-256 `61d40c80dab0ab37f79adff2650a2c00ac62e2a2e714160b663a40feb42034c7`.
- Targeted tests: `PRESENT_HELPERS pass=96 fail=0` (look resolution, FitViewport, TapsFor incl. 1e-3 slack boundaries, PlanScale, LookNeedsNeighbourhood, RcasCon/EasuCon, QualityRenderPercent); `SETTINGS_TEST pass=113 fail=0` (defaults, present_look, legacy keys, FSR/quality mapping, explicit vs auto-derived `render_percent` Save/reload, clamps, notices, legacy v0.2.0 file). Independent verifier harnesses on the merged graphics commits: `C_PRESENT pass=37000 fail=0`, `C_SETTINGS pass=202 fail=0`.
- Fresh-object regression suites on the merged source (host/mains/audio objects rebuilt, fresh work dirs): **M0 172 pass / 0 fail / 1 observation; M1 597 / 0; M3 2,328 / 0; M4 3,282 / 0; audio live 1,020 / 0**; factory link-order PASS; GPU recent-cursor PASS (all exit 0).

Clean-archive verification on the exact final `Warriors-v0.3.0-host.zip` (33 entries, 72,931,540 bytes, SHA-256 `81b0c4007352aac202245a0a9996bdfdce399e10c823e937e9dcc3f5df2c861e`; no DLL/hdd/logs, read-only EUR assets junction; `XBE_PC_TRACE=1`, `XBE_PROMPT_TRACE=1`; logs/screenshots kept in the temp verification workspace):

- **First-run build and load:** `Warriors.dll` built locally in **30.59 s** (42,851,840 bytes, SHA-256 `ceeeb9e2aedc60cbc5c0ace33dbb92526ed3178957066a2c436bff16afb1b3aa` for this build; local hashes vary): **267 files, 275,022,044 bytes (about 262.3 MB)** under `compiler\work\Warriors\`, `logs/compile.log` 41 lines with 0 errors. Reached the title prompt (`PRESS START` -> `PRESS ENTER`) and Coney Island tutorial (`Use WASD to move. Move into the yellow marker.`); shipped `settings.toml` resolved to `present look=filmic (present_look=auto, filmic=1)`, `upscaler=off quality=quality fsr=0 sharpness=20 render_percent=100`.
- **F5 Quick Save:** `savestate\quick.wrs` was absent before F5. F5 wrote it atomically in **2.23 s**: **218,401,406 bytes**, `WRSSNAP1` v3, **10 chunks** (`IDNT` 63, `ABIF` 64, `MEM ` 146,648,021, `KRNL` 4,193, `THRD` 896, `UDAT` 15,891, `CLCK` 92, `HOST` 66,294, `GPU ` 70,927,980, `AUD ` 737,632), payload 218,401,326 bytes; header CRC32, payload CRC32, payload SHA-1, and all 10 chunk CRC32 trailers valid; file SHA-256 `998fd952f3720028ecb9484e72e02720ec08bab405c940d87a5403a37883b0a3`. `Quick Save: saving...`/`saved` toasts captured; 0 error lines.
- **F6 same session:** after moving the player (screen diff from tutorial **10.3045**), F6 restored in **1.83 s** (restore marker `pc: mouse released - cursor free`; auto-capture re-engaged by **2.32 s**; VBlank epoch locked at 50 Hz; PAL timing samples 48.4–50.2 Hz). `Quick Load: loaded` toast captured; after settle the restored screen diff vs pre-move tutorial was **0.7071**, and continued play diff was **9.8283**. WM_CLOSE exited cleanly (`Exit (0)`, exit code 0; 878 log lines, 0 error-like lines; quick slot SHA-256 unchanged).
- **Relaunch → title → F6:** restore marker at **1.85 s**, tutorial prompt rewritten by **2.33 s**; screen diff vs tutorial **0.7071**; continued play diff **9.8270**; timing samples 48.8–50.2 Hz; WM_CLOSE exited cleanly (`Exit (0)`, 276 log lines, 0 error-like lines); quick slot unchanged.
- **Graphics smoke on the extracted archive** (fresh shader cache; shipped `fsr/rcas.hlsl` SHA-256 `a048de2f…` with `opts.yz` viewport origin): `present_look = off` vs legacy `filmic` region MAD **6.9905**, `vivid` vs `off` **11.2315**, vivid vs filmic **4.9472**; all overlay-free tutorial frames; F4 overlay drawn (bottom-right panel MAD **11.7138**) and its implicit save wrote the full table without `render_percent`. FSR `upscaler=fsr, upscale_quality=quality, render_percent=100` compiled and logged `FSR compiled easu.hlsl::psmain`/`rcas.hlsl::psmain` and `FSR1 EASU + RCAS -> 2560x1440 viewport at 0,0 (front 1920x1440), sharpness S ...` with no box taps on EASU lines; sharpness edge energy **6.0378 (0) > 4.63168 (20) > 2.97382 (100)**. `render_percent=150` logged `Blit box taps 2x2 -> 2560x1440 viewport at 0,0 (front 2880x2160), look off` (no FSR) and `FSR1 box + RCAS -> 2560x1440 viewport at 0,0 (front 2880x2160), box taps 2x2, ...` (no EASU). 16:10 windowed 1920×1200 FSR logged title `viewport at 0,60` 1920×1080 (front 1600×1200, box taps 1×2) and F6 front 1920×1440 re-logged; letterbox bars inner mean/max **0/0**, viewport min row luma 16.059, mid 30.836. 4:3 windowed 1024×768 FSR logged title 1:1 box taps 1×1 (front 1024×768) then F6 box taps 2×2 (front 1920×1440); full-frame fill, min row luma 16.227, mean 29.946. All 10 graphics phases exited via WM_CLOSE with code 0 and 0 error-like lines.
- **Not exercised live in v0.3.0:** full missions, minigames, cutscenes, long sessions, performance/XBE_PERF, 4K/21:9/5:4, FSR missing-shader fallback, manual resize beyond the 16:10/4:3 cases, audio by ear, Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame. LLVM line coverage for the v0.3.0 code was measured after the release at commit `5232b2c` (20,887 / 29,796 executable lines, 70.1%, 11 of 15 tracked module groups measured; 3 non-runtime groups not applicable, `sdk-harness` untracked). Evidence: `v030-release\verify_v030_result.json`, `verify_evidence\`, `verify_shots\`, `verify_v030.out.txt`.

### Earlier v0.2.0 source tests, clean-build, and clean-archive F5/F6 smoke

Source tests re-run on the merged v0.2.0 tree in a fresh temp test workspace (host runtime objects rebuilt from the v0.2.0 sources, generated code headers from the v0.2.0 codegen, fresh work directories):

- M0 (snapshot container): **172 pass / 0 fail / 1 observation** (`M0_AGENTC_V2 pass=172 fail=0 observations=1`).
- M1 (resumable codegen, safepoint barrier): **597 / 0** (`M1_AGENTC pass=597 fail=0 observations=0`).
- M3 (GPU/D3D8/DSP/audio/DirectSound/XNet state): **2,328 / 0** (`M3_AGENTC pass=2328 fail=0 observations=0 findings=0`).
- M4 (F5/F6 controller, overlay, input, audio race, recovery): **3,282 / 0** (`M4_AGENTC pass=3282 fail=0 observations=0 findings=0`).
- Audio live handshake/format/DSP/DirectSound/D3D8-backend test: **1,020 / 0** (`M4 pass=1020 fail=0`, exit 0).

Final clean-archive F5/F6 smoke run on the extracted `Warriors-v0.2.0-host.zip` (no DLL, read-only EUR assets junction, fresh folder; `XBE_PC_TRACE=1`, `XBE_PROMPT_TRACE=1`; screenshots and logs kept in the temp verification workspace, not in Git):

- **Clean extraction and first-run build:** 33 entries; no `Warriors.dll`, no `hdd`, no `logs` before launch. First launch built `Warriors.dll` locally in **32.33 s**: 42,851,840 bytes, SHA-256 `102a87f52f05e962ec2282a567dc4d99556002ddc716dd77af018f8765d5fa86` (this build; local-build hash varies between fresh builds); **267 files, 275,022,044 bytes (about 262.3 MB)** under `compiler\work\Warriors\`; `logs\compile.log` 41 lines, 0 errors. The game reached the title prompt (`PRESS START` -> `PRESS ENTER`) and the Coney Island tutorial (`pc prompt: ... -> 'Use WASD to move. Move into the yellow marker.'`).
- **F5 Quick Save:** `savestate\quick.wrs` was absent before F5. F5 wrote the slot atomically in **2.23 s**: **218,200,607 bytes**, magic `WRSSNAP1`, version 3, 80-byte header, **10 chunks** (`IDNT` 63, `ABIF` 64, `MEM ` 146,451,357, `KRNL` 4,069, `THRD` 896, `UDAT` 15,891, `CLCK` 92, `HOST` 66,294, `GPU ` 72,927,980, `AUD ` 733,621), payload 218,200,527 bytes; header CRC32, payload CRC32, payload SHA-1, and all 10 chunk CRC32 trailers valid; file SHA-256 `f112188ebd8a460af5532de2b0dee27d133061300be2124caa62039eb9af6a36`. Screenshots captured the overlay toasts `Quick Save: saving...` (amber) and `Quick Save: saved` (green); process alive; 0 error lines.
- **F6 Quick Load, same session:** after moving the player (D 1.0 s, W 0.8 s, Space; `pc trace: Space -> Y action`; screen diff from tutorial **10.31** mean absolute difference), F6 produced `d3d: VBlank display=50 Hz (PAL sim 50, scale=1.000), epoch locked with Pace`, `pc: mouse released - cursor free`, and `pc: auto-capture released (left focused 3D gameplay)` at **1.83 s**, followed by `pc: auto-capture engaged (focused 3D gameplay)` by **2.32 s**. Screenshot captured the `Quick Load: loaded` toast; process alive; 0 error lines. After the toast cleared, the restored screen matched the pre-move tutorial (mean absolute diff **0.6854**, vs 10.31 for the moved state). Holding A moved the player again (diff **9.85**) and the periodic `timing: present=...` report resumed.
- **Session exit and relaunch:** WM_CLOSE exited cleanly with process exit code 0 and logged `Exit (0)`; 874 log lines, 0 error-like lines. `savestate\quick.wrs` was unchanged (same SHA-256). Relaunch reached the title prompt (`The Warriors (default.xbe)`, `Game: default.xbe ... sha1 1126266f...`, `pc prompt: 'PRESS START' -> 'PRESS ENTER'`). F6 at the title prompt restored directly into the tutorial: tutorial prompt trace and rewrite at **1.70 s**, auto-capture engaged by **2.18 s**; process alive; 0 error lines; restored screen matched the tutorial (diff **0.6995**); continued play diff **9.80**; WM_CLOSE exited cleanly with code 0 and `Exit (0)`; 275 log lines, 0 error-like lines; `savestate\quick.wrs` unchanged.
- **Release log note:** Release builds (`NDEBUG`) write only Report and Error lines to `logs\warriors.log`; Info lines such as `F5: quick save requested`, `savestate: quick slot`, and `savestate: quick save written/restored` are absent from the release log. F5/F6 success was therefore verified from the atomic slot file and its CRCs/SHA-1, overlay toast screenshots, Report-level `pc:` capture/restore lines, prompt traces, image diffs, and clean exit codes. (`docs/BUILDING.md` v0.2.0 verification; evidence in the temp workspace `v020-release\verify_v020_result.json`, `verify_evidence\`, `verify_shots\`.)
- Not exercised live in v0.2.0: Quick Save / Quick Load outside the Coney Island tutorial (full missions, minigames, cutscenes, long sessions), audio by ear, Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame.

### Earlier v0.1.4 clean-build and clean-archive smoke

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

The four gameplay captures come from the v0.1.2 candidate smoke run. `05-pc-controls.png` and `06-build-pipeline.png` are diagrams from v0.1.2. They were not regenerated for v0.1.3, v0.1.4, v0.2.0, or v0.3.0; the README captions note the automatic-capture, pause-menu, Quick Save / Quick Load, and v0.3.0 graphics present-chain changes. The v0.4.0 roadmap banner is `docs/assets/roadmap-banner-v040.png` (the old v0.3.0 banner was removed; earlier banners are in Git history).

- `01-title-and-menus.png`: title with overlay re-shown via F4; shows `PRESS ENTER`, `Enter Confirm / OK`, `Backspace Back`.
- `02-coney-island.png`: Coney Island tutorial, prompt `Use WASD to move. Move into the yellow marker.`, `WASD` highlighted.
- `03-lmb-attack.png`: player mid-punch at the tutorial marker.
- `04-rmb-lock-on.png`: RMB held; gold `LOCK-ON / AIM` overlay, RMB highlighted, target ring visible.

### Not verified

- Quick Save / Quick Load in full missions, minigames, cutscenes, long sessions, or any game state beyond the Coney Island tutorial.
- Loading a snapshot written by a different build or XBE (rejected by design via the identity and ABI fingerprint).
- v0.3.0 FSR/box/look modes across full missions, minigames, cutscenes, long sessions, or 4K/21:9/5:4 displays; FSR missing-shader fallback; manual window resizing beyond the tested 16:10/4:3 cases; and performance/XBE_PERF measurements. LLVM line coverage for the v0.3.0 code is measured at commit `5232b2c` (fresh baseline; see the coverage manifest).
- Audio by ear (DirectSound/XAudio2/DSP mixing and F5/F6 audio resume were checked in logs and by the audio live test only).
- Live Flash-use prompt display in the hurt or dealer state.
- Live E pickup, steal, and Flash-buy actions; unlabelled ground pickups through the `CfgPickupIsAction` fallback.
- Car-radio mouse assist (quarantined; not implemented).
- Full mission completion, all minigames, and multi-hour stability.
- Gamepad input and the upstream WPF launcher (launcher not included).
- Non-English prompt rules were audited at the word-row level; live runs exercised English only.
- Legacy PS2 memory-card save copy and non-text/baked art were not rewritten.

## Quick Save / Quick Load notes

- **Container:** `state/snapshot.{h,cpp}` writes `WRSSNAP1` version 3: an 80-byte header (magic, version, header size, flags, chunk count, created time, payload length/CRC32, header CRC32 over the whole header with the CRC field zeroed, 20-byte XBE SHA-1), an identity chunk (`IDNT`), a generated-code ABI chunk (`ABIF`), and 16-byte chunk headers + payloads + 4-byte CRC32 trailers. Writes are atomic (`WriteFileAtomic`); parsing enforces strict bounds and limits and rejects trailing bytes, duplicate/unknown chunks, and CRC/digest mismatches. The tested tutorial snapshot was 218,204,755 bytes in the debug smoke, 218,200,607 bytes in the v0.2.0 clean-archive smoke, and 218,401,406 bytes in the v0.3.0 clean-archive smoke, all 10 chunks (`IDNT`, `ABIF`, `MEM `, `KRNL`, `THRD`, `UDAT`, `CLCK`, `HOST`, `GPU `, `AUD `).
- **Resumable codegen and execution:** `sdk/tools/recomp/codegen_emit.cpp` emits safepoints at function entries, branch targets, and call returns. The EUR XBE reports 175,643 resume points mapped to 190,720 owner entries (15,077 shared by overlapping bodies). `X86_SAFEPOINT` checks `x86_safepoint_flag` on the fast path and calls `x86_safepoint` on the slow path to park for a pause or throw `X86LoadAbort` during a load abort. `X86SehGuard` / `x86_seh_enter` / `x86_seh_leave` (`noexcept`) track per-thread SEH frame bases so resumed SEH functions adopt the saved frame base and pop it on every exit; the generated DLL links without a C runtime (only dependent: `Warriors.exe`). Restored threads dispatch through `ctx.resume_pc` to the exact safepoint label and the resume trampoline rebuilds the guest call chain from the guest stack; overlapping bodies are resolved by the owner-tagged `X86FuncRanges` table.
- **Guest state:** `state/exec.{h,cpp}` implements the pause/quiesce barrier across guest and host workers, abort/unwind/finish-abort, kernel-call recording, wait-deadline replay tracking, and the resume trampoline. `state/gamestate.{h,cpp}` captures and restores `MEM` (guest memory map/pages), `KRNL`/`THRD` (kernel objects, handles, files, threads, timers/DPCs, XNet, guest contexts and SEH frames), `UDAT` (staged per-file UDATA restore with rollback), `CLCK` (guest clocks plus host frame/present baselines and VBlank epoch), `HOST` (two-phase host state modules with prepare/commit and worker prepare/cancel/stop), `GPU`, and `AUD`. Restore is transactional: fallible preparation and OS-thread/worker creation happen before commit; failures before commit leave live state untouched, and post-commit failures or abort timeouts leave the game quiescent/quarantined rather than saving a dead state.
- **GPU:** `gpu/d3d12_state.h` serializes plain-data D3D12 state (no COM pointers): render targets with copies/raw bytes, states, tags/epochs/signatures, gamma ramp normalization, present fences, query/report state, target-use tables, and a normalized recent-target ring cursor. The render thread processes `Capture`/`Restore`/`Flush` control requests and rebinds the command list/allocator to the restored frame slot before target or gamma uploads. D3D8 state is saved as a host module.
- **Audio:** `AUD` holds DirectSound state (`DSND` v1: voices, packets, buffers, 3D/effect parameters, listener/headroom/effect segments, pending callbacks) and DSP state (effects, X-memory buffers, reverb delay lines/parameters); XAudio2 pauses/flushes/resumes output with the mixer handshake. Restore validates voice formats and clears stale mix-in links.
- **Controller, overlay, input:** `state/controller.{h,cpp}` runs one background worker for F5/F6, coalesces duplicate requests, caps the queue at 4, validates a load file before pausing/aborting, writes the quick slot atomically to `<exe>/savestate/quick.wrs`, quarantines saving after a failed load, and formats status lines. `src/common/pc_overlay.cpp` draws F5/F6 chips and an always-visible status toast (4 s hold; busy phases always visible). `input::OnStateLoaded()` clears pending look/wheel/E/Esc-pulse input and syncs the Enter menu-confirm edge while leaving capture state intact.
- **Live smoke fixes (`23c84f2`, `c549344`):** corrected the D3D12 restored-target upload copy direction; rebind command list/allocator to the restored frame slot before target data and gamma ramp uploads; reset presentation timing baselines on clock restore; keep restored threaded GPU batch IDs contiguous with the completed fence; normalize the D3D12 recent-target ring cursor on save/restore; validate DirectSound voice formats and clear stale mix-in links; make object factories link-order independent; mark `x86_seh_leave`/`X86SehGuard` `noexcept` for the CRT-free DLL.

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
