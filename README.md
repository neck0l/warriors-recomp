# The Warriors Recomp

A native Windows recompilation of *The Warriors* (original Xbox) that runs both the European (PAL) and North American (USA / NTSC) retail dumps from one `Warriors.exe`: keyboard and mouse layer, rewritten PC prompts, Quick Save / Quick Load (F5/F6), FSR 1.0 present chain, texture packs, HD movies and, new in v0.4.1, an experimental Linux Wine/Proton launch layer. Title ID `5454009B`.

**Current release:** v0.4.1 (alpha / experimental, 2026-12-22). Windows host code and behavior are unchanged from v0.4.0; v0.4.1 adds `linux/run-warriors.sh`, which runs the same Windows host through umu-launcher, Steam Proton or plain Wine. It is not a native Linux build.

- Website and progress tracker: <https://nekiklokan.github.io/warriors-recomp/> (weighted tracker: 76%, 7 of 10 workstreams verified)
- Coverage dashboard: <https://nekiklokan.github.io/warriors-recomp/coverage/> (LLVM line coverage baseline: 90.5%, 28,689 / 31,698 lines)
- [ROADMAP.md](ROADMAP.md) · [CHANGELOG.md](CHANGELOG.md) · [docs/BUILDING.md](docs/BUILDING.md) · [docs/PROVENANCE.md](docs/PROVENANCE.md) · [linux/README.md](linux/README.md)

