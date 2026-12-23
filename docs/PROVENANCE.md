# Provenance and boundaries

## Upstream

This repository is a derivative of [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp), pinned at commit `ab1d1060c13d92a84384b36fb8feec7481586891` ("Add initial keyboard/mouse support and launcher graphics presets"), MIT-licensed.

- Upstream author: Matt-code-d (Matteo Santoro).
- Recompiler/runtime SDK: [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp), MIT, license in `warriors-recomp/sdk/LICENSE`.
- Other bundled third-party notices: `warriors-recomp/sdk/THIRD_PARTY.txt`.

The upstream WPF launcher, old local research notes, scratch build scripts and placeholder media are not included. The source here is the host, the game hooks, the recompiler SDK and the PC-layer additions below. Upstream's `LICENSES.md` separates MIT-licensed project work from the game and allows public Windows zips with the host and tooling; this project ships its own host executable built from that source and no upstream prebuilt binary or game-derived DLL.

## Changes in this repository

Relative to upstream `ab1d106`:

- PC input, prompts and overlay (`sdk/runtime/core/input.cpp`, `src/common/pc_overlay.cpp`, `src/common/pc_context.*`, `src/game/pc_prompts.cpp`): automatic mouse capture, focus-loss reset, F1 toggle, Esc pause menu, Enter reserved for menus/title, context E, rewritten PC prompts and HUD strings, ImGui overlay, `mouse_sensitivity` / `pc_hints` / `pc_overlay_seconds`. Car-radio mouse assist is not implemented.
- Quick Save / Quick Load (`sdk/runtime/state/*`, `sdk/runtime/cpu/*`, `sdk/tools/recomp/codegen*`): resumable code generation with safepoints (175,643 resume points / 190,720 owner entries), the `WRSSNAP1` v3 container (10 chunks, CRCs, XBE identity, ABI fingerprint), transactional restore of guest/kernel/GPU/audio state, and the F5/F6 worker and overlay toasts.
- Graphics present chain (`sdk/runtime/gpu/{present.h,fsr_con.h,fsr/*,d3d12.cpp}`, `app/settings.cpp`): FSR 1.0 EASU + RCAS with `sharpness`, `present_look` modes, `scene_glow`, `render_percent`, `upscale_quality`, per-axis box downscaling, centered 16:9/4:3 viewports and present logging.
- Texture packs (`sdk/runtime/gpu/{texturepack.h,texturedumper.*,d3d12.cpp}`): sRGB-linearised, alpha-premultiplied mip generation, strict DDS validation with BC5_UNORM, `texture_pack_budget_mb` LRU eviction, dump manifest, diagnostics, histogram/P8 probe. `/textures/` and `/warriors-recomp/textures/` are git-ignored.
- EUR + USA in one executable (`sdk/runtime/app/{region.cpp,game_files.cpp}`, `sdk/runtime/kernel/movie_hd.*`, `kernel/files.cpp`, `xdk/d3d8.cpp`, `src/common/game_info.cpp`): XBE-hash recognition and region profiles (EUR 50 Hz PAL-I, USA 60 Hz NTSC-M), per-region settings/HDD/logs/quick slot/work folder, `--region eur|usa`, USA 1280×720 `_hd` movies on 3:2-or-wider output, optional read-only EUR HD redirect with host quad refit, snapshot format 3.
- Linux Wine/Proton launch layer (`linux/run-warriors.sh`, `linux/README.md`, `scripts/test_linux_launcher.sh`, `.github/workflows/linux-launcher.yml`): POSIX `sh` wrapper around the same Windows host for umu-launcher, Steam Proton or plain Wine, dedicated prefix, native `d3dcompiler_47` provisioning, optional vkd3d-proton/DXVK drop-ins, mock-runtime tests. Released in v0.4.1; not native; no third-party binaries or game data bundled.
- Docs, site and coverage data (`scripts/generate_coverage_dashboard.py`, `docs/coverage-manifest.json`, `docs/recompilation-manifest.json`, `docs/dashboard/`, `docs/site/`, `.github/workflows/pages.yml`): GitHub Pages site and weighted tracker, `/coverage/` dashboard, and the 90.5% LLVM line-coverage baseline on v0.4.1 code at `6a73d19` (28,689 / 31,698 lines, 11 of 15 groups). The Linux launch layer and docs/site work change no C++.

