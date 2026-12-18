# The Warriors Recomp

**Alpha / experimental (v0.1.2).** A native Windows recompilation of *The Warriors* (original Xbox, European disc) with a real keyboard + mouse layer, on-screen PC prompts, and a host built from source. Bring your own legally obtained EUR copy. Expect rough edges, visual/audio quirks, and unfinished alpha-era areas.

![The Warriors title screen with the PC menus overlay](docs/media/01-title-and-menus.png)
*Title screen (v0.1.2 candidate smoke capture, overlay already auto-hidden). PRESS START now reads PRESS ENTER; the overlay shows for 10 seconds at startup and F4 brings it back.*

![Coney Island tutorial with the rewritten prompt and WASD highlighted](docs/media/02-coney-island.png)
*Coney Island tutorial: the game prompt is rewritten to "Use WASD to move. Move into the yellow marker." and WASD highlights while moving.*

![LMB attack in the Coney Island tutorial](docs/media/03-lmb-attack.png)
*LMB is light attack (X); the player is mid-punch at the tutorial marker.*

![RMB held, overlay turns gold with LOCK-ON / AIM and highlights RMB](docs/media/04-rmb-lock-on.png)
*Holding RMB locks on / aims (RT); the overlay header and border turn gold and the target ring appears.*

![PC controls reference](docs/media/05-pc-controls.png)
*Menus use Enter for OK and Backspace for back. Gameplay captures the mouse with F1. The overlay shows for 10 seconds at startup, then auto-hides; F4 toggles it anytime.*

![Build pipeline diagram](docs/media/06-build-pipeline.png)
*What ships and what stays local. The host archive contains no game code or game data.*

## Download and run