[![Recompiled: 27,262 functions mapped · Coverage measurement: 90.5% measured](docs/dashboard/data/overall-progress.svg)](https://nekiklokan.github.io/warriors-recomp/coverage/)

<table>
  <tr>
    <td><a href="docs/media/01-title-and-menus.png"><img src="docs/assets/thumbs/01-title-and-menus.jpg" width="150" alt="Title screen with the PC menus overlay"></a></td>
    <td><a href="docs/media/02-coney-island.png"><img src="docs/assets/thumbs/02-coney-island.jpg" width="150" alt="Coney Island tutorial with the rewritten WASD prompt"></a></td>
    <td><a href="docs/media/03-lmb-attack.png"><img src="docs/assets/thumbs/03-lmb-attack.jpg" width="150" alt="LMB light attack in the Coney Island tutorial"></a></td>
    <td><a href="docs/media/04-rmb-lock-on.png"><img src="docs/assets/thumbs/04-rmb-lock-on.jpg" width="150" alt="RMB lock-on overlay with the target ring"></a></td>
    <td><a href="docs/media/05-pc-controls.png"><img src="docs/assets/thumbs/05-pc-controls.jpg" width="150" alt="PC controls reference"></a></td>
  </tr>
</table>

## Download and run

1. Download [Warriors-v0.4.1-host.zip](https://github.com/nekiklokan/warriors-recomp/releases/download/v0.4.1/Warriors-v0.4.1-host.zip) (73,070,582 bytes, SHA-256 `c5ad096a04aa8e06ec41a190233ee3dc37df4b03c91c8e8ada73e46b612980b7`) or [Warriors-v0.4.1-host.tar.gz](https://github.com/nekiklokan/warriors-recomp/releases/download/v0.4.1/Warriors-v0.4.1-host.tar.gz) (73,071,036 bytes, SHA-256 `bd540bf040d8e4492170cb2ca0446f142ca6cc64a6f1c7eec4cd259e560c97a6`; keeps the executable bit on `linux/run-warriors.sh`) and extract the whole archive. Keep `compiler\` beside `Warriors.exe`. Checksums: `SHA256SUMS.txt` on the [v0.4.1 release page](https://github.com/nekiklokan/warriors-recomp/releases/tag/v0.4.1).
2. Put your legally obtained disc in `assets\`: a European ISO (`assets\Warriors_EUR.iso`), a North American ISO (`assets\Warriors_USA.iso`), or extracted files containing `default.xbe`. With both dumps present, EUR is the default; start `Warriors.exe --region usa` for USA (`--region eur` forces EUR). A USA-only `assets\` is detected automatically.
3. Run `Warriors.exe`. First launch reads `default.xbe`, builds `Warriors.dll` locally (usually under a minute on the test machine; allow a few minutes on a slower CPU), and shows a progress window. Press Enter or click Start when *The game is ready* appears. Switching dumps restores the other region's cached DLL without a compiler run.

No installer, launcher, account or .NET runtime is needed. The archive has no `Warriors.dll`, generated C++, movie files or game data. Keep about 1 GB free for the local build.

**Linux (experimental, Wine/Proton launch layer).** The v0.4.1 archive includes `linux/run-warriors.sh` and `linux/README.md`. The wrapper runs the same Windows `Warriors.exe` through umu-launcher, Steam Proton or plain Wine with vkd3d-proton and DXVK's `dxgi.dll`, using a dedicated prefix; it is a compatibility layer, not a native Linux build. Native `d3dcompiler_47` is required (`winetricks -q d3dcompiler_47`, Protontricks on Steam Deck, or `--d3dcompiler47 PATH`). From the extracted folder run `bash linux/run-warriors.sh --doctor`, `--setup-only`, then `bash linux/run-warriors.sh [--region eur|usa]`. Verified in clean Ubuntu 24.04 containers (Wine 11, DXVK 3.2.1, vkd3d-proton 3.2, native `d3dcompiler_47`, Mesa lavapipe software Vulkan): mock suite 245/0, EUR/USA first-run builds, HD movies, F5/F6, FSR looks, DDS dumps and a PNG replacement pack. Wine's WIC PNG encoder is unsupported (`texture_dump_format = 0` leaves zero-byte `.png` placeholders; use `1` for DDS). Proton/umu, Steam Deck and real GPUs are untested. Steps, drop-ins and troubleshooting: [linux/README.md](linux/README.md).

**Per-region files.** EUR keeps the original names (`settings.toml`, `hdd\`, `savestate\quick.wrs`, `logs\warriors.log`, `compiler\work\Warriors`); USA uses `settings_usa.toml`, `hdd_usa\`, `savestate\quick_usa.wrs`, `logs\warriors-usa.log`, `compiler\work\Warriors_usa`. Both build one `Warriors.dll` beside the exe; each region's work folder caches its linked DLL, so switching dumps swaps the cached copy in without compiling. The PC overlay appears for 10 seconds at startup; F4 toggles it.

## Controls

The mouse is captured automatically in focused 3D gameplay; focus loss releases capture and clears pending input. In active 3D gameplay, Esc frees the cursor and opens the pause/objectives/options menu (outside gameplay it only frees the cursor); F1 toggles capture. Enter is reserved for menus and the title prompt (confirms and starts at `PRESS ENTER`; sends no Start or confirm in active 3D gameplay); Backspace goes back. F5 quick-saves to `savestate\quick.wrs` (EUR) or `savestate\quick_usa.wrs` (USA); F6 quick-loads it in the same session or from the title screen after relaunching. F4 toggles the overlay.

| Input | Gameplay (mouse captured) |
|---|---|
| Mouse | Look / turn camera |
| `W A S D` | Move |
| LMB | Attack (X light attack) |
| RMB (hold) | Lock-on / aim (RT target) |
| F1 | Toggle mouse capture |
| Esc | Free the cursor and open the pause/objectives/options menu |
| F4 | Toggle on-screen overlay |
| F5 / F6 | Quick Save / Quick Load |
| Space | Action: jump, climb, mug, steal (Y) |
| E | Grab / throw (B). During a live `Get Weapon`, `Swap Weapons`, `Steal` or `$20 For Flash` prompt, E acts as Y for that press and the prompt shows `[E]`. |
| R or middle mouse | Heavy attack / charge (A) |
| Shift | Sprint / let go of target (LT) |
| F / Q / Z | Block / white / both triggers |
| C / V | Commands / camera centre (stick clicks) |
| Tab | Back |

Menus (cursor free): Enter confirms (OK) and starts at the title prompt, Backspace goes back, arrows navigate, the wheel scrolls lists, Space also confirms, and mouse clicks work where the game accepts them. F6 at the title screen loads straight into the saved position. If a setup or pause screen asks for A while the overlay says `PC GAMEPLAY`, press Esc, confirm with Enter or Space, then press F1 again.

## Settings

`settings.toml` beside the exe (EUR; `settings_usa.toml` for USA) drives the overlay, timing and the D3D12 present chain. PC-layer keys: `mouse_sensitivity` (0.1–5.0), `pc_hints`, `pc_overlay_seconds` (default `10.0`; `0` keeps the overlay until F4), `keyboard_controls`, `fps_cap` (defaults to 50 EUR PAL / 60 USA NTSC; an explicit key always wins; EUR ships `fps_cap = 50`).

| Key | Default / values | Effect |
|---|---|---|
| `present_look` | `auto` \| `off` \| `vivid` \| `filmic` | Final pass after scaling. `auto` follows `filmic`; `off` is a true passthrough (no grade, glow, vignette or grain). The overlay is never graded. |
| `filmic`, `filmic_strength`, `filmic_vignette`, `filmic_grain` | `false`, `50`, `35`, `0` (0–100) | Legacy `auto` selector; shape the filmic grade only. |
| `scene_glow`, `scene_glow_strength` | `false`, `40` (0–100) | Warm neighbour glow before the vivid or filmic grade (not with look `off`). |
| `render_percent` | `100` (clamped 10–400) | Guest render height as a percentage of output height. Quality presets pick 77/67/59/50; saving omits an auto-derived value, an explicit value wins. |
| `upscaler`, `upscale_quality`, `fsr` | `off` \| `fsr` / `fsr1`; `quality`; legacy `fsr = 0–4` | FSR 1.0 present path: EASU upscales only pure upscale; other frames use per-axis box taps (max 8) then RCAS. `native`/`dlaa`/`off` leaves FSR off. |
| `sharpness` | `20` (0–100) | RCAS stops when FSR is on: 0 = sharpest, 20 = AMD's 0.2-stop reference, 100 = 1.0 stop soft. |
| `anisotropic_filtering` | `0` | 0 = as the game asks; nonzero forces anisotropic on eligible mipmapped stages. |
| `movie_hd`, `movie_hd_source` | `true`, `""` | EUR only: play 1280×720 `_hd.bik` movies from your own USA dump or HD movie folder (auto discovery in `assets\`; an explicit path overrides auto and never falls back; `false` keeps EUR 640×480 movies). Ignored on USA. |
| `custom_textures`, `dump_textures`, `texture_dump_format` | `true`, `false`, `0` | Texture packs/dumps under `textures\replacement\` and `textures\dumps\`; `0` PNG or `1` DDS. Hot-reloads about 0.5 s after changes. |
| `texture_pack_budget_mb` | `1024` (0–65536; `0` = unlimited) | VRAM budget for uploaded replacement pack images with LRU eviction. |
| `texture_dump_manifest` | `true` | Write `textures\dumps\manifest.json` while dumping. |

Texture packs: PNG and single-level uncompressed DDS replacements get a full mip chain down to 1×1 (sRGB-linearised, alpha-premultiplied exact-area box). DDS files are validated before loading; bad files are logged and rejected. Supported: BC1/BC2/BC3 (`DXT1`/`DXT3`/`DXT5`), BC5_UNORM, BC7_UNORM and 32-bit BGRA8/RGBA8; BC replacements get no generated mips. Dumping and replacement are limited to 2D swizzled colour and DXT guest textures. `filmic_lut`, `frame_generation`, `gpu_skinning`, `dlss_preset` and `perf_overlay` are reserved or logged only; FSR shaders load from `fsr\`. Implementation notes: [docs/BUILDING.md](docs/BUILDING.md#technical-notes).

## Known limits

- Alpha scope. Verified play covers boot, title, menus and the Coney Island tutorial on both dumps, plus focused graphics, movie, savestate, texture and Linux-container checks. Full missions, minigames, cutscenes, long sessions, audio by ear, gamepad/system link, 4K/21:9/5:4, real Linux GPUs, Proton/umu, Steam Deck and performance are untested.
- Quick Save / Load. F5 writes `savestate\quick.wrs` (EUR, 218,212,776 bytes in the tested tutorial state) or `savestate\quick_usa.wrs` (USA, 208,427,722 bytes); F6 validates CRCs, XBE identity and ABI fingerprint before restoring, and snapshots only load with the matching build and dump. Save took about 2–5 s and load about 1.7–2 s on the test machine. Known pre-existing bug: F5 at the title `PRESS START` screen fails with `AUDIO chunk: DSP reverb input delay is out of range` (uninitialized `Reverb::Params` in untouched `sdk/runtime/xdk/dsp_image.cpp`); F5 in tutorial/gameplay works.
- EUR and USA dumps. Both retail `default.xbe` files are the same program: Title ID `5454009B`, entry `00347897`, kernel thunk `0040FB20`, XDK 5849 and all 19 sections byte-identical (raw section digest `84b36964…`); only the header/certificate and movie folder differ. `--region usa` / `--region eur` forces a region; a bare or empty `--region` exits with an error.
- HD movies. On 3:2-or-wider output the USA title plays its own 1280×720 `_hd` movies (15 are 1280×720; `trailer_hd.bik` is 640×480); USA 4:3 stays 640×480. EUR stays 640×480 unless `movie_hd = true` finds a 1280×720 `_hd.bik` in your own USA dump or movie folder, served read-only with a host quad refit. Not exercised live: snapshot format 3 with an active redirected movie handle, `trailer_hd.bik` playback, folder-backed `movie_hd_source`.
- Graphics, audio and input. Some light coronas and audio polish differ from the Xbox original; audio was checked in logs and tests, not by ear. The E remap follows the live HUD action prompt; unlabelled pickups in the `CfgPickupIsAction` fallback may still need Space. Car-radio mouse assist is not included; bindings are fixed.
- Antivirus warnings. The exe is unsigned, and building a DLL on first launch can look suspicious to scanners; the host-only archive on GitHub Releases is the official download.
- Saves, logs and removal. Profiles live in `hdd\` (`hdd_usa\`), quick slots in `savestate\`, logs in `logs\` (`warriors.log` EUR, `warriors-usa.log` USA, `compile.log` for a first build). Delete `Warriors.dll` and the region's `compiler\work\` folder to force a rebuild. To remove the port, delete the extracted folder; nothing is installed to the registry or as a service. On Linux the wrapper's prefix is `${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp/` by default (or `--prefix DIR`).

How this differs from other ports (checked 2026-12-18): [docs/BUILDING.md](docs/BUILDING.md#other-ports). Credits and third-party components: [docs/PROVENANCE.md](docs/PROVENANCE.md), [LICENSES.md](LICENSES.md).

## Building from source

With Visual Studio's Clang, CMake and Ninja components installed, `warriors-recomp\build.bat` is the normal source build route (recorded clean build: CMake 4.4.4 + Ninja, Clang 22.1.0-rc3 / LLD 22.1.0, MSVC 14.44, Windows SDK 10.0.26100). CMake presets, toolchain workarounds, host-only layout, release packaging, tests and artifact hashes are in [docs/BUILDING.md](docs/BUILDING.md#building-from-source).

v0.4.1 clean build: 504 of 504 edges, 0 errors, 79 warning lines (Dear ImGui 72, SDL3 5, `sdk/runtime/cpu/dispatch.cpp` 2), 0 in changed files; EUR codegen maps 27,262 functions, 128 partitions, 1,160,290 instructions, 3,812,283 code bytes, 428 jump tables, 191 SEH functions, 3 EH continuations, 621 traps (none in `.text`), 175,643 resume points / 190,720 owner entries. `Warriors.exe` 6,704,640 bytes SHA-256 `a61c621cf938fad7a7ac7c7ab7e0528cb90a6d97990c0a8550f1a1e7fe5e4249`; clean development `Warriors.dll` (not shipped) 42,852,352 bytes SHA-256 `0dcb9a173406848c2b983cddabcee28ae19a8e086487873103fb327be68e374a`. Independent clean builds are not bit-identical.

## Coverage and site

LLVM source-based line coverage on v0.4.1 code at commit `6a73d19` is **28,689 / 31,698 executable lines (90.5%)** across 11 of 15 tracked module groups (9 runtime/game modules plus `recompiler` 2,570/2,588 = 99.3% and `tools-symbols` 1,094/1,098 = 99.6%); all 11 are partial, 3 non-runtime groups are not applicable and `sdk-harness` stays untracked. It includes the v0.4.x lines (`app/region.cpp` 60/60, `kernel/movie_hd.cpp` 508/531, `gpu/texturepack.h` 451/460), supersedes the v0.3.0 baseline (70.1% at `5232b2c`), and covers the 11 measured modules only. Details: [docs/coverage-manifest.json](docs/coverage-manifest.json), [docs/dashboard/README.md](docs/dashboard/README.md), [ROADMAP.md](ROADMAP.md#library--recomp-coverage-progress).

The site (<https://nekiklokan.github.io/warriors-recomp/>) and dashboard (<https://nekiklokan.github.io/warriors-recomp/coverage/>) are published by `.github/workflows/pages.yml` from `docs/site/` and `docs/dashboard/`. The weighted tracker (76%) is separate from the LLVM line-coverage baseline. Site files: [docs/site/README.md](docs/site/README.md).

## Credits and license

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated. The repository and host archive contain no ISO, XBE, WAD, BIK, XWB/XSB audio, extracted game files, generated C++ or `Warriors.dll`; bring your own legally obtained European or North American Xbox disc. The host archive contains the MIT-licensed host, compiler tooling, runtime DLLs, notices and the Linux launch scripts (`linux/run-warriors.sh`, `linux/README.md`) only; optional plain-Wine drop-ins (vkd3d-proton, DXVK) are not bundled.

Source is MIT-licensed, derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at `ab1d106` (Copyright 2026 Matt-code-d / Matteo Santoro), with PC input/overlay changes by nekiklokan. The recompiler runtime is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT). See [LICENSE](LICENSE), [LICENSES.md](LICENSES.md), [docs/PROVENANCE.md](docs/PROVENANCE.md), [warriors-recomp/sdk/THIRD_PARTY.txt](warriors-recomp/sdk/THIRD_PARTY.txt) and [CONTRIBUTING.md](CONTRIBUTING.md).
