# Build and verification notes

Build details and test results behind the **v0.1.2 alpha / experimental** release. It is a PC keyboard/mouse build of the MIT-licensed `warriors-recomp` source (upstream `Matt-code-d/TheWarriorsRecomp` at `ab1d106`, plus the local PC layer described in [PROVENANCE.md](PROVENANCE.md)).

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

- Clean Ninja build after `clean` (627 built files removed): **492 of 492 steps, exit 0, 0 errors, 0 FAILED**.
- Compiler warnings: **77 warning lines**, all in bundled third-party sources — 72 in Dear ImGui (`_deps/imgui-src`) and 5 in SDL3 (`_deps/sdl3-src`). There were no warnings in the host, SDK runtime, PC layer, or generated game-code units.
- Code generation for the EUR `default.xbe`: title `5454009B`, entry `00347897`, kernel thunk `0040FB20`; 128 partitions, **27,262 mapped functions**, and **621 unimplemented-instruction trap sites**, all in library sections with none in `.text`.

| Module | Bytes | SHA-256 | Origin |
|---|---:|---|---|
| `Warriors.exe` | 5,436,928 | `9662189689c75434a91223b41f8019085b1bae30aaaaf39e284c4245f27835cd` | Host + PC layer, built from this tree |
| `Warriors.dll` (development build, not shipped) | 15,513,088 | `94ec276e02a8ba7df9b9d53349db0e1ad1d04dbfc3380999efa679edf5510da7` | Recompiled from the EUR XBE during the clean build |

The host release archive ships `Warriors.exe` and the compiler/toolchain only. It does not ship `Warriors.dll`; each player builds their own DLL locally from their own XBE.

## First-run build from the host-only layout

The host-only layout (host + compiler without `work/`, no `Warriors.dll`, no `hdd`, no `logs`) was validated from a clean folder on v0.1.1 with the read-only EUR ISO in `assets/`:

- `Game code: building Warriors.dll`; `compiling 129 files, 16 at a time`; DLL built in 19.0 s; D3D12 initialised at 20.957 s.
- `compiler/work/Warriors/` held 267 files (201.4 MB); `logs/compile.log` had 0 errors/warnings; `warriors.log` had 92 lines with 0 errors.
- The exact v0.1.1 zip re-extracted to a clean folder also built its DLL in 19.0 s, reached D3D12 with the overlay active, logged 0 errors, and exited 0.

The v0.1.2 host archive uses the same compiler/layout with the updated host executable. It was not separately re-extracted and run for first-start build verification.

## Verification

### v0.1.2 release-candidate smoke

Run on the clean candidate binaries immediately before the final Enter/Backspace menu mapping change (`Warriors.exe` `598f032f…`, `Warriors.dll` `ef0d0471…`) with `XBE_PC_TRACE=1`, 1920x1200 display:

- Boot/title: `pc prompt: 'PRESS START' -> 'PRESS ENTER'` at 20.321 s.
- Overlay: first call at 0.344 s (`auto_hide=10.0s`); **auto-hidden once at 10.382 s** after 10.0 s; F4 logs `shown` → `hidden` → `shown` at 25.020 / 26.154 / 27.286 s; overlay stayed visible afterward.
- Tutorial prompt: `Use WASD to move. Move into the yellow marker.` logged at 46.041 s.
- F1: mouse captured at 47.883 s. 52 `pc raw input` events (`dx=600` ×24, `dx=-600` ×24) and 25 `pc look` conversions (`raw=600 → look=1.000, stick=32767`; `raw=-600 → look=-1.000, stick=-32767`). Camera image diff before→right **10.441**; WASD hold screenshot and move diff **10.272** with the `WASD` chip highlighted.
- LMB/RMB: `pc trace: LMB -> X light attack` at 53.920 s; `pc trace: RMB -> RT target/lock-on` at 54.660 s; RMB screenshot shows gold `LOCK-ON / AIM`.
- Esc released the mouse at 55.774 s; window closed via WM_CLOSE; process exit code 0.
- 919 log lines, **0 error-like lines**; PAL timing median 50.0 Hz (last five samples 50.0, 43.6, 50.2, 50.0, 50.2); DirectSound mix nonzero in 58 of 100 samples (max peak 0.1041). Log-level audio check only.

The final clean rebuild after that smoke added the **Enter = OK / Backspace = Back** menu mapping and label changes (plus overlay chip wording). It compiled cleanly (492/492, 0 errors) and produced the final hashes above, but was **not re-run in-game** after that change; manual verification is pending.

### Screenshots in docs/media

The four gameplay captures come from the v0.1.2 candidate smoke run; `05-pc-controls.png` and `06-build-pipeline.png` are diagrams updated for v0.1.2.

- `01-title-and-menus.png`: title with overlay re-shown via F4; shows `PRESS ENTER`, `Enter Confirm / OK`, `Backspace Back`.
- `02-coney-island.png`: Coney Island tutorial, prompt `Use WASD to move. Move into the yellow marker.`, `WASD` highlighted.
- `03-lmb-attack.png`: player mid-punch at the tutorial marker.
- `04-rmb-lock-on.png`: RMB held; gold `LOCK-ON / AIM` overlay, RMB highlighted, target ring visible.

### Not verified

- Full mission completion, all minigames, and multi-hour stability.
- Audio by ear.
- Gamepad input and the upstream WPF launcher (launcher not included).
- The final Enter-confirm / Backspace-back menu behavior after the last source change.
- Non-English prompt rules were audited at the word-row level; the live run exercised English only.
- Legacy PS2 memory-card save copy and non-text/baked art were not rewritten.

## Prompt layer notes

- `warriors-recomp/src/game/pc_prompts.cpp` hooks the text parser (`[[hook]] at 0x000E2F05` -> `PcPromptTagGlyph`), text object draw/measure (`X86_FUNC(sub_000E3B50)`, `X86_FUNC(sub_000E3CD0)`), and front-end run draw/measure (`X86_FUNC(sub_00096660)`, `X86_FUNC(sub_000964A0)`).
- Rewritten strings are allocated in guest system memory at draw/measure time; disc Lua chunks and localization tables stay read-only.
- Inventory: 503 Lua chunks scanned, 67 prompt-bearing chunks, 1,321 rows (1,099 tag rows, 222 word rows; 211 word rows rewritten, 10 legacy PS2 save-copy rows quarantined, 1 narrative false positive). Tag table at VA `0x45A610` (raw offset `0x44D590`).

## Ghidra and symbol notes

- `warriors-recomp/config/game.toml` is the upstream recompiler configuration produced by `xbe_symbols` for this EUR XBE (XDK 5849). It holds addresses, section names, symbol names, and the local prompt hook entry — no game code or data.
- The SDK provides `sdk/tools/symbols/xbe2pe.py` to export a flat PE with the recompiled functions for Ghidra. Static-analysis work on this port used Ghidra 12.2 with an Xbox XBE loader and `xb_symbol_database` v4.0.166; that tooling is not vendored here.
- EUR hooks live in `warriors-recomp/src/game/`; the overlay is in `warriors-recomp/src/common/pc_overlay.cpp`; game metadata and the `.ui` hook are in `warriors-recomp/src/common/game_info.cpp`.

## Local cleanup and rollback

- Save/profile files live in `hdd/` beside `Warriors.exe`; logs live in `logs/`.
- Delete `Warriors.dll` and `compiler/work/` to force a local rebuild from the XBE.
- After the first launch, `compiler/` can be deleted to reclaim space; keep it if you want to rebuild the DLL later. Do not delete `Warriors.dll` after removing the compiler.
- Nothing is written to the registry or installed as a service. To remove the port, delete its folder.