Development history: Quick Save / Load on `exp/savestate` (`546e9e4`, `3622053`, `7a1d855`, `23c84f2`, `c549344`); present chain on `exp/gfx-phase1` (`bd8de47`, `141ceca`); coverage and texture work on `exp/coverage-phaseA` and `exp/gfx-phase2`; EUR+USA/HD on `exp/usa-support`, merged at `3444f89` (code tree `65355c0`, released in v0.4.0 at `5c28e9b`); Linux launch layer on `exp/linux-wine` (`a7bb51e`, `ebd4973`), released in v0.4.1.

## What is never committed or uploaded

- Disc images (`.iso`), `default.xbe`, extracted game folders, WAD files, Bink movies, audio banks (`.xwb` / `.xsb`), textures, fonts, saves.
- Generated/recompiled C++, object files, `compiler/work/`, `generated/`, `out/`.
- Game-derived `Warriors.dll` or any compiled executable in Git history.
- Optional plain-Wine drop-ins (`linux/vkd3d-proton/`, `linux/dxvk/`), Linux prefixes, logs, screenshots or temp containers. The Linux wrapper, docs and CI tests are text-only.

`.gitignore` excludes all of the above. Read-only source hash checks from the work:

- EUR ISO SHA-1: `8FB6C974F14E0D805E0C938E16D9AC0A01AAFA4C`
- EUR `default.xbe` SHA-1: `1126266F440762D00303760C23990C3278025797`
- USA ISO SHA-1: `B047BCEFF28F8638E8E4EF145B89AA3D95DF4E1F`
- USA `default.xbe` SHA-1: `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc` (4,636,672 bytes; SHA-256 `559537117b6a05074c89b4ae519d2b3b5ea6aa2bad88adb3f2e9883afc2109db`)

The USA ISO was only ever opened read-only; no game data, `default.xbe`, generated C++, `Warriors.dll`, dumps or saves are tracked.

## What the release archive contains

Release v0.4.1 (alpha / experimental) attaches:

1. `Warriors-v0.4.1-host.zip`: 73,070,582 bytes, SHA-256 `c5ad096a04aa8e06ec41a190233ee3dc37df4b03c91c8e8ada73e46b612980b7`, 35 entries.
2. `Warriors-v0.4.1-host.tar.gz`: 73,071,036 bytes, SHA-256 `bd540bf040d8e4492170cb2ca0446f142ca6cc64a6f1c7eec4cd259e560c97a6`, the same 34 files (deterministic tar + gzip, `linux/run-warriors.sh` mode 0755, fixed mtime/uid/gid).
3. `SHA256SUMS.txt`: 187 bytes, CRLF, covering both archives (`bd540bf0…  Warriors-v0.4.1-host.tar.gz`, then `c5ad096a…  Warriors-v0.4.1-host.zip`).

Contents: `Warriors.exe` (6,704,640 bytes, SHA-256 `a61c621cf938fad7a7ac7c7ab7e0528cb90a6d97990c0a8550f1a1e7fe5e4249`, a fresh rebuild of the unchanged v0.4.0 host code); `compiler/` without `work/` (rebuilt `xbe_recomp.exe` `e96c274592a9e406cd069510395d97c7cb9273b885bf22f0ed5c939d822a68a9`, `Warriors.lib` 61,002 bytes `37c7379529b58f74b971d3b36d9a978e7fb024c8427a470cf424eeef17002cb2`, `clang.exe`, `lld-link.exe`, XDK configs, headers, runtime DLLs); `fsr/` (`easu.hlsl`, `rcas.hlsl` SHA-256 `a048de2fc8c6e82bf0dfd08a98d31ca8efb89b35ebd9eb24ad3dcd6b5f3e5274`, `ffx_a.h`, `ffx_fsr1.h`); `linux/run-warriors.sh` (MIT, LF, mode 0644 in the zip, 0755 in the tar.gz) and `linux/README.md`; Visual C++ runtime DLLs; `language.cfg`; `settings.toml` (v0.4.0 EUR defaults: `fps_cap = 50`, `present_look = "auto"`, `upscaler = "off"`, `upscale_quality = "quality"`, `sharpness = 20`, `texture_pack_budget_mb = 1024`, `texture_dump_manifest = true`, `movie_hd = true`, `movie_hd_source = ""`); `LICENSE`, `LICENSES.md`, `THIRD_PARTY.txt`, `LLVM-LICENSE.txt`, `HOW_TO_RUN.md`; an empty `assets/` folder.

