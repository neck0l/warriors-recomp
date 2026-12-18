# Build and verification notes

These are the build details and test results behind the `v0.1.1` release. Version `v0.1.1` is a PC keyboard/mouse release built from the MIT-licensed `warriors-recomp` source (upstream `Matt-code-d/TheWarriorsRecomp` at `ab1d106`, plus the PC layer listed in [PROVENANCE.md](PROVENANCE.md)).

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
  -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2
cmake --build out\build_final\release --target Warriors Warriors_code -j 16
```

`win64-clang.cmake` points CMake at `clang.exe` / `clang++.exe`, `lld-link.exe`, the `llvm-ar.bat` shim, and the standard-library line that adds `clang_rt.builtins-x86_64`. The normal route with Visual Studio's installed Clang component is still `warriors-recomp\build.bat`; the extra toolchain file is only needed when building with the slim compiler bundle that lacks `llvm-ar` and the Clang resource headers.

### Clang / LLD / CMake workarounds

The upstream compiler bundle ships `clang.exe` and `lld-link.exe` without `llvm-ar` or Clang's builtin headers. Three local fixes made the clean build succeed:

1. **`CMAKE_AR-NOTFOUND`.** CMake's Clang/Ninja static-library rule expects a GNU-style archiver. A small `llvm-ar.bat` shim accepts the usual `qc` / `rcs` flags and forwards to MSVC `lib.exe /nologo /OUT:<lib> <objects>`. `CMAKE_AR`, `CMAKE_C_COMPILER_AR`, and `CMAKE_CXX_COMPILER_AR` point at the shim.
2. **Missing `_mm_*` / standard builtin headers.** The bare compiler had no resource-dir headers, so Clang could not find headers such as `stddef.h` / `immintrin.h`. The matching LLVM 22.1.0-rc3 `clang/lib/Headers` set was placed under `<compiler>/lib/clang/22/include`. Do not mix header versions.
3. **Compiler runtime builtins.** Lowering of `wmemcmp` and similar helpers referenced `clang_rt.builtins-x86_64` symbols. The MSVC toolchain's `clang_rt.builtins-x86_64.lib` was added to the link through `CMAKE_C_STANDARD_LIBRARIES` and `CMAKE_CXX_STANDARD_LIBRARIES` (`-lclang_rt.builtins-x86_64`).

### Result

- Fresh configure: exit 0, 75.4 s.
- Clean Ninja build: **491 of 491 steps, exit 0, 0 errors**.
- Compiler warnings: **77 warning lines**, all in bundled third-party sources — 72 in Dear ImGui (`_deps/imgui-src`) and 5 in SDL3 (`_deps/sdl3-src`). There were no warnings in the host, SDK runtime, PC layer, or generated game-code units.
- Code generation for the EUR `default.xbe`: title `5454009B`, entry `00347897`, kernel thunk `0040FB20`; 128 partitions, **27,262 mapped functions**, and **621 unimplemented-instruction trap sites**, all in library sections (WMADEC 306, DSOUND 153, D3D 114, BINKBSS 45, XACTENG 2, XPP 1) with none in `.text`.

| Module | Bytes | SHA-256 | Origin |
|---|---:|---|---|
| `Warriors.exe` | 5,350,912 | `71b1296bad4428456793624463f64b59dc80062e24361fb84f303c2733a8ffa3` | Host + PC layer, built from this tree |
| `Warriors.dll` (development build, not shipped) | 15,513,088 | `ebe9cb991ff189f3f17512114b1e7cef940ab2a8c42c62cf584f713f38f6319c` | Recompiled from the EUR XBE during the clean build |
| Stamp written beside the development DLL | — | — | `5350912 134420799870847958 1126266f440762d00303760c23990c3278025797` |

The release archive ships `Warriors.exe` and the compiler/toolchain only. It does not ship the development `Warriors.dll` above; each player builds their own DLL locally from their own XBE.

## First-run build from the host-only archive

The exact release layout (host + compiler without `work/`, no `Warriors.dll`, no `hdd`, no `logs`) was tested from a clean folder with the read-only EUR ISO placed in `assets/`.

- Progress window opened; log recorded `Game code: building Warriors.dll`.
- Translation and local compile: `Game code: compiling 129 files, 16 at a time` (128 partitions + function map). The ready screen appeared in about 19 seconds on the test machine; D3D12 initialised at 20.957 s from launch.
- Compiled C++ and objects stayed under `compiler/work/Warriors/` (267 files, 201.4 MB locally) and `Warriors.dll` was linked beside `Warriors.exe`.
- `logs/compile.log`: 0 errors, 0 warnings. `logs/warriors.log`: 92 lines, 0 error/exception lines; D3D12 on AMD Radeon RX 7900 XTX, `VBlank display=50 Hz`, `XC_LANGUAGE=1`, `pc overlay: first call ... hints=1`.
- Enter on the "The game is ready" screen started the game; the process exited cleanly with code 0.

The first launch needs roughly 1 GB of free disk space (the host checks for this before starting). Interrupted builds keep finished objects and resume on the next start.

The exact `Warriors-v0.1.1-host.zip` file was also extracted to a clean folder and re-tested: the DLL built in 19.0 s, clicking **Start** launched the game to D3D12 with the overlay active, `warriors.log` had 64 lines with 0 errors, `compile.log` had 0 errors and 0 warnings, and the process exited with code 0.

## Verification

### Runtime — clean-built development package

Two sessions of the clean-built host and DLL were driven with the `XBE_PC_TRACE=1` diagnostic:

- **Session 1:** boot, overlay draw, LMB menu selections, profile A load, opening movie skip, Coney Island world, F1 capture. 709 log lines, 0 errors. Timing median 50.0 Hz; DirectSound mix nonzero in 58 of 106 samples (max peak 0.3752).
- **Session 2:** boot (`D3D12 adapter: AMD Radeon RX 7900 XTX`, `VBlank display=50 Hz (PAL sim 50, scale=1.000)`, `XC_LANGUAGE=1`), overlay first call at 0.305 s, LMB menu selects at 18.220 / 20.480 / 30.800 s, F1 capture at 43.347 s, **`pc trace: LMB -> X light attack`** at 47.081 s, **`pc trace: RMB -> RT target/lock-on`** at 48.160 s. 756 log lines, **0 error/exception/failure lines**.
  - Framing: timing median 50.0 Hz, steady samples 50.0–50.2 Hz; DirectSound mixing nonzero in 59 of 90 samples (max peak 0.1148). This is log verification, not a listening test.
  - Process stayed responsive and closed cleanly.

### What the screenshots show

The four gameplay captures in `docs/media/` come from the PC-layer test sessions (same input and overlay source as the release). The clean-built modules were verified separately in the logged sessions above.

- `01-title-and-menus.png`: title screen with cursor-free `PC MENUS` overlay.
- `02-coney-island.png`: Coney Island tutorial world with `PC GAMEPLAY — MOUSE LOOK` overlay.
- `03-lmb-attack.png`: LMB held; overlay highlights `LMB Attack`; player mid-punch.
- `04-rmb-lock-on.png`: RMB held; overlay turns gold `LOCK-ON / AIM`, `RMB` highlighted.
- Earlier session captures also verified the Esc release / F1 recapture flow, F4 overlay toggle, mouse-look camera movement, and WASD movement. Those captures are not all included in the repository; `docs/media/05-pc-controls.png` and `06-build-pipeline.png` summarise the controls and packaging boundary.

### Not verified

- Full mission completion, all minigames, and multi-hour stability were not tested.
- Audio was checked through mix activity in the log, not by ear.
- Gamepad input and the upstream WPF launcher were not part of this release test. The launcher is not included.
- The game's internal tutorial text still says "left/right thumbstick"; the PC overlay supplies the PC bindings. Key bindings are fixed in this build.

## Ghidra and symbol notes

- `warriors-recomp/config/game.toml` is the upstream recompiler configuration produced by `xbe_symbols` for this EUR XBE (XDK 5849). It holds addresses, section names, and symbol names — no game code or data. It is committed because the host and recompiler need it.
- The SDK provides `sdk/tools/symbols/xbe2pe.py` to export a flat PE with the recompiled functions for Ghidra analysis. Static-analysis work on this port used Ghidra 12.2 with an Xbox XBE loader and the `xb_symbol_database` v4.0.166 symbol set; none of that tooling is vendored here.
- EUR-specific host hooks live in `warriors-recomp/src/game/`; the PC overlay lives in `warriors-recomp/src/common/pc_overlay.cpp`; game metadata and the `.ui` hook are in `warriors-recomp/src/common/game_info.cpp`.

## Local cleanup and rollback

- Save/profile files live in `hdd/` beside `Warriors.exe`; logs live in `logs/`.
- Delete `Warriors.dll` and `compiler/work/` to force a local rebuild from the XBE.
- After the first launch, `compiler/` can be deleted to reclaim space; keep it if you want to rebuild the DLL later. Do not delete `Warriors.dll` after removing the compiler.
- Nothing is written to the registry or installed as a service. To remove the port, delete its folder.
