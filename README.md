# The Warriors Recomp

A native Windows recompilation of *The Warriors* (original Xbox, European disc) with a real keyboard + mouse layer, on-screen PC prompts, and a host built from source. Bring your own legally obtained EUR copy.

![The Warriors title screen with the PC menus overlay](docs/media/01-title-and-menus.png)
*Title screen. The cursor stays free for menus; F1 captures it for mouse-look gameplay.*

![Coney Island tutorial world with the PC gameplay overlay](docs/media/02-coney-island.png)
*Coney Island tutorial. The game's own line still says "left thumbstick"; the bottom-right overlay shows the actual PC keys.*

![LMB attack held during the tutorial, with LMB highlighted in the overlay](docs/media/03-lmb-attack.png)
*LMB is light attack (X). The overlay highlights the key while it is held.*

![RMB held, overlay turns gold with LOCK-ON / AIM and highlights RMB](docs/media/04-rmb-lock-on.png)
*Holding RMB targets and locks on (RT); the overlay header and border turn gold.*

![PC controls reference](docs/media/05-pc-controls.png)
*Two modes, one toggle key. Menus use the cursor; gameplay captures the mouse.*

![Build pipeline diagram](docs/media/06-build-pipeline.png)
*What ships and what stays local. The host archive contains no game code or game data.*

## Download and run

