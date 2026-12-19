# The Warriors Recomp

![The Warriors Recomp roadmap: v0.1.4 released, planned USA game dump support, with milestones for Quick Save / Quick Load, Graphics & Rendering, Audio Fixes, 100% Code Coverage, and Native Playability](docs/assets/roadmap-banner-v014.png)

**Roadmap:** [ROADMAP.md](ROADMAP.md) — v0.1.4 is released, Quick Save / Quick Load is in progress on `exp/savestate`, and the remaining milestones are tracked there.

**Coverage:** [Library & Recomp Coverage Progress](https://neck0l.github.io/warriors-recomp/) — tracked module file and line counts, commit/tag/release snapshot, and explicit `untracked` coverage status. Per-library coverage is untracked until a measured manifest is committed; see [ROADMAP.md](ROADMAP.md#library--recomp-coverage-progress).

[![Recompiled: 27,262 functions mapped · Coverage measurement: untracked](docs/dashboard/data/overall-progress.svg)](https://neck0l.github.io/warriors-recomp/)

**Recompilation & coverage:** [Recompiled: 27,262 functions mapped · Coverage measurement: untracked](https://neck0l.github.io/warriors-recomp/). Recompiled code exists; per-module measured coverage is not yet tracked because no measured coverage manifest is committed. The 0–100% bar fills only when a real manifest is committed; no percentage is shown while coverage is untracked.

<table>
  <tr>
    <td><a href="docs/media/01-title-and-menus.png"><img src="docs/assets/thumbs/01-title-and-menus.jpg" width="150" alt="Title screen with the PC menus overlay"></a></td>
    <td><a href="docs/media/02-coney-island.png"><img src="docs/assets/thumbs/02-coney-island.jpg" width="150" alt="Coney Island tutorial with the rewritten WASD prompt"></a></td>
    <td><a href="docs/media/03-lmb-attack.png"><img src="docs/assets/thumbs/03-lmb-attack.jpg" width="150" alt="LMB light attack in the Coney Island tutorial"></a></td>
    <td><a href="docs/media/04-rmb-lock-on.png"><img src="docs/assets/thumbs/04-rmb-lock-on.jpg" width="150" alt="RMB lock-on overlay with the target ring"></a></td>
    <td><a href="docs/media/05-pc-controls.png"><img src="docs/assets/thumbs/05-pc-controls.jpg" width="150" alt="PC controls reference"></a></td>
  </tr>
</table>

**Alpha / experimental (v0.1.4).** A native Windows recompilation of *The Warriors* (original Xbox, European disc) with a keyboard and mouse layer, rewritten PC prompts, and a host built from source. Bring your own legally obtained EUR copy. Support for the North American (USA) Xbox dump is planned, not yet implemented. Expect rough edges, visual and audio quirks, and unfinished alpha-era areas.

![Build pipeline diagram](docs/media/06-build-pipeline.png)
*What ships and what stays local. The host archive contains no game code or game data.*

## Download and run

1. Download **[Warriors-v0.1.4-host.zip](https://github.com/neck0l/warriors-recomp/releases/download/v0.1.4/Warriors-v0.1.4-host.zip)** and extract the whole archive. Keep `compiler\` beside `Warriors.exe`.
2. Put your legally obtained European disc image in `assets\` (for example `assets\Warriors_EUR.iso`). Extracted EUR files containing `default.xbe` also work.
3. Double-click **`Warriors.exe`**. On first launch it reads `default.xbe` from your dump, builds `Warriors.dll` on your PC, and shows a progress window. Press **Enter** or click **Start** when *The game is ready* appears.

No installer, launcher, account, or .NET runtime is needed. The archive has no `Warriors.dll`, no generated C++, and no game data. The first build took about 20 seconds on the test machine; allow a few minutes on a slower CPU. Keep roughly 1 GB free for the local build.

The PC overlay appears for **10 seconds** at startup, then hides automatically. Press **F4** to show or hide it at any time.

## Controls

The mouse is captured automatically when the game window is focused and you are in 3D gameplay. In active 3D gameplay, **Esc** frees the cursor and opens the pause/objectives/options menu. **F1** toggles mouse capture; outside active gameplay, **Esc** only frees the cursor. **Enter** is reserved for menus and the title prompt: it confirms (OK) and starts at `PRESS ENTER`, but in active 3D gameplay it does not send Start or confirm actions. **Backspace** goes back. If the window loses focus, capture is released and pending look, wheel, and E input is cleared. **F4** toggles the overlay.

| Input | Gameplay (mouse captured) |
|---|---|
| Mouse | Look / turn camera |
| **W A S D** | Move |
| **LMB** | Attack — X light attack |
| **RMB** (hold) | Lock-on / aim — RT target |
| **F1** | Toggle mouse capture |
| **Esc** | Free the cursor and open the pause/objectives/options menu |
| **F4** | Toggle on-screen overlay |
| Space | Action — jump, climb, mug, steal (Y) |
| E | Grab / throw (B). During a live `Get Weapon`, `Swap Weapons`, `Steal`, or `$20 For Flash` prompt, E acts as Y for that press and the prompt shows `[E]`. |
| R or middle mouse | Heavy attack / charge (A) |
| Shift | Sprint / let go of target (LT) |
| F / Q / Z | Block / white / both triggers |
| C / V | Commands / camera centre (stick clicks) |
| Tab | Back |

**Menus (cursor free):** **Enter** confirms (OK) and starts at the title prompt, **Backspace** goes back, arrow keys navigate, the wheel scrolls lists, Space also confirms, and mouse clicks work where the game accepts them.

If a setup or pause screen asks for **A** while the overlay says `PC GAMEPLAY`, press **Esc**, confirm with Enter or Space, then press **F1** again.

## Notes and known quirks

- **Overlay and settings.** `settings.toml` beside the exe exposes `mouse_sensitivity` (0.1–5.0), `pc_hints`, `pc_overlay_seconds` (default `10.0`; `0` keeps the overlay visible until F4), `keyboard_controls`, and `fps_cap`. Leave `fps_cap = 50` for European PAL timing.
- **What was tested in v0.1.4.** A clean extraction of the host archive with no DLL built `Warriors.dll` locally in 18.4 s (267 files, 201.4 MB in `compiler\work\Warriors\`; 0 compile-log errors). The scripted smoke run reached the title prompt, completed the fresh-profile flow to the Coney Island tutorial, and verified the pause-menu changes: Enter in active 3D gameplay did not open or confirm the pause menu; Esc freed the cursor and opened the pause menu; Backspace returned to gameplay and re-engaged automatic capture; Esc followed by Enter confirmed in the pause menu and returned to gameplay; a second Enter in gameplay still did not open the menu. The log had 1,333 lines and 0 error-like lines, with clean `Exit (0)`. Full missions, minigames, multi-hour sessions, and audio by ear were not tested. Earlier v0.1.3 smoke details remain in [docs/BUILDING.md](docs/BUILDING.md).
- **E context limitation.** The E remap follows the live HUD action prompt (`Get Weapon`, `Swap Weapons`, `Steal`, `$20 For Flash`, plus localized labels). It does not read `player + 0x600` directly. Unlabelled ground pickups handled only by the `CfgPickupIsAction` fallback may still require Space. Live pickup, steal, and Flash-buy states were not manually verified in v0.1.3 or v0.1.4.
- **Flash prompt wording and status.** Flash-use prompts now name Right Arrow and no longer show the contradictory `([Left])` tag. The fix compiled cleanly but was not exercised live in the hurt/dealer state in v0.1.3 or v0.1.4.
- **Car-radio mouse assist.** Not included in v0.1.4. The active unscrew state was not pinned, so mouse-rotation assist is quarantined; existing WASD input is unchanged.
- **In-game text and bindings.** Tutorial hints, button tags, menu glyphs, and controller-disconnect prompts are rewritten at draw time to PC keys. Legacy PS2 save copy and baked non-text art are not rewritten. Bindings are fixed in this build; there is no rebinding screen.
- **Audio and visuals.** Still alpha underneath: some light coronas and audio polish differ from the Xbox original. PAL 50 Hz pacing and DirectSound mixing were checked in logs, not by listening.
- **Antivirus warnings.** The exe is unsigned, and building a DLL on first launch can look suspicious to heuristic scanners. Source is in this repository; the host-only archive is the official download.
- **Save data and logs.** Profiles live in `hdd\` beside the exe. Logs are in `logs\warriors.log`; a failed first build also writes `logs\compile.log`. Delete `Warriors.dll` and `compiler\work\` to force a rebuild.

## How this differs from other ports

Checked 2026-12-18. **Unchecked** means not audited here, not a claim about current upstream state.

| Project | Base / version | Build / host pipeline | EUR/PAL/audio | Controls / UI |
|---|---|---|---|---|
| **This repo (v0.1.4, alpha/experimental)** | Derived from `Matt-code-d/TheWarriorsRecomp` `ab1d106` (v0.1.5-alpha EUR), plus the local PC layer | `Warriors.exe` and `Warriors.dll` built from source in one CMake/Ninja tree; Clang 22.1.0-rc3 + LLD 22.1.0 with an `llvm-ar` shim to MSVC `lib.exe`, matching LLVM resource headers, and `clang_rt.builtins-x86_64`; release archive ships the source-built host and tooling, no DLL | EUR `default.xbe` SHA-1 `1126266F440762D00303760C23990C3278025797`, Title ID `5454009B`; 50 Hz PAL pacing; `bik_pal`; DirectSound/XAudio2 mixing log-verified, not listened to | Auto capture in focused 3D gameplay with Esc pause menu and F1 capture, LMB attack, RMB lock-on/aim, WASD, Enter/Backspace menus with Enter reserved in gameplay, context E for pickup/steal/Flash buy, rewritten PC prompts, toggleable ImGui overlay (10 s startup, then F4); car-radio mouse assist quarantined |
| **`Matt-code-d/TheWarriorsRecomp`** | Starting reference snapshot, v0.1.5-alpha EUR, head `ab1d106` at check; not a one-for-one description of this repo | Upstream source/build scripts and alpha package; this repo's clean from-source host build, toolchain fixes, and host-only release layout are local | Same EUR target family; v0.1.5-alpha is alpha with known graphics/audio polish gaps. No newer commits or releases on upstream main at check; other branches or forks **unchecked** | Initial keyboard/mouse support exists upstream; this explicit layout, Enter/Backspace mouse menus, prompt rewriting, and ImGui overlay are local additions. Other upstream input work **unchecked** |
| **`TGP482/XboxXBERecomp` / SDK forks** | SDK here is the copy vendored in the `ab1d106` tree; TGP482 main `9fe39bb` (MIT) checked 2026-12-18, diff against this copy **unchecked** | Host, SDK, and `src/game` hooks are coupled; treat other forks as separate branches, not raw drop-in equivalents | Renderer/audio/timing follow each fork's SDK, D3D12/XAudio2/DirectSound path, and game hooks; newer TGP482 work is not claimed merged here; other forks' audio **unchecked** | No shared PC input/overlay contract across forks; F1/RMB/F4 behavior here is local |
| **`Antriksh1984/TheWarriors-XBERecomp`** | Separate project, v0.2.0-alpha, head `1d0c8c7` checked 2026-12-18 | Also static recompilation; builds `Warriors.dll` on first start; how its shipped host was produced **unchecked** | NTSC/USA `default.xbe` SHA-1 `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`, not EUR `1126266F...`; not the 50 Hz `bik_pal` target. Audio/timing internals **unchecked** | Its README lists mouse camera, key prompts, remapping, and an F10 settings panel; different from this F1/LMB/RMB/F4 overlay. Detailed behavior **unchecked** |

- **Other NTSC/USA builds:** different region and XBE hash, not the EUR `5454009B` 50 Hz `bik_pal` path; pipelines, audio, controls, and licenses **unchecked**.
- **HLE/runtime projects:** run the Xbox image through an emulation or runtime layer rather than ahead-of-time static recompilation; region, audio, control, and license details **unchecked**.
- **Licensing here:** MIT source (upstream Matt-code-d MIT and SDK MIT/third-party notices), with no ISO, XBE, WAD, BIK, XWB/XSB, generated C++, or `Warriors.dll` in the repo or host archive; bring your own legally obtained EUR disc. `Antriksh1984/TheWarriors-XBERecomp` has no GitHub-recognized license file (checked 2026-12-18), and its README says no game assets or code ship; its exact terms and other projects' terms are **unchecked**.

## Technical notes

### Host build

`Warriors.exe` is built from the source in this repository. The clean Ninja build completed **494 of 494 steps with 0 errors**. There were 77 compiler warning lines, all in bundled third-party code (Dear ImGui 72, SDL3 5). The host, SDK runtime, PC layer, and generated game-code units had none.

| Module | Bytes | SHA-256 |
|---|---:|---|
| `Warriors.exe` (shipped in the host archive) | 5,451,264 | `0f44bd125a903ebb71dfd14eb74fd4a5c7ff191c60db8094d1ecf5652ed21306` |
| `Warriors.dll` (clean development build, not shipped) | 15,513,600 | `261ac7f0109d246be67184d49d9099666e27684d20527f6360218b3d849208f6` |

The release archive's checksum is in `SHA256SUMS.txt` on the [v0.1.4 release page](https://github.com/neck0l/warriors-recomp/releases/tag/v0.1.4).

### From-source build and toolchain fixes

The clean build used CMake 4.4.4 + Ninja with Clang 22.1.0-rc3 / LLD 22.1.0 and MSVC 14.44 / Windows SDK 10.0.26100 libraries. Three fixes were needed with the slim upstream compiler bundle:

- A small `llvm-ar.bat` shim forwards CMake's archiver calls to MSVC `lib.exe` (otherwise `CMAKE_AR-NOTFOUND`).
- Matching LLVM 22.1.0-rc3 `clang/lib/Headers` were placed in the compiler's resource directory so builtin headers such as `immintrin.h` resolve.
- `clang_rt.builtins-x86_64.lib` from the MSVC toolchain was linked through the standard-library flags for compiler-lowered builtins.

With Visual Studio's Clang component installed, `warriors-recomp\build.bat` is the normal source build route. Full commands and results are in [docs/BUILDING.md](docs/BUILDING.md).

Code generation for the EUR `default.xbe` (title `5454009B`, entry `00347897`, kernel thunk `0040FB20`) mapped 27,262 functions across 128 partitions. The 621 unimplemented-instruction trap sites are all in library sections; none are in `.text`.

### Recompilation snapshot

Verified build statistics from the v0.1.4 clean build, recorded in [docs/recompilation-manifest.json](docs/recompilation-manifest.json). These are recompilation counts, not a coverage percentage.

- **Target:** EUR Xbox, Title ID `5454009B`, EUR XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`.
- **Code generation:** **27,262 mapped functions** across **128 partitions**, **191 SEH functions**, and **3 EH continuations**.
- **Trap sites:** **621 unimplemented-instruction trap sites**, all in library sections; **0 in `.text`**.
- **Coverage measurement:** untracked. No measured per-module coverage manifest is committed, so no coverage percentage is shown.

### Ghidra and symbols

`warriors-recomp/config/game.toml` is the upstream `xbe_symbols` configuration for the EUR XBE (XDK 5849): addresses, sections, and symbol names, with no game code. Static analysis for the port used Ghidra 12.2 with an Xbox XBE loader and `xb_symbol_database` v4.0.166; the SDK also includes `xbe2pe.py` to export a flat PE for Ghidra. Game hooks live in `warriors-recomp/src/game/`; the overlay is in `warriors-recomp/src/common/pc_overlay.cpp`.

### Verification snapshot

- **v0.1.4 clean build and clean-archive smoke (final binaries):**
  - Clean build: 494 of 494 steps, 0 errors, 77 third-party warning lines; 27,262 mapped functions, 621 unimplemented-instruction traps, none in `.text`. Modules: `Warriors.exe` 5,451,264 bytes SHA-256 `0f44bd125a903ebb71dfd14eb74fd4a5c7ff191c60db8094d1ecf5652ed21306`; `Warriors.dll` (not shipped) 15,513,600 bytes SHA-256 `261ac7f0109d246be67184d49d9099666e27684d20527f6360218b3d849208f6`.
  - The clean extracted `Warriors-v0.1.4-host.zip` (no DLL, no `hdd`, no `logs`) built `Warriors.dll` locally in 18.36 s: 267 files (201.4 MB) under `compiler\work\Warriors\`, `logs\compile.log` 40 lines with 0 errors/warnings, `warriors.log` 1,333 lines with 0 error-like lines. It reached the title prompt, created a fresh profile, and entered the Coney Island tutorial.
  - Pause-menu input smoke on that extracted archive: Enter in active 3D gameplay produced no Esc/menu log, no `Enter -> A (menu confirm/OK)` trace, and no capture change; Esc logged `pc: Esc -> in-game menu (Start pulse, cursor free)` and released the cursor; Backspace returned to gameplay and re-engaged automatic capture; Esc followed by Enter logged the menu confirm trace and returned to gameplay; a second Enter in gameplay still produced no Esc pulse. Window close logged `Exit (0)`.
  - Not exercised live in v0.1.4: Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame, full missions, minigames, long sessions, audio by ear. Earlier v0.1.3 smoke is kept below.
- **Earlier v0.1.3 clean build and smoke (final binaries):**
  - Clean build: 494 of 494 steps, 0 errors, 77 third-party warning lines; 27,262 mapped functions, 621 unimplemented-instruction traps, none in `.text`.
  - Scripted boot, menu, and tutorial run on the final binaries. Overlay auto-hid at 10.5 s, Enter advanced the title/menu/profile flow, and the tutorial prompt rewrote to `Use WASD to move. Move into the yellow marker.`
  - Automatic capture engaged on entering 3D gameplay. Synthetic `WM_ACTIVATE(WA_INACTIVE)` and `WM_KILLFOCUS` released capture and logged cleared pending input. Esc freed the cursor and paused auto-capture; F1 recaptured the mouse. Process exited cleanly (`Exit (0)`), with 952 log lines and 0 error-like lines.
  - Not exercised live in v0.1.3: Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame, full missions, minigames, long sessions, and audio by ear. Log: `out\v013\test_run\logs\warriors.log` in the build workspace; not in Git.
- **Earlier v0.1.2 smoke (shared mouse-look/action code):** candidate build `598f032f…` / `ef0d0471…` verified F1 raw mouse-look (52 raw events, camera diff 10.441), WASD movement diff 10.272, LMB/RMB traces, RMB lock-on overlay, PAL timing median 50.0 Hz, and DirectSound mixing nonzero in 58 of 100 samples (max peak 0.1041, log-level only). That smoke ran immediately before the final Enter/Backspace menu mapping change.
- **Host-only first run:** the host archive layout with no DLL was validated on v0.1.1 (built `Warriors.dll` locally from the ISO in about 19 seconds, 129 generated units, 0 errors and warnings, reached D3D12, exited cleanly) and again on the v0.1.4 archive above (18.36 s, 267 work files, 0 compile errors, reached the tutorial in a clean extraction).

### Bring your own disc and license boundary

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated. The repository and release archive contain **no ISO, XBE, WAD, BIK, XWB/XSB audio, extracted game files, generated C++, or `Warriors.dll`**. The host archive contains the MIT-licensed host, compiler tooling, runtime DLLs, and notices only; `Warriors.dll` is built on your machine from your own legally obtained European Xbox dump.

Source is MIT-licensed, derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at `ab1d106` (Copyright 2026 Matt-code-d / Matteo Santoro), with PC input/overlay changes by neck0l. The recompiler runtime is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT). See [LICENSE](LICENSE), [LICENSES.md](LICENSES.md), [docs/PROVENANCE.md](docs/PROVENANCE.md), and [warriors-recomp/sdk/THIRD_PARTY.txt](warriors-recomp/sdk/THIRD_PARTY.txt).

### Removing the port

Delete the extracted folder. Nothing is installed to the registry or as a service; saves are in `hdd\` inside that folder. After a successful build, `compiler\` can be deleted if you do not plan to rebuild `Warriors.dll`.

### Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for change scope, verification expectations, artifact hygiene, and release conventions.