1. Download **[Warriors-v0.1.2-host.zip](https://github.com/neck0l/warriors-recomp/releases/download/v0.1.2/Warriors-v0.1.2-host.zip)** and extract the whole archive. Keep `compiler\` beside `Warriors.exe`.
2. Put your legally obtained European disc image in `assets\` (for example `assets\Warriors_EUR.iso`). Extracted EUR files containing `default.xbe` also work.
3. Double-click **`Warriors.exe`**. On first launch it reads `default.xbe` from your dump, builds `Warriors.dll` on your PC, and shows a progress window. Press **Enter** or click **Start** when *The game is ready* appears.

No installer, launcher, account, or .NET runtime is needed. The archive has no `Warriors.dll`, no generated C++, and no game data. The first build took about 20 seconds on the test machine; allow a few minutes on a slower CPU. Keep roughly 1 GB free for the local build.

The PC overlay appears for **10 seconds** at startup, then hides automatically. Press **F4** to show or hide it at any time.

## Controls

Press **F1** once you are in the world to capture the mouse. **Esc** or **F1** frees the cursor. **F4** toggles the overlay.

| Input | Gameplay (mouse captured) |
|---|---|
| Mouse | Look / turn camera |
| **W A S D** | Move |
| **LMB** | Attack — X light attack |
| **RMB** (hold) | Lock-on / aim — RT target |
| **F1** | Toggle mouse capture |
| **Esc** | Free the cursor |
| **F4** | Toggle on-screen overlay |
| Space | Action — jump, climb, mug, steal (Y) |
| E | Grab / throw (B) |
| R or middle mouse | Heavy attack / charge (A) |
| Shift | Sprint / let go of target (LT) |
| F / Q / Z | Block / white / both triggers |
| C / V | Commands / camera centre (stick clicks) |
| Enter / Tab | Pause / back |

**Menus (cursor free):** **Enter** confirms (OK) and starts at the title prompt, **Backspace** goes back, arrow keys navigate, the wheel scrolls lists, Space also confirms, and mouse clicks work where the game accepts them.

If a setup or pause screen asks for **A** while the overlay says `PC GAMEPLAY`, press **Esc**, confirm with Enter or Space, then press **F1** again.

## Notes and known quirks

- **Overlay and settings.** `settings.toml` beside the exe exposes `mouse_sensitivity` (0.1–5.0), `pc_hints`, `pc_overlay_seconds` (default `10.0`; `0` keeps the overlay on until F4), `keyboard_controls`, and `fps_cap`. Leave `fps_cap = 50` for European PAL timing.
- **What was tested.** A clean v0.1.2 candidate smoke run covered boot, `PRESS ENTER`, 10-second overlay auto-hide (logged once at 10.382 s), F4 show/hide toggles, profile flow, the Coney Island tutorial prompt, F1 raw mouse-look, WASD movement, LMB attack, RMB lock-on, Esc release, and a clean exit. Full mission completion, minigames, multi-hour sessions, and audio by ear were not tested.
- **Final menu tweak.** The last change makes Enter confirm (OK) and Backspace go back in menus, with `[Enter] ok` / `[Backspace] back` prompts. It was compiled cleanly into the final binaries below, but was **not** re-run in-game after that change; manual verification is pending.
- **In-game text and bindings.** Tutorial hints, button tags, menu glyphs, and controller-disconnect prompts are rewritten at draw time to PC keys. Legacy PS2 save copy and baked non-text art are not rewritten. Bindings are fixed in this build; there is no rebinding screen.
- **Audio and visuals.** Still alpha underneath: some light coronas and audio polish differ from the Xbox original. PAL 50 Hz pacing and DirectSound mixing were checked in logs, not by listening.
- **Antivirus warnings.** The exe is unsigned, and building a DLL on first launch can look suspicious to heuristic scanners. Source is in this repository; the host-only archive is the official download.
- **Save data and logs.** Profiles live in `hdd\` beside the exe. Logs are in `logs\warriors.log`; a failed first build also writes `logs\compile.log`. Delete `Warriors.dll` and `compiler\work\` to force a rebuild.

## How this differs from other ports

Checked 2026-12-18. **Unchecked** means not audited here, not a claim about current upstream state.

| Project | Base / version | Build / host pipeline | EUR/PAL/audio | Controls / UI |
|---|---|---|---|---|
| **This repo (v0.1.2, alpha/experimental)** | Derived from `Matt-code-d/TheWarriorsRecomp` `ab1d106` (v0.1.5-alpha EUR), plus the local PC layer | `Warriors.exe` and `Warriors.dll` built from source in one CMake/Ninja tree; Clang 22.1.0-rc3 + LLD 22.1.0 with an `llvm-ar` shim to MSVC `lib.exe`, matching LLVM resource headers, and `clang_rt.builtins-x86_64`; release archive ships the source-built host and tooling, no DLL | EUR `default.xbe` SHA-1 `1126266F440762D00303760C23990C3278025797`, Title ID `5454009B`; 50 Hz PAL pacing; `bik_pal`; DirectSound/XAudio2 mixing log-verified, not listened to | F1 capture / Esc release, LMB attack, RMB lock-on/aim, WASD, Enter/Backspace menus, rewritten in-game PC prompts, toggleable ImGui overlay (10 s startup, then F4) |
| **`Matt-code-d/TheWarriorsRecomp`** | Starting reference snapshot, v0.1.5-alpha EUR, head `ab1d106` at check; not a one-for-one description of this repo | Upstream source/build scripts and alpha package; this repo's clean from-source host build, toolchain fixes, and host-only release layout are local | Same EUR target family; v0.1.5-alpha is alpha with known graphics/audio polish gaps. No newer commits or releases on upstream main at check; other branches or forks **unchecked** | Initial keyboard/mouse support exists upstream; this explicit layout, Enter/Backspace mouse menus, prompt rewriting, and ImGui overlay are local additions. Other upstream input work **unchecked** |
| **`TGP482/XboxXBERecomp` / SDK forks** | SDK here is the copy vendored in the `ab1d106` tree; TGP482 main `9fe39bb` (MIT) checked 2026-12-18, diff against this copy **unchecked** | Host, SDK, and `src/game` hooks are coupled; treat other forks as separate branches, not raw drop-in equivalents | Renderer/audio/timing follow each fork's SDK, D3D12/XAudio2/DirectSound path, and game hooks; newer TGP482 work is not claimed merged here; other forks' audio **unchecked** | No shared PC input/overlay contract across forks; F1/RMB/F4 behavior here is local |
| **`Antriksh1984/TheWarriors-XBERecomp`** | Separate project, v0.2.0-alpha, head `1d0c8c7` checked 2026-12-18 | Also static recompilation; builds `Warriors.dll` on first start; how its shipped host was produced **unchecked** | NTSC/USA `default.xbe` SHA-1 `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`, not EUR `1126266F...`; not the 50 Hz `bik_pal` target. Audio/timing internals **unchecked** | Its README lists mouse camera, key prompts, remapping, and an F10 settings panel; different from this F1/LMB/RMB/F4 overlay. Detailed behavior **unchecked** |

- **Other NTSC/USA builds:** different region and XBE hash, not the EUR `5454009B` 50 Hz `bik_pal` path; pipelines, audio, controls, and licenses **unchecked**.
- **HLE/runtime projects:** run the Xbox image through an emulation or runtime layer rather than ahead-of-time static recompilation; region, audio, control, and license details **unchecked**.
- **Licensing here:** MIT source (upstream Matt-code-d MIT and SDK MIT/third-party notices), with no ISO, XBE, WAD, BIK, XWB/XSB, generated C++, or `Warriors.dll` in the repo or host archive; bring your own legally obtained EUR disc. `Antriksh1984/TheWarriors-XBERecomp` has no GitHub-recognized license file (checked 2026-12-18), and its README says no game assets or code ship; its exact terms and other projects' terms are **unchecked**.

## Technical notes

### Host build

`Warriors.exe` is built from the source in this repository. The clean Ninja build completed **492 of 492 steps with 0 errors**. There were 77 compiler warning lines, all in bundled third-party code (Dear ImGui 72, SDL3 5); the host, SDK runtime, PC layer, and generated game-code units had none.

| Module | Bytes | SHA-256 |
|---|---:|---|
| `Warriors.exe` (shipped in the host archive) | 5,436,928 | `9662189689c75434a91223b41f8019085b1bae30aaaaf39e284c4245f27835cd` |
| `Warriors.dll` (clean development build, not shipped) | 15,513,088 | `94ec276e02a8ba7df9b9d53349db0e1ad1d04dbfc3380999efa679edf5510da7` |

The release archive's own checksum is in `SHA256SUMS.txt` on the [v0.1.2 release page](https://github.com/neck0l/warriors-recomp/releases/tag/v0.1.2).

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

- **v0.1.2 candidate smoke (immediately before the final Enter/Backspace menu tweak; binaries `598f032f…` / `ef0d0471…`):**
  - D3D12 on an AMD Radeon RX 7900 XTX, `XC_LANGUAGE=1`, 919 log lines, **0 error-like lines**, clean exit code 0.
  - Title prompt rewritten `PRESS START -> PRESS ENTER` at 20.321 s; overlay auto-hid once at 10.382 s after 10.0 s; F4 logged shown → hidden → shown at 25.020 / 26.154 / 27.286 s.
  - Coney Island tutorial prompt rewritten to `Use WASD to move. Move into the yellow marker.` at 46.041 s; F1 captured the mouse at 47.883 s; 52 raw input events and 25 look conversions (raw `600` → stick `32767`, raw `-600` → stick `-32767`); camera image diff 10.441; WASD movement image diff 10.272; LMB and RMB traces fired; Esc released the cursor at 55.774 s.
  - PAL timing median 50.0 Hz (last five samples 50.0, 43.6, 50.2, 50.0, 50.2); DirectSound mix nonzero in 58 of 100 samples (max peak 0.1041). Log-level check only.
- **Final binaries:** the clean rebuild after that smoke adds only the Enter-confirm / Backspace-back menu mapping and label changes; it was not re-run in-game here (manual check pending).
- **Host-only first run:** the host archive layout with no DLL was validated on v0.1.1 (built `Warriors.dll` locally from the ISO in about 19 seconds, 129 generated units, 0 errors/warnings, reached D3D12 and exited cleanly). v0.1.2 uses the same compiler/layout with the updated host exe.

### Bring your own disc and license boundary

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated. The repository and release archive contain **no ISO, XBE, WAD, BIK, XWB/XSB audio, extracted game files, generated C++, or `Warriors.dll`**. The host archive contains the MIT-licensed host, compiler tooling, runtime DLLs, and notices only; `Warriors.dll` is built on your machine from your own legally obtained European Xbox dump.

Source is MIT-licensed, derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at `ab1d106` (Copyright 2026 Matt-code-d / Matteo Santoro), with PC input/overlay changes by neck0l. The recompiler runtime is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT). See [LICENSE](LICENSE), [LICENSES.md](LICENSES.md), [docs/PROVENANCE.md](docs/PROVENANCE.md), and [warriors-recomp/sdk/THIRD_PARTY.txt](warriors-recomp/sdk/THIRD_PARTY.txt).

### Removing the port

Delete the extracted folder. Nothing is installed to the registry or as a service; saves are in `hdd\` inside that folder. After a successful build, `compiler\` can be deleted if you do not plan to rebuild `Warriors.dll`.