The archives do not contain `Warriors.dll`, generated C++, objects, XBE, ISO, WAD/BIK/audio files, movie data, textures, saves, drop-in DLLs (vkd3d-proton, DXVK), `winetricks`, Proton, Wine or any other third-party binary. The host builds `Warriors.dll` locally from the player's own dump on first start; Quick Save slots are created by F5; the USA `_hd` movies and optional EUR redirect read the player's own disc or movie files read-only; the Linux wrapper uses runtimes the user installs separately.

Earlier archives (unchanged):

- v0.4.0: `Warriors-v0.4.0-host.zip`, 73,042,792 bytes, SHA-256 `f8607d785568c8e6ed4c42617bc722c4dced83e367c9f331323df1273bbe3b71`, 33 entries (same host-only layout without `linux/`; `SHA256SUMS.txt` 92 bytes; `Warriors.exe` 6,704,640 bytes `ceb95382f874e4413ad74f9d921951b4194857d25f74a578c82c3ca0ae973a61`; `xbe_recomp.exe` `3ece9409df02dde0b6f32054e0fee1c28c32ceb59c56388381f2f332383b8c7d`).
- v0.3.0: `Warriors-v0.3.0-host.zip`, 72,931,540 bytes, SHA-256 `81b0c4007352aac202245a0a9996bdfdce399e10c823e937e9dcc3f5df2c861e`, 33 entries; EUR-only (`Warriors.exe` 6,407,168 bytes `e49d09883bd47c637bb24ee544536aaccb0c929abde0bdf23b7d39798bbdc58a`); tag/release `7008192` unchanged.

## Static site and progress tracker (`docs/site/`)

- `docs/site/` is a hand-written static site (HTML, CSS, vanilla JS, JSON, SVG, WebP; no build step, external fonts, CDNs, analytics or trackers) published at `https://nekiklokan.github.io/warriors-recomp/`; `docs/dashboard/` is staged under `/coverage/` by `.github/workflows/pages.yml`.
- `docs/site/data/tracker.json` is the single source for tracker numbers and labels; `docs/site/tools/sync_fallback.mjs` bakes the inline fallback into `docs/site/index.html`. The weighted tracker (76%: 7 of 10 workstreams verified, 3 untested) is separate from the 90.5% LLVM line-coverage baseline.
- Branding is original CSS/SVG art with system font stacks. `docs/site/media/*.webp` are 1280×720 WebP conversions of six real captures (three from earlier `docs/media/` captures, three from the v0.4.1 Windows archive verification). No game data, ISO, XBE, generated C++ or `Warriors.dll` is added.

## License and takedown posture

- *The Warriors* and all game content remain © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated.
- The repository is source-only plus documentation captures and diagrams; there is no game data in Git.
- The release archive is host/tooling only and is useless without a legally obtained Xbox disc. The v0.4.1 and v0.4.0 archives accept the European or North American retail disc from one executable (the v0.3.0 archive required the European disc); the optional EUR HD redirect and USA `_hd` movies read only the player's own local disc or movie files. The v0.4.1 archive adds only the MIT-licensed Linux launch scripts and docs; it bundles no third-party binaries, drop-in DLLs, Proton/Wine or game data.
- If a rights holder objects to documentation captures under `docs/media/` or `docs/site/media/`, those images can be removed without affecting the source or the host-only archive.

## Rollback

The port is portable and leaves no system install:

- Delete the extracted folder to remove the port; `hdd/` inside it holds local profile/save data (USA: `hdd_usa/`).
- Delete `Warriors.dll` and `compiler/work/` (`Warriors` / `Warriors_usa`, including cached DLL copies, `built.txt` and `work/active.txt`) to rebuild from the XBE on the next launch.
- On Linux delete the wrapper's dedicated prefix separately (`${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp/` by default, or the `--prefix` directory) and any user-downloaded `linux/vkd3d-proton/` / `linux/dxvk/` drop-ins; nothing is installed to the system.
- Delete `compiler/` after a successful build to reclaim space (keep `Warriors.dll`; keep `compiler/` if you may switch between EUR and USA dumps).