1. Download **[Warriors-v0.1.1-host.zip](https://github.com/neck0l/warriors-recomp/releases/download/v0.1.1/Warriors-v0.1.1-host.zip)** and extract the whole archive. Keep `compiler\` beside `Warriors.exe`.
2. Put your legally obtained European disc image in `assets\` (for example `assets\Warriors_EUR.iso`). Extracted EUR files containing `default.xbe` also work.
3. Double-click **`Warriors.exe`**. On first launch it reads `default.xbe` from your dump, builds `Warriors.dll` on your PC, and shows a progress window. Press **Enter** or click **Start** when *The game is ready* appears.

No installer, launcher, account, or .NET runtime is needed. The archive has no `Warriors.dll`, no generated C++, and no game data. The first build took about 20 seconds on the test machine; allow a few minutes on a slower CPU. Keep roughly 1 GB free for the local build.

## Controls

Press **F1** once you are in the world to capture the mouse. **Esc** or **F1** frees the cursor. **F4** hides or shows the overlay.

| Input | Gameplay (mouse captured) |
|---|---|
| Mouse | Look / turn camera |
| **W A S D** | Move |
| **LMB** | Attack — X light attack |
| **RMB** (hold) | Lock-on / aim — RT target |
| **F1** | Toggle mouse capture |
| **Esc** | Free the cursor |
| **F4** | Toggle on-screen hints |
| Space | Action — jump, climb, mug, steal (Y) |
| E | Grab / throw (B) |
| R or middle mouse | Heavy attack / charge (A) |
| Shift | Sprint / let go of target (LT) |
| F / Q / Z | Block / white / both triggers |
| C / V | Left / right stick click |
| Enter / Tab | Pause / back |

**Menus (cursor free):** LMB selects/confirms, RMB goes back, the wheel scrolls lists, arrow keys navigate, Enter starts/confirms, Space confirms, Backspace goes back.

If a setup or pause screen asks for **A** while the overlay says `PC GAMEPLAY`, press **Esc**, confirm with LMB or Space, then press **F1** again.

## Notes and known quirks

- **Overlay and settings.** `settings.toml` beside the exe exposes `mouse_sensitivity` (0.1–5.0), `pc_hints`, `keyboard_controls`, and `fps_cap`. Leave `fps_cap = 50` for the European PAL timing.
- **What was tested.** Fresh-profile menus with mouse input, profile load, opening movie skip, Coney Island tutorial, WASD movement, mouse look, LMB punch, RMB lock-on overlay and target marker, Esc release, F1 recapture, and F4 toggle. Full mission completion, minigames, and multi-hour sessions were not tested.
- **In-game text and bindings.** The game's internal tutorial text still says "left/right thumbstick" and the PC overlay supplies the PC controls. Bindings are fixed in this build; there is no rebinding screen.
- **Audio and visuals.** Still alpha-era underneath: some light coronas and audio polish differ from the Xbox original. PAL 50 Hz pacing and DirectSound mixing were checked in the logs, not by listening.
- **Antivirus warnings.** The exe is unsigned, and building a DLL on first launch can look suspicious to heuristic scanners. Source is in this repository; the host-only archive is the official download.
- **Save data and logs.** Profiles live in `hdd\` beside the exe. Logs are in `logs\warriors.log`; a failed first build also writes `logs\compile.log`. Delete `Warriors.dll` and `compiler\work\` to force a rebuild.

## How this differs from other ports

| Area | This build |
|---|---|
| **Target disc** | Original Xbox **EUR/PAL** release: `default.xbe` SHA-1 `1126266F440762D00303760C23990C3278025797`, Title ID `5454009B`, 50 Hz PAL pacing, `bik_pal` movies. NTSC/USA ports target a different XBE, region, and hash. |
| **Build approach** | Both `Warriors.exe` (host) and `Warriors.dll` (recompiled game code) are built from source in one tree. The release archive ships the source-built host and tooling, not an unmodified prebuilt host; `Warriors.dll` is built locally from your own XBE. |
| **PC controls and UI** | Explicit `F1` gameplay mouse-look capture (`Esc` frees the cursor), `LMB` attack, `RMB` lock-on/aim, `WASD` movement, mouse-driven menus, and a toggleable ImGui key/mouse overlay (`F4`), instead of bare gamepad-style mappings. |

- **`Matt-code-d/TheWarriorsRecomp`** — upstream EUR base (v0.1.5-alpha). It has initial keyboard/mouse input, but not this explicit PC layout, mouse-driven menus, or ImGui overlay.
- **`Antriksh1984/TheWarriors-XBERecomp`** — targets the NTSC/USA XBE, so it uses a different region and hash.
- **HLE/runtime projects** — run the Xbox image through an emulation or runtime layer; they are not static recompilation.

## Technical notes

### Host build

`Warriors.exe` is built from the source in this repository. The clean Ninja build completed **491 of 491 steps with 0 errors**. There were 77 compiler warning lines, all in bundled third-party code (Dear ImGui 72, SDL3 5); the host, SDK runtime, PC layer, and generated game-code units had none.

| Module | Bytes | SHA-256 |
|---|---:|---|
| `Warriors.exe` (shipped in the host archive) | 5,350,912 | `71b1296bad4428456793624463f64b59dc80062e24361fb84f303c2733a8ffa3` |
| `Warriors.dll` (clean development build, not shipped) | 15,513,088 | `ebe9cb991ff189f3f17512114b1e7cef940ab2a8c42c62cf584f713f38f6319c` |

The release archive's own checksum is in `SHA256SUMS.txt` on the [v0.1.1 release page](https://github.com/neck0l/warriors-recomp/releases/tag/v0.1.1).

### From-source build and toolchain fixes

The clean build used CMake 4.4.4 + Ninja with Clang 22.1.0-rc3 / LLD 22.1.0 and MSVC 14.44 / Windows SDK 10.0.26100 libraries. Three fixes were needed with the slim upstream compiler bundle:

- A small `llvm-ar.bat` shim forwards CMake's archiver calls to MSVC `lib.exe` (otherwise `CMAKE_AR-NOTFOUND`).
- Matching LLVM 22.1.0-rc3 `clang/lib/Headers` were placed in the compiler's resource directory so builtin headers such as `immintrin.h` resolve.
- `clang_rt.builtins-x86_64.lib` from the MSVC toolchain was linked through the standard-library flags for compiler-lowered builtins.

With Visual Studio's Clang component installed, `warriors-recomp\build.bat` is the normal source build route. Full commands and results are in [docs/BUILDING.md](docs/BUILDING.md).

Code generation for the EUR `default.xbe` (title `5454009B`, entry `00347897`, kernel thunk `0040FB20`) mapped 27,262 functions across 128 partitions. The 621 unimplemented-instruction trap sites are all in library sections; none are in `.text`.

### Ghidra and symbols

`warriors-recomp/config/game.toml` is the upstream `xbe_symbols` configuration for the EUR XBE (XDK 5849): addresses, sections, and symbol names, with no game code. Static analysis for the port used Ghidra 12.2 with an Xbox XBE loader and `xb_symbol_database` v4.0.166; the SDK also includes `xbe2pe.py` to export a flat PE for Ghidra. Game hooks live in `warriors-recomp/src/game/`; the overlay is in `warriors-recomp/src/common/pc_overlay.cpp`.

### Verification snapshot

- **Clean-built runtime:** D3D12 on an AMD Radeon RX 7900 XTX, PAL 50 Hz (`VBlank display=50 Hz`, steady samples 50.0–50.2 Hz), `XC_LANGUAGE=1`, 0 error lines in 756 log lines.
- **Input traces:** `LMB -> X light attack` at 47.081 s and `RMB -> RT target/lock-on` at 48.160 s after F1 capture at 43.347 s.
- **Audio:** DirectSound mixing nonzero in 59 of 90 samples in the final session (max peak 0.1148) and 58 of 106 in the extended tutorial session (max peak 0.3304). Log-level check only.
- **Host-only first run:** the release layout with no DLL built `Warriors.dll` locally from the ISO in about 19 seconds (129 generated units, 16 at a time), logged 0 errors and 0 compile warnings, reached D3D12 with the overlay active, and exited cleanly.

### Bring your own disc and license boundary

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated. The repository and release archive contain **no ISO, XBE, WAD, BIK, XWB/XSB audio, extracted game files, generated C++, or `Warriors.dll`**. The host archive contains the MIT-licensed host, compiler tooling, runtime DLLs, and notices only; `Warriors.dll` is built on your machine from your own legally obtained European Xbox dump.

Source is MIT-licensed, derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at `ab1d106` (Copyright 2026 Matt-code-d / Matteo Santoro), with PC input/overlay changes by neck0l. The recompiler runtime is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT). See [LICENSE](LICENSE), [LICENSES.md](LICENSES.md), [docs/PROVENANCE.md](docs/PROVENANCE.md), and [warriors-recomp/sdk/THIRD_PARTY.txt](warriors-recomp/sdk/THIRD_PARTY.txt).

### Removing the port

Delete the extracted folder. Nothing is installed to the registry or as a service; saves are in `hdd\` inside that folder. After a successful build, `compiler\` can be deleted if you do not plan to rebuild `Warriors.dll`.
