# Roadmap

Engineering status for The Warriors Recomp. Current public alpha: v0.4.1 (2026-12-22), which adds an experimental Linux Wine/Proton launch layer (`linux/run-warriors.sh`; not a native Linux build) on top of the unchanged v0.4.0 Windows host (one `Warriors.exe` for EUR + USA dumps, USA 720p `_hd` movies, optional EUR HD redirect, texture-pack hardening, FSR 1.0 present chain, Quick Save / Quick Load F5/F6). Milestones below are open goals unless marked released.

## Status

| Release or milestone | Status |
|---|---|
| v0.4.1 | Released 2026-12-22. Current public alpha; experimental Linux Wine/Proton launch layer on the unchanged v0.4.0 Windows host. Verified in clean Ubuntu 24.04 containers (Wine 11, DXVK 3.2.1, vkd3d-proton 3.2, native `d3dcompiler_47`, Mesa lavapipe software Vulkan) and on the exact v0.4.1 archives; real GPUs, Proton/umu, Steam Deck and audio by ear remain untested. |
| v0.4.0 | Released 2026-12-21. One `Warriors.exe` for EUR + USA (auto-detect, EUR default, `--region eur\|usa`), USA 1280×720 `_hd` movies on 3:2-or-wider output, optional EUR HD redirect, Phase 2 texture-pack hardening, v0.3.0 present chain and Quick Save / Load. |
| v0.3.0 | Released 2026-12-20. FSR 1.0 EASU + RCAS with `sharpness`, `present_look` modes, per-axis box downscaling, centered 16:9/4:3 viewports. |
| v0.2.0 | Released 2026-12-19. Quick Save / Quick Load (F5/F6), `WRSSNAP1` v3. |
| v0.1.1–v0.1.4 | Released 2026-12-18/19. PC keyboard/mouse layer, rewritten PC prompts, pause-menu input, automatic capture, overlay. |
| Quick Save / Quick Load | Released as alpha in v0.2.0; verified in the Coney Island tutorial on both dumps, including under Wine in the v0.4.1 container. Full-game validation remains open. Known pre-existing bug: F5 at the title `PRESS START` screen fails (`AUDIO chunk: DSP reverb input delay is out of range`, uninitialized `Reverb::Params` in `sdk/runtime/xdk/dsp_image.cpp`). |
| USA game dump support | Released as alpha in v0.4.0. EUR and USA retail XBEs share Title ID `5454009B`, entry `00347897`, kernel thunk `0040FB20` and all 19 sections. |
| Linux (Wine/Proton launch layer) | Released as experimental alpha in v0.4.1 (Stage 1). Runs the Windows host through umu-launcher, Steam Proton or plain Wine; not a native Linux build. |
| Graphics & Rendering | Not complete. Present chain (v0.3.0), texture-pack pipeline and HD movie paths (v0.4.0) shipped; renderer accuracy, visual stability and remaining resolution/aspect work are open. |
| Audio Fixes | Not complete. Audio was checked in logs/tests only, not by ear. |
| 100% Code Coverage | Not complete. Baseline 90.5% (28,689 / 31,698 lines) on v0.4.1 code at `6a73d19`, 11 of 15 groups, all partial. |
| Native Playability | Not complete. EUR + USA support is alpha; full-game validation across missions, minigames, side content and long sessions is open. The Linux layer is not native playability. |

## 1. Quick Save / Quick Load

Goal: save and restore the full game state in process, without restarting or replaying from a checkpoint. Take snapshots at cooperative safepoints, make recompiled code resumable, and serialize host subsystems.

Status: released as alpha in v0.2.0 and preserved through v0.4.1. F5 writes `savestate\quick.wrs` EUR (about 218 MB in the tested tutorial state) or `savestate\quick_usa.wrs` USA (about 208 MB); F6 validates the file (CRCs, XBE identity, ABI fingerprint) and restores it in the same session or from the title screen. Snapshots only load with the matching build and dump. States beyond the tutorial are unvalidated.

## 2. Graphics & Rendering

Goal: match the original Xbox renderer closely enough that scenes are stable and visually correct on PC: D3D12/render-target accuracy, flicker and effect fixes, resolution and aspect-ratio handling.

