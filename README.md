# The Warriors Recomp

![The Warriors Recomp roadmap: v0.2.0 released with Quick Save / Quick Load, planned USA game dump support, with milestones for Graphics & Rendering, Audio Fixes, 100% Code Coverage, and Native Playability](docs/assets/roadmap-banner-v020.png)

**Roadmap:** [ROADMAP.md](ROADMAP.md) — v0.2.0 is released with Quick Save / Quick Load (F5/F6), and the remaining milestones are tracked there.

**Coverage:** [Library & Recomp Coverage Progress](https://neck0l.github.io/warriors-recomp/) — tracked module file and line counts, commit/tag/release snapshot, and measured line coverage from [docs/coverage-manifest.json](docs/coverage-manifest.json). Eight runtime/game modules currently have measured partial coverage (65.4% of their mapped executable lines, 15,188 / 23,235); unmeasured modules stay untracked and the 100% Code Coverage milestone is still not complete. See [ROADMAP.md](ROADMAP.md#library--recomp-coverage-progress).

[![Recompiled: 27,262 functions mapped · Coverage measurement: 65.4% measured](docs/dashboard/data/overall-progress.svg)](https://neck0l.github.io/warriors-recomp/)

**Recompilation & coverage:** [Recompiled: 27,262 functions mapped · Coverage measurement: 65.4% measured](https://neck0l.github.io/warriors-recomp/). LLVM source-based line coverage on v0.2.0 main measured 15,188 of 23,235 executable lines (65.4%) across 8 of 15 tracked module groups (runtime CPU, kernel/XBE, GPU, XDK, audio, app/input, game hooks, PC layer); all eight are partial, and the remaining modules stay untracked. The overall percentage covers only the measured modules, not the whole repository; see the [coverage manifest](docs/coverage-manifest.json) for scope, commit, and method.

<table>
  <tr>
    <td><a href="docs/media/01-title-and-menus.png"><img src="docs/assets/thumbs/01-title-and-menus.jpg" width="150" alt="Title screen with the PC menus overlay"></a></td>
    <td><a href="docs/media/02-coney-island.png"><img src="docs/assets/thumbs/02-coney-island.jpg" width="150" alt="Coney Island tutorial with the rewritten WASD prompt"></a></td>
    <td><a href="docs/media/03-lmb-attack.png"><img src="docs/assets/thumbs/03-lmb-attack.jpg" width="150" alt="LMB light attack in the Coney Island tutorial"></a></td>
    <td><a href="docs/media/04-rmb-lock-on.png"><img src="docs/assets/thumbs/04-rmb-lock-on.jpg" width="150" alt="RMB lock-on overlay with the target ring"></a></td>
    <td><a href="docs/media/05-pc-controls.png"><img src="docs/assets/thumbs/05-pc-controls.jpg" width="150" alt="PC controls reference"></a></td>
  </tr>
</table>

**Alpha / experimental (v0.2.0).** A native Windows recompilation of *The Warriors* (original Xbox, European disc) with a keyboard and mouse layer, rewritten PC prompts, Quick Save / Quick Load (F5/F6), and a host built from source. Bring your own legally obtained EUR copy. Support for the North American (USA) Xbox dump is planned, not yet implemented. Expect rough edges, visual and audio quirks, and unfinished alpha-era areas.

![Build pipeline diagram](docs/media/06-build-pipeline.png)
*What ships and what stays local. The host archive contains no game code or game data.*

## Download and run

1. Download **[Warriors-v0.2.0-host.zip](https://github.com/neck0l/warriors-recomp/releases/download/v0.2.0/Warriors-v0.2.0-host.zip)** and extract the whole archive. Keep `compiler\` beside `Warriors.exe`.
2. Put your legally obtained European disc image in `assets\` (for example `assets\Warriors_EUR.iso`). Extracted EUR files containing `default.xbe` also work.
3. Double-click **`Warriors.exe`**. On first launch it reads `default.xbe` from your dump, builds `Warriors.dll` on your PC, and shows a progress window. Press **Enter** or click **Start** when *The game is ready* appears.

No installer, launcher, account, or .NET runtime is needed. The archive has no `Warriors.dll`, no generated C++, and no game data. The first build took about 33 seconds on the test machine for the resumable v0.2.0 code generator; allow a few minutes on a slower CPU. Keep roughly 1 GB free for the local build.

The PC overlay appears for **10 seconds** at startup, then hides automatically. Press **F4** to show or hide it at any time.

## Controls

The mouse is captured automatically when the game window is focused and you are in 3D gameplay. In active 3D gameplay, **Esc** frees the cursor and opens the pause/objectives/options menu. **F1** toggles mouse capture; outside active gameplay, **Esc** only frees the cursor. **Enter** is reserved for menus and the title prompt: it confirms (OK) and starts at `PRESS ENTER`, but in active 3D gameplay it does not send Start or confirm actions. **Backspace** goes back. **F5** quick-saves the game to `savestate\quick.wrs`; **F6** quick-loads it, in the same session or from the title screen after relaunching. If the window loses focus, capture is released and pending look, wheel, and E input is cleared. **F4** toggles the overlay.

| Input | Gameplay (mouse captured) |
|---|---|
| Mouse | Look / turn camera |
| **W A S D** | Move |
| **LMB** | Attack — X light attack |
| **RMB** (hold) | Lock-on / aim — RT target |
| **F1** | Toggle mouse capture |
| **Esc** | Free the cursor and open the pause/objectives/options menu |
| **F4** | Toggle on-screen overlay |
| **F5** | Quick Save to `savestate\quick.wrs` |
| **F6** | Quick Load from `savestate\quick.wrs` |
| Space | Action — jump, climb, mug, steal (Y) |
| E | Grab / throw (B). During a live `Get Weapon`, `Swap Weapons`, `Steal`, or `$20 For Flash` prompt, E acts as Y for that press and the prompt shows `[E]`. |
| R or middle mouse | Heavy attack / charge (A) |
| Shift | Sprint / let go of target (LT) |
| F / Q / Z | Block / white / both triggers |
| C / V | Commands / camera centre (stick clicks) |
| Tab | Back |

**Menus (cursor free):** **Enter** confirms (OK) and starts at the title prompt, **Backspace** goes back, arrow keys navigate, the wheel scrolls lists, Space also confirms, and mouse clicks work where the game accepts them. **F5** and **F6** work in menus and gameplay; pressing F6 at the title screen loads straight into the saved position.

If a setup or pause screen asks for **A** while the overlay says `PC GAMEPLAY`, press **Esc**, confirm with Enter or Space, then press **F1** again.

## Notes and known quirks

- **Overlay and settings.** `settings.toml` beside the exe exposes `mouse_sensitivity` (0.1–5.0), `pc_hints`, `pc_overlay_seconds` (default `10.0`; `0` keeps the overlay visible until F4), `keyboard_controls`, and `fps_cap`. Leave `fps_cap = 50` for European PAL timing. The overlay lists **F5 Quick Save** and **F6 Quick Load** chips and shows save/load status toasts for about 4 seconds even when `pc_hints` is off.
- **Quick Save / Quick Load.** **F5** writes a single quick slot, `savestate\quick.wrs` beside the exe (created on first save, overwritten each time; about 218 MB in the tested tutorial state). The emulated game pauses briefly for the in-memory capture and resumes while the snapshot is validated and written atomically; save took about 2–5 s and load about 1.7–1.8 s on the test machine (about 2.2 s save in the final clean-archive smoke). **F6** validates the whole file (magic, version, header/payload/chunk CRCs, EUR XBE identity, generated-code ABI fingerprint, chunk structure) before pausing or aborting live threads: a missing, corrupt, or mismatched file shows an error toast and leaves the live game untouched, and a failed restore quarantines saving until a valid load or restart. A valid F6 aborts and unwinds live threads, restores memory, kernel objects, threads, UDATA, clocks, GPU, and audio state transactionally, clears pending input, and resumes; F6 at the title screen loads straight into the saved gameplay. Snapshots only load with the matching build and XBE. Alpha: verified in the Coney Island tutorial only (same session and relaunch → title → F6); full missions, minigames, cutscenes, long sessions, audio by ear, and game states beyond the tutorial were not tested. Profile saves in `hdd\` are separate.
- **What was tested in v0.2.0.** A clean extraction of the host archive with no DLL (33 entries, read-only EUR assets junction) built `Warriors.dll` locally in 32.3 s (42,851,840 bytes; 267 files, 275,022,044 bytes in `compiler\work\Warriors\`; `logs\compile.log` 41 lines, 0 errors) and reached the Coney Island tutorial. F5 wrote `savestate\quick.wrs` in 2.23 s (218,200,607 bytes; `WRSSNAP1` v3; 10 chunks; header/payload/chunk CRCs and payload SHA-1 valid; SHA-256 `f112188e…`) with `Quick Save: saving...`/`saved` overlay toasts. After moving the player, F6 in the same session restored in 1.83 s (auto-capture re-engaged by 2.32 s) with `Quick Load: loaded` toast; the restored screen matched the tutorial (mean absolute diff 0.69 vs 10.31 while moved) and play continued (diff 9.85). Window close exited cleanly (`Exit (0)`, 874 log lines, 0 error-like lines) with the quick slot unchanged. After relaunch, F6 at the title prompt loaded directly into the tutorial (tutorial prompt trace/rewrite at 1.70 s; auto-capture by 2.18 s; screen diff 0.70; continued play diff 9.80) and exited cleanly (`Exit (0)`, 275 log lines, 0 error-like lines) with the slot still unchanged. Release builds log Report/Error lines only, so success was verified from the slot file and CRCs/SHA-1, overlay screenshots, `pc:` restore report lines, prompt traces, image diffs, and exit codes. Full missions, minigames, cutscenes, multi-hour sessions, and audio by ear were not tested. Earlier v0.1.4 and v0.1.3 smoke details remain in [docs/BUILDING.md](docs/BUILDING.md).
- **E context limitation.** The E remap follows the live HUD action prompt (`Get Weapon`, `Swap Weapons`, `Steal`, `$20 For Flash`, plus localized labels). It does not read `player + 0x600` directly. Unlabelled ground pickups handled only by the `CfgPickupIsAction` fallback may still require Space. Live pickup, steal, and Flash-buy states were not manually verified in v0.1.3, v0.1.4, or v0.2.0.
- **Flash prompt wording and status.** Flash-use prompts now name Right Arrow and no longer show the contradictory `([Left])` tag. The fix compiled cleanly but was not exercised live in the hurt/dealer state in v0.1.3, v0.1.4, or v0.2.0.
- **Car-radio mouse assist.** Not included in v0.2.0. The active unscrew state was not pinned, so mouse-rotation assist is quarantined; existing WASD input is unchanged.
- **In-game text and bindings.** Tutorial hints, button tags, menu glyphs, and controller-disconnect prompts are rewritten at draw time to PC keys. Legacy PS2 save copy and baked non-text art are not rewritten. Bindings are fixed in this build; there is no rebinding screen.
- **Audio and visuals.** Still alpha underneath: some light coronas and audio polish differ from the Xbox original. PAL 50 Hz pacing and DirectSound mixing were checked in logs, not by listening.
- **Antivirus warnings.** The exe is unsigned, and building a DLL on first launch can look suspicious to heuristic scanners. Source is in this repository; the host-only archive is the official download.
- **Save data and logs.** Profiles live in `hdd\` beside the exe; the quick slot lives in `savestate\quick.wrs`. Logs are in `logs\warriors.log`; a failed first build also writes `logs\compile.log`. Delete `Warriors.dll` and `compiler\work\` to force a rebuild.

## How this differs from other ports

Checked 2026-12-18. **Unchecked** means not audited here, not a claim about current upstream state.

| Project | Base / version | Build / host pipeline | EUR/PAL/audio | Controls / UI |
|---|---|---|---|---|
| **This repo (v0.2.0, alpha/experimental)** | Derived from `Matt-code-d/TheWarriorsRecomp` `ab1d106` (v0.1.5-alpha EUR), plus the local PC layer and Quick Save / Quick Load | `Warriors.exe` and `Warriors.dll` built from source in one CMake/Ninja tree; Clang 22.1.0-rc3 + LLD 22.1.0 with an `llvm-ar` shim to MSVC `lib.exe`, matching LLVM resource headers, and `clang_rt.builtins-x86_64`; release archive ships the source-built host and tooling, no DLL | EUR `default.xbe` SHA-1 `1126266F440762D00303760C23990C3278025797`, Title ID `5454009B`; 50 Hz PAL pacing; `bik_pal`; DirectSound/XAudio2 mixing log-verified, not listened to | Auto capture in focused 3D gameplay with Esc pause menu and F1 capture, LMB attack, RMB lock-on/aim, WASD, Enter/Backspace menus with Enter reserved in gameplay, context E for pickup/steal/Flash buy, rewritten PC prompts, toggleable ImGui overlay (10 s startup, then F4), F5/F6 Quick Save / Quick Load (`savestate\quick.wrs`, snapshot v3 with safepoint resume, GPU/audio restore); car-radio mouse assist quarantined |
| **`Matt-code-d/TheWarriorsRecomp`** | Starting reference snapshot, v0.1.5-alpha EUR, head `ab1d106` at check; not a one-for-one description of this repo | Upstream source/build scripts and alpha package; this repo's clean from-source host build, toolchain fixes, and host-only release layout are local | Same EUR target family; v0.1.5-alpha is alpha with known graphics/audio polish gaps. No newer commits or releases on upstream main at check; other branches or forks **unchecked** | Initial keyboard/mouse support exists upstream; this explicit layout, Enter/Backspace mouse menus, prompt rewriting, and ImGui overlay are local additions. Other upstream input work **unchecked** |
| **`TGP482/XboxXBERecomp` / SDK forks** | SDK here is the copy vendored in the `ab1d106` tree; TGP482 main `9fe39bb` (MIT) checked 2026-12-18, diff against this copy **unchecked** | Host, SDK, and `src/game` hooks are coupled; treat other forks as separate branches, not raw drop-in equivalents | Renderer/audio/timing follow each fork's SDK, D3D12/XAudio2/DirectSound path, and game hooks; newer TGP482 work is not claimed merged here; other forks' audio **unchecked** | No shared PC input/overlay contract across forks; F1/RMB/F4 behavior here is local |
| **`Antriksh1984/TheWarriors-XBERecomp`** | Separate project, v0.2.0-alpha, head `1d0c8c7` checked 2026-12-18 | Also static recompilation; builds `Warriors.dll` on first start; how its shipped host was produced **unchecked** | NTSC/USA `default.xbe` SHA-1 `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`, not EUR `1126266F...`; not the 50 Hz `bik_pal` target. Audio/timing internals **unchecked** | Its README lists mouse camera, key prompts, remapping, and an F10 settings panel; different from this F1/LMB/RMB/F4 overlay. Detailed behavior **unchecked** |

- **Other NTSC/USA builds:** different region and XBE hash, not the EUR `5454009B` 50 Hz `bik_pal` path; pipelines, audio, controls, and licenses **unchecked**.
- **HLE/runtime projects:** run the Xbox image through an emulation or runtime layer rather than ahead-of-time static recompilation; region, audio, control, and license details **unchecked**.
- **Licensing here:** MIT source (upstream Matt-code-d MIT and SDK MIT/third-party notices), with no ISO, XBE, WAD, BIK, XWB/XSB, generated C++, or `Warriors.dll` in the repo or host archive; bring your own legally obtained EUR disc. `Antriksh1984/TheWarriors-XBERecomp` has no GitHub-recognized license file (checked 2026-12-18), and its README says no game assets or code ship; its exact terms and other projects' terms are **unchecked**.

## Technical notes

### Host build

`Warriors.exe` is built from the source in this repository. The clean Ninja build completed **502 of 502 build edges with 0 errors**. There were 79 compiler warning lines: 72 in bundled Dear ImGui, 5 in SDL3, and 2 in `sdk/runtime/cpu/dispatch.cpp` (`-Wmicrosoft-cast`, implicit pointer-to-function/object conversion in the new safepoint/abort path). The PC layer, generated game-code units, and remaining host/SDK runtime sources had none. `Warriors.dll` links CRT-free (its only dependent module is `Warriors.exe`).

| Module | Bytes | SHA-256 |
|---|---:|---|
| `Warriors.exe` (shipped in the host archive) | 6,382,592 | `a558705c101f8b9dd3dc62036cbf834869c1aceb2021acc255bfcaf608f2e87b` |
| `Warriors.dll` (clean development build, not shipped) | 42,852,352 | `9c68710f556f73fd5e06e3659e0ce862ecece9d57617ccb7115ed9be0d521264` |

The release archive's checksum is in `SHA256SUMS.txt` on the [v0.2.0 release page](https://github.com/neck0l/warriors-recomp/releases/tag/v0.2.0). `Warriors-v0.2.0-host.zip` is 72,918,915 bytes, SHA-256 `7f7506d4140ec9b7bd06f1eef01c8ca07eca5fdc3b43a62b26d9ad2022ad7e53`.

### Graphics and present settings

`settings.toml` beside the exe drives the D3D12 present chain. Defaults keep the previous look (`present_look = "auto"` follows the legacy `filmic` flag) and plain bilinear scaling (`upscaler = "off"`).

| Key | Values / default | Effect |
|---|---|---|
| `present_look` | `auto` (default) \| `off` \| `vivid` \| `filmic` | Final pass after scaling. `auto` = filmic when `filmic = true`, else vivid. `off` is a true passthrough of the scaled frame: no grade, glow, vignette or grain. `vivid` / `filmic` select that look directly. Unknown values log a notice and use `auto`. The ImGui overlay is drawn afterwards and is never graded. |
| `filmic`, `filmic_strength`, `filmic_vignette`, `filmic_grain` | `false`, `50`, `35`, `0` (0–100) | `filmic` is the legacy `auto` selector. Strength, vignette and grain shape the filmic grade only; grain is locked to output pixels. The vivid grade (saturation ×1.38, contrast ×1.10, 35% print blend) has no vignette or grain. |
| `scene_glow`, `scene_glow_strength` | `false`, `40` (0–100) | Warm neighbour glow before the vivid or filmic grade (not with look `off`). The 8-tap neighbourhood is compiled out of the vivid look when `scene_glow` is off; filmic always samples it because its luma gates highlight headroom. |
| `render_percent` | `100` (clamped 10–400) | Guest render height = output height × percent/100; every guest target is scaled by that ÷ 480. Where the source is larger than the destination on an axis (present viewport or readback target; above 100, or a mixed-axis case such as 16:10 at 100%), the present and readback paths resample with per-axis box taps: `ceil(src/dst)` with a ratio within 0.1% of a whole number treated as that integer, capped at 8 taps; axes not downscaled use 1 tap. Without FSR, 1:1 and pure upscale stay a single bilinear tap. |
| `upscaler`, `upscale_quality`, `fsr` | `off` (default) \| `fsr` / `fsr1`; quality `quality` (default); legacy `fsr = 0–4` | With FSR on, EASU upscales only pure upscale: the front target is no larger than the 16:9 or 4:3 output viewport on either axis and smaller on at least one (including the 1.333× anamorphic horizontal stretch at 100%). Every other FSR case — 1:1, mixed-axis (e.g. 16:10 at 100%), or supersampled (`render_percent` > 100) — resamples with per-axis box taps (1×1 at 1:1) into the viewport-sized intermediate, then runs RCAS. RCAS therefore runs whenever FSR is on, so `sharpness` applies even at 1:1; the result feeds the look pass (or goes directly to the backbuffer with look `off`). `upscale_quality = native/dlaa/off` leaves FSR off. Without an explicit `render_percent` key, the quality preset picks the render height (ultra_quality 77, quality 67, balanced 59, performance 50); saving omits an auto-derived `render_percent` so it keeps following `upscale_quality`, while an explicit `render_percent` always wins and is written back. `dlss` / `xess` / unknown names log a notice and fall back to FSR 1.0. |
| `sharpness` | `20` (0–100) | RCAS stops when FSR is on, mapped as value/100: 0 = sharpest, 20 = AMD's 0.2-stop reference, 100 = 1.0 stop (soft). No effect with `upscaler = "off"`. |
| `anisotropic_filtering` | `0` | 0 = as the game asks; nonzero forces anisotropic on eligible mipmapped stages as before. |
| `custom_textures`, `dump_textures`, `texture_dump_format` | `true`, `false`, `0` | Existing texture pack / dump pipeline (`textures\replacement\`, `textures\dumps\`). Those folders are git-ignored and must never be committed or shipped. |

Intentionally unwired or reserved, as logged: the guest gamma ramp is stored for `GetGammaRamp` only and never applied to output (the title rewrites it on hitch; applying it caused full-frame flicker). `filmic_lut` was removed (there is no `.cube` LUT stage); a non-empty old value logs a notice and is ignored. `frame_generation` (non-`off`), `gpu_skinning = false` and `dlss_preset` are parsed/logged only; F10 toggles and saves `perf_overlay` but no perf overlay is drawn in this host. FSR shaders are loaded from `fsr\` beside the exe (shipped with the host package).

### From-source build and toolchain fixes

The clean build used CMake 4.4.4 + Ninja with Clang 22.1.0-rc3 / LLD 22.1.0 and MSVC 14.44 / Windows SDK 10.0.26100 libraries. Three fixes were needed with the slim upstream compiler bundle:

- A small `llvm-ar.bat` shim forwards CMake's archiver calls to MSVC `lib.exe` (otherwise `CMAKE_AR-NOTFOUND`).
- Matching LLVM 22.1.0-rc3 `clang/lib/Headers` were placed in the compiler's resource directory so builtin headers such as `immintrin.h` resolve.
- `clang_rt.builtins-x86_64.lib` from the MSVC toolchain was linked through the standard-library flags for compiler-lowered builtins.

With Visual Studio's Clang component installed, `warriors-recomp\build.bat` is the normal source build route. Full commands and results are in [docs/BUILDING.md](docs/BUILDING.md).

Code generation for the EUR `default.xbe` (title `5454009B`, entry `00347897`, kernel thunk `0040FB20`) mapped 27,262 functions across 128 partitions, with 175,643 resume points mapped to 190,720 owner entries (15,077 shared by overlapping bodies) for Quick Save / Quick Load. The 621 unimplemented-instruction trap sites are all in library sections; none are in `.text`.

### Recompilation snapshot

Verified build statistics from the v0.2.0 clean build, recorded in [docs/recompilation-manifest.json](docs/recompilation-manifest.json). These are recompilation counts, not a coverage percentage.

- **Target:** EUR Xbox, Title ID `5454009B`, EUR XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`.
- **Code generation:** **27,262 mapped functions** across **128 partitions**, **191 SEH functions**, and **3 EH continuations**; **175,643 resume points / 190,720 owner entries** for safepoint resume.
- **Trap sites:** **621 unimplemented-instruction trap sites**, all in library sections; **0 in `.text`**.
- **Coverage measurement:** partial. LLVM source-based line coverage at commit `3739494` measured **15,188 / 23,235 executable lines (65.4%)** across 8 of 15 tracked module groups; all measured modules are partial and unmeasured modules remain untracked. See [docs/coverage-manifest.json](docs/coverage-manifest.json).

### Ghidra and symbols

`warriors-recomp/config/game.toml` is the upstream `xbe_symbols` configuration for the EUR XBE (XDK 5849): addresses, sections, and symbol names, with no game code. Static analysis for the port used Ghidra 12.2 with an Xbox XBE loader and `xb_symbol_database` v4.0.166; the SDK also includes `xbe2pe.py` to export a flat PE for Ghidra. Game hooks live in `warriors-recomp/src/game/`; the overlay is in `warriors-recomp/src/common/pc_overlay.cpp`.

### Verification snapshot

- **v0.2.0 clean build, source tests, and clean-archive F5/F6 smoke (final binaries):**
  - Clean build: 502 of 502 build edges, 0 errors, 79 warning lines (Dear ImGui 72, SDL3 5, `sdk/runtime/cpu/dispatch.cpp` `-Wmicrosoft-cast` 2); 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH continuations, 621 unimplemented-instruction traps (none in `.text`), 175,643 resume points mapped to 190,720 owner entries. Modules: `Warriors.exe` 6,382,592 bytes SHA-256 `a558705c101f8b9dd3dc62036cbf834869c1aceb2021acc255bfcaf608f2e87b`; `Warriors.dll` (clean development build, not shipped) 42,852,352 bytes SHA-256 `9c68710f556f73fd5e06e3659e0ce862ecece9d57617ccb7115ed9be0d521264`. `Warriors.dll` links CRT-free (only dependent module: `Warriors.exe`); the compiler bundle's `include/cpu/x86_ops.h` carries the `noexcept` SEH fix.
  - Source tests re-run on the merged v0.2.0 tree (fresh work directories, host objects rebuilt from v0.2.0 source, v0.2.0 generated-code headers): M0 172 pass / 0 fail / 1 observation; M1 597 / 0; M3 2,328 / 0; M4 3,282 / 0; audio live 1,020 / 0 (all exit 0).
  - The clean extracted `Warriors-v0.2.0-host.zip` (33 entries; no DLL, `hdd`, or `logs`; read-only EUR assets junction) built `Warriors.dll` locally in 32.33 s (42,851,840 bytes, SHA-256 `102a87f52f05e962ec2282a567dc4d99556002ddc716dd77af018f8765d5fa86` for this smoke build; local-build hashes vary between fresh builds): 267 files, 275,022,044 bytes (about 262.3 MB) under `compiler\work\Warriors\`, `logs\compile.log` 41 lines with 0 errors. It reached the title prompt and the Coney Island tutorial.
  - Quick Save / Quick Load smoke on that clean extraction: F5 wrote `savestate\quick.wrs` atomically in 2.23 s (218,200,607 bytes; `WRSSNAP1` v3; 10 chunks; header/payload/chunk CRC32s and payload SHA-1 valid; SHA-256 `f112188ebd8a460af5532de2b0dee27d133061300be2124caa62039eb9af6a36`) with `Quick Save: saving...` and `Quick Save: saved` overlay toasts. After moving the player (screen diff 10.31), F6 restored in the same session in 1.83 s (capture released and PAL VBlank epoch locked at 50 Hz; auto-capture re-engaged by 2.32 s) with `Quick Load: loaded` toast; the restored screen matched the pre-move tutorial (mean absolute diff 0.69 vs 10.31 while moved), continued play changed the screen by 9.85 and timing reports resumed; no error lines. Window close exited cleanly (`Exit (0)`, 874 log lines, 0 error-like lines) and the quick slot was unchanged. After relaunch, F6 at the title prompt restored directly into the tutorial (tutorial prompt trace/rewrite at 1.70 s; auto-capture engaged by 2.18 s; screen diff vs tutorial 0.70; continued play diff 9.80) and exited cleanly (`Exit (0)`, 275 log lines, 0 error-like lines); quick slot unchanged. Release logs contain Report and Error lines only, so success was verified from the atomic slot file and CRCs/SHA-1, overlay screenshots, `pc:` Report lines, prompt traces, image diffs, and exit codes; see [docs/BUILDING.md](docs/BUILDING.md).
  - Not exercised live in v0.2.0: Quick Save / Quick Load outside the Coney Island tutorial (full missions, minigames, cutscenes, long sessions), audio by ear, Flash-use prompt display, E pickup/steal/Flash-buy actions, car-radio minigame. Earlier v0.1.4 and v0.1.3 smoke details are kept below.
- **Earlier v0.1.4 clean build and clean-archive smoke (final binaries):**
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
- **Host-only first run:** the host archive layout with no DLL was validated on v0.1.1 (built `Warriors.dll` locally from the ISO in about 19 seconds, 129 generated units, 0 errors and warnings, reached D3D12, exited cleanly), on the v0.1.4 archive (18.36 s, 267 work files, 0 compile errors, reached the tutorial), and again on the v0.2.0 archive above (32.33 s, 267 work files / 275,022,044 bytes, 0 compile errors, reached the tutorial and passed the F5/F6 smoke).

### Bring your own disc and license boundary

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated. The repository and release archive contain **no ISO, XBE, WAD, BIK, XWB/XSB audio, extracted game files, generated C++, or `Warriors.dll`**. The host archive contains the MIT-licensed host, compiler tooling, runtime DLLs, and notices only; `Warriors.dll` is built on your machine from your own legally obtained European Xbox dump.

Source is MIT-licensed, derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at `ab1d106` (Copyright 2026 Matt-code-d / Matteo Santoro), with PC input/overlay changes by neck0l. The recompiler runtime is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT). See [LICENSE](LICENSE), [LICENSES.md](LICENSES.md), [docs/PROVENANCE.md](docs/PROVENANCE.md), and [warriors-recomp/sdk/THIRD_PARTY.txt](warriors-recomp/sdk/THIRD_PARTY.txt).

### Removing the port

Delete the extracted folder. Nothing is installed to the registry or as a service; saves are in `hdd\` inside that folder. After a successful build, `compiler\` can be deleted if you do not plan to rebuild `Warriors.dll`.

### Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for change scope, verification expectations, artifact hygiene, and release conventions.