Status: not complete. Shipped: v0.3.0 present chain (FSR 1.0 EASU + RCAS, `present_look` modes, per-axis box downscaling, centered viewports); v0.4.0 texture packs (sRGB mips, strict DDS validation with BC5_UNORM, 1024 MB default pack budget with LRU eviction, dump manifest, histogram/P8 probe) and HD movies (USA 1280×720 `_hd` on wide output, EUR redirect with host quad refit). Open: renderer accuracy, BC mip generation, synchronous uploads, cube/linear/depth replacements, P8 palette capture.

## 3. Audio Fixes

Goal: clean, correct audio across gameplay, radio and cutscenes: DirectSound, XAudio2 and DSP behavior, clean loops without clicks or dropouts, stable radio and cutscene playback.

Status: not complete. Audio was checked in logs/tests only, not by ear. Known pre-existing bug in untouched audio code: uninitialized `Reverb::Params` in `sdk/runtime/xdk/dsp_image.cpp` breaks F5 at the title `PRESS START` screen; tutorial/gameplay saves work.

## 4. 100% Code Coverage

Goal: full static-recompilation and hook coverage across reachable game code, with no stubbed or partially handled paths left behind, and coverage kept measurable.

Status: not complete. LLVM source-based line coverage on v0.4.1 code at `6a73d19`: 28,689 / 31,698 executable lines (90.5%) across 11 of 15 tracked module groups, all partial. It includes the v0.4.x lines (`app/region.cpp` 60/60, `kernel/movie_hd.cpp` 508/531, `gpu/texturepack.h` 451/460) and replaces the v0.3.0 baseline (70.1% at `5232b2c`). Three non-runtime groups are not applicable and `sdk-harness` is untracked. See [Library & Recomp Coverage Progress](#library--recomp-coverage-progress).

## 5. Native Playability

Goal: full end-to-end playability of the native PC build across missions, minigames and side content; clean keyboard/mouse ergonomics; menu parity; reliable profile saves; USA dump support alongside EUR.

Status: not complete. v0.4.0 shipped single-executable EUR + USA support as alpha (50 Hz PAL-I EUR / 60 Hz NTSC-M USA region profiles, per-region settings/HDD/logs/quick slot/work folder, XBE-hash snapshot identity, USA `_hd` movies, optional EUR HD redirect). Full-game validation remains open.

## 6. Linux Support (Stage 1: Wine/Proton launch layer)

Goal: let Linux players run the existing Windows host with the same features (EUR + USA dumps, HD movies, PC input/overlay, F5/F6, FSR/look, texture packs), packaged cleanly.

Status: released as experimental alpha in v0.4.1 (Stage 1 only; not a native Linux build) in `Warriors-v0.4.1-host.zip` / `.tar.gz`. Files (MIT): `linux/run-warriors.sh` (runtime order umu-run -> Steam Proton -> plain Wine; dedicated prefix; native `d3dcompiler_47` via winetricks or `--d3dcompiler47`; plain-Wine vkd3d-proton + DXVK `dxgi.dll` drop-ins; `--region`, `--setup-only`, `--doctor`, `--dry-run`, `--debug`, `--help`), `linux/README.md`, `scripts/test_linux_launcher.sh`, `.github/workflows/linux-launcher.yml`. Windows host code and binaries are unchanged from v0.4.0.

The wrapper provisions native `d3dcompiler_47` because Wine/Proton's builtin compiler rejects the game's generated shaders (`E5000` on `1.#INF` from `sdk/runtime/gpu/shaders.cpp`); plain Wine also needs vkd3d-proton 3.x and DXVK 2.1+ `dxgi.dll` (Proton/umu bundle both). With only `umu-run` and no discoverable Proton or `--proton PATH`, automatic prefix setup is skipped (`--setup-only` exits 1 with manual steps). An optional `1.#INF` -> `asfloat(0x7f800000)` shader-source fix was probed but not included in v0.4.1.

Verified in clean Ubuntu 24.04 containers (Wine 11, DXVK 3.2.1, vkd3d-proton 3.2, native `d3dcompiler_47`, lavapipe software Vulkan) and on the exact archives: ShellCheck clean, mock suite 245/0, wrapper setup/error paths, EUR/USA first-run builds, title/tutorial/overlay, 50/60 Hz, HD movies, F5/F6, FSR/looks, DDS dump + manifest, PNG replacement pack, clean exits. Not verified: real GPU drivers and pacing, Proton/umu themselves, Steam Deck/gamescope, audio by ear, gamepads, system link, long sessions, other distros. Native Linux (Stage 2) is not started.

## Library & Recomp Coverage Progress

The [project site and tracker](https://nekiklokan.github.io/warriors-recomp/) is the landing page (weighted tracker: 76%, 7 of 10 workstreams verified, 3 untested). The [coverage dashboard](https://nekiklokan.github.io/warriors-recomp/coverage/) is generated by `scripts/generate_coverage_dashboard.py` from tracked metadata only (`git ls-files`, tracked file contents, git tags, this roadmap, the recompilation manifest, an optional GitHub Releases lookup) and published by `.github/workflows/pages.yml`.

Per-module coverage is partially measured in [docs/coverage-manifest.json](docs/coverage-manifest.json) at commit `6a73d19` (v0.4.1 code): LLVM source-based line coverage (clang 22.1.0-rc3, llvm-cov 22.1.8 LCOV) from an instrumented live host in 71 real Windows sessions plus instrumented harnesses (M0 172/0, M1 597/0, M3 2,328/0, M4 3,282/0, audio 1,020/0, PRESENT_HELPERS 96/0, SETTINGS_TEST 180/0, REGION_TEST 78/0, MOVIE_HD_TEST 245/0, TEXTUREPACK 3,118/0, TEXTUREDUMPER 155/0, runtime relist 29/0) and tool runs (`xbe_recomp`, `xbe_symbols`, 55-case suite).

| Module | Covered / total mapped executable lines | Percent | Status |
| --- | ---: | ---: | --- |
| Recompiler / codegen | 2,570 / 2,588 | 99.3% | partial |
| Runtime CPU | 533 / 605 | 88.1% | partial |
| Kernel / XBE | 6,633 / 7,244 | 91.6% | partial |
| GPU / D3D12 | 6,211 / 7,531 | 82.5% | partial |
| XDK / D3D8 / HLE | 5,285 / 5,623 | 94.0% | partial |
| Runtime audio | 327 / 353 | 92.6% | partial |
| Runtime state / savestate | 2,520 / 2,745 | 91.8% | partial |
| App / input / core | 2,090 / 2,326 | 89.9% | partial |
| Game hooks | 1,093 / 1,227 | 89.1% | partial |
| PC layer / overlay | 333 / 358 | 93.0% | partial |
| Symbol / sync tools | 1,094 / 1,098 | 99.6% | partial |

The percentage covers only these 11 measured code/tool modules, all `partial`; `sdk-harness` is untracked (Linux-only) and `sdk-config`, `coverage-ci` and `docs` are non-runtime groups marked not applicable. `xdk/bink.cpp` stays 0/36 (host override lines unreachable in the current config); `gpu/d3d12.cpp` 2,692/3,644, `gpu/shaders.cpp` 601/770 and `kernel/boot.cpp` 56/148 leave defensive/error and rare GPU paths uncovered. Tracked HLSL shaders under `gpu/fsr/` and template-only FSR headers are excluded. This supersedes the v0.3.0 baseline at `5232b2c` (70.1%, 20,887 / 29,796) and is not 100% coverage or completion. Full-game play, audio by ear, gamepad, real Linux GPUs/Proton/Steam Deck and performance remain untested.

The recompilation snapshot ([docs/recompilation-manifest.json](docs/recompilation-manifest.json), v0.4.1 clean build) is separate: 27,262 mapped functions, 128 partitions, 191 SEH functions, 3 EH continuations, 621 traps (0 in `.text`); EUR target Title ID `5454009B`, XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`. Dashboard headline: `Recompiled: 27,262 functions mapped · Coverage measurement: 90.5% measured` (11 measured, 3 not applicable, 1 untracked, 15 total). Stub / no-op rule: partial or unimplemented modules are labeled `partial` or `untracked` and never counted as complete; no dummy functions, no-op shims, hardcoded `return true`/`return 0` bypasses, placeholder TODOs or mocked runtime paths are used to make builds or tests pass.

