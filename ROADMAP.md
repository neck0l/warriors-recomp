# Roadmap

This document lists the engineering work for The Warriors Recomp. Quick Save / Quick Load shipped as an alpha feature in v0.2.0 and was verified in the Coney Island tutorial; v0.3.0 adds graphics quick wins (FSR 1.0 EASU + RCAS present path, `present_look` modes, and per-axis box downscaling) on top of it. The post-v0.3.0 branch `exp/usa-support` (unreleased, not in the v0.3.0 tag/archive) adds single-executable support for the North American (USA) retail dump alongside EUR. The milestones below remain goals, not complete/shipped features, and full-game validation of Quick Save / Quick Load and the new present-chain features remains open. LLVM source-based line coverage is measured on v0.3.0 main code at commit `5232b2c4a90efcc261d6e55ac909240cbf7058fe` (20,887 / 29,796 executable lines, 70.1%, across 11 of 15 tracked module groups; 3 non-runtime groups are not applicable and 1 tool group stays untracked); that baseline predates the Phase 2 texture-pipeline changes and the `exp/usa-support` branch, whose newer lines are not included.

## Status

| Release or milestone | Status |
|---|---|
| v0.1.3 | Released. Earlier public alpha build. |
| v0.1.4 | Released. Earlier public alpha build; `Esc` opens the pause menu in 3D gameplay and `Enter` is reserved for menus. |
| v0.2.0 | Released. Previous public alpha build; Quick Save / Quick Load (F5/F6) with quick slot `savestate\quick.wrs`, verified in the Coney Island tutorial in-process and after relaunch. |
| v0.3.0 | Released. **Current public alpha build**; graphics present-chain quick wins: FSR 1.0 EASU + RCAS with `sharpness`, `present_look = auto/off/vivid/filmic`, and per-axis box downscaling for supersampled/aspect-mismatched frames, with Quick Save / Quick Load preserved. |
| Quick Save / Quick Load | Released as alpha in v0.2.0 (F5/F6) and preserved in v0.3.0. Verified in the Coney Island tutorial in-process and after relaunch from the title screen; full-game validation across missions, minigames, cutscenes, long sessions, and other game states remains. |
| Graphics & Rendering | Not complete. v0.3.0 ships partial present-chain improvements (FSR 1.0 EASU + RCAS, `present_look` variants, per-axis box downscaling, centered 16:9/4:3 viewports); renderer accuracy and other graphics work remain. |
| Audio Fixes | Not complete. |
| 100% Code Coverage | Not complete. |
| Native Playability | Not complete. |
| USA game dump support | In progress on branch `exp/usa-support` (unreleased; not in the v0.3.0 tag/archive). One `Warriors.exe` accepts both the EUR and USA retail dumps (same Title ID `5454009B`, entry, kernel thunk and byte-identical sections) with runtime region profiles: EUR PAL-I 50 Hz / `bik_pal` / `settings.toml` / `hdd\` / `quick.wrs` / `warriors.log`, USA NTSC-M 60 Hz / `bik` / `settings_usa.toml` / `hdd_usa\` / `quick_usa.wrs` / `warriors-usa.log`; XBE SHA-1 detection with certificate/title/section-digest cross-checks, `--region eur\|usa` selection, per-region DLL work folders with cached DLL switching, and snapshot identity from the loaded XBE's hash. Clean build (503 edges, 0 errors, 79 baseline warning lines) and unit/regression suites pass (`REGION_TEST 78/0`, `SETTINGS_TEST 163/0`, `PRESENT_HELPERS 96/0`, M0/M1/M3/M4/audio/factory/cursor). Preliminary live probes passed EUR title/tutorial/F5+valid snapshot/50 Hz and USA first-run build/title/60 Hz/`bik` movie selection; full live USA parity smoke is deferred/not yet run and the branch is not merged or released. |

v0.3.0 covers boot, menus, pause-menu input, the Coney Island tutorial, F5/F6 quick save/load (same session and after relaunch), and focused graphics smoke (look modes, FSR sharpness 0/20/100, render_percent 150 box taps, 16:10 and 4:3 windowed viewports + F4 overlay) in scripted runs on the clean extracted host archive. Full missions, minigames, long sessions, performance, 4K/21:9/5:4 live, and audio by ear were not tested for that release; the known gaps are listed under [Notes and known quirks](README.md#notes-and-known-quirks).

## 1. Quick Save / Quick Load

Goal: save and restore the full game state in process, without restarting the game or replaying from an earlier checkpoint.

- Take an in-process snapshot at cooperative safepoints where game state is consistent.
- Make recompiled game code resumable from a snapshot, including the recompiler runtime state needed to continue execution.
- Add serializers for host subsystems so saved state restores cleanly.

Status: released as an alpha feature in v0.2.0 (2026-12-19) and preserved in v0.3.0. F5 writes the single quick slot `savestate\quick.wrs` (~218 MB in the tested tutorial state; 2.23 s and 218,401,406 bytes in the v0.3.0 clean-archive smoke) and F6 restores it (1.83 s same session; 1.85 s title restore marker in v0.3.0) in the same session or from the title screen after relaunch, with validation before live state is touched. Verified in the Coney Island tutorial only: full missions, minigames, cutscenes, long sessions, and game states beyond the tutorial remain unvalidated, and snapshots only load with the matching build and the dump they were saved from. The post-v0.3.0 `exp/usa-support` branch keeps EUR's `savestate\quick.wrs` and gives USA its own `savestate\quick_usa.wrs`; snapshot identity is the loaded XBE's SHA-1 (EUR `1126266f…`, USA `fe246a74…`), so a EUR snapshot is rejected under USA and vice versa with an identity-mismatch error before live state is touched. USA quick-save/load and cross-region rejection are covered by the region/identity tests; their live smoke is deferred with the rest of the branch's live verification. Development history: `exp/savestate` commits `546e9e4`, `3622053`, `7a1d855`, `23c84f2`, `c549344`.

## 2. Graphics & Rendering

Goal: match the original Xbox renderer closely enough that scenes are stable and visually correct on PC.

- Improve D3D12 and render-target accuracy so rendering matches the Xbox original.
- Fix visual stability problems such as flicker, missing or incorrect effects, and presentation glitches.
- Fix resolution and aspect-ratio handling across window sizes and display modes.

Status: not complete. v0.3.0 adds partial present-chain improvements: an FSR 1.0 EASU + RCAS path with `sharpness`, selectable `present_look` modes (with the 8-tap glow neighbourhood compiled out of vivid when unused and output-pixel-locked filmic grain), per-axis box downscaling for supersampled and mixed-axis frames, centered whole-pixel 16:9/4:3 viewports with viewport-origin RCAS, and updated present-path logging. Post-v0.3.0 main also adds texture-pack pipeline hardening: sRGB-linearised, alpha-premultiplied exact-area mip generation for PNG/single-level uncompressed DDS, strict DDS validation with BC5_UNORM, duplicate/mip/reject diagnostics and a dump manifest, guest texture histogram/P8 probe logging, and a configurable 1024 MB default pack budget with LRU eviction. BC mips remain manual, uploads are synchronous, the guest texture cache remains count-based, cube/linear/3D/depth replacements stay excluded, and P8 palette capture remains unwired (probe only). Renderer accuracy, visual stability, and the remaining resolution/aspect/presentation work are still open; the Graphics & Rendering milestone is not complete.

## 3. Audio Fixes

Goal: clean, correct audio across gameplay, radio, and cutscenes.

- Fix DirectSound, XAudio2, and DSP behavior where mixing, resampling, or voice handling diverges from the original.
- Deliver clean loops with no crackling, clicks, or dropouts.
- Keep radio playback and cutscene audio stable through playback and transitions.

Status: not complete. Audio in v0.2.0 and v0.3.0 was checked in logs/tests only, not by ear.

## 4. 100% Code Coverage

Goal: full static-recompilation and hook coverage across reachable game code, with no stubbed or partially handled paths left behind.

- Extend static recompilation and hooks to the remaining reachable game code.
- Replace stubbed and partially handled functions with accurate implementations.
- Keep coverage measurable so remaining gaps stay visible.

Status: not complete. Fresh LLVM source-based line coverage on v0.3.0 main code at commit `5232b2c4a90efcc261d6e55ac909240cbf7058fe` is 20,887 / 29,796 executable lines (70.1%) across 11 of 15 tracked module groups; all 11 measured modules are partial. Three non-runtime groups (SDK config/templates, dashboard/CI, docs/metadata) are marked not applicable, and `sdk-harness` stays untracked because it is Linux-only. This baseline includes the v0.3.0 graphics and settings changes and replaces the stale v0.2.0 measurement; it comes from a single default-settings live tutorial smoke run plus targeted tests and is a baseline, not 100% coverage or completion. The post-v0.3.0 Phase 2 texture-pipeline changes merged after commit `5232b2c`, and the single-executable EUR+USA region-profile work on branch `exp/usa-support`, are newer than this baseline and are not included in the 70.1% yet; the branch's new unit tests and regression runs do not change the measured totals. See [Library & Recomp Coverage Progress](#library--recomp-coverage-progress).

## 5. Native Playability

Goal: full end-to-end playability of the native PC build.

- Reach full end-to-end playability across missions, minigames, and side content.
- Provide clean keyboard and mouse ergonomics, including consistent capture and release behavior and sensible defaults.
- Reach menu parity with the console release so menus and prompts work correctly with PC input.
- Make saves reliable: create, load, and preserve profile progress without corruption.
- Add support for the North American (USA) Xbox game dump alongside the current EUR target: one executable accepting both dumps, region-appropriate timing/AV/settings/state handling, and validation against the USA dump.

Status: not complete. Single-executable USA support is implemented on branch `exp/usa-support` (unreleased, not merged): the EUR and USA retail XBEs are the same program (identical sections; only header/certificate and the disc's movie folder differ), so one `Warriors.exe` plus runtime region profiles supplies 50 Hz PAL-I EUR / 60 Hz NTSC-M USA timing, AV/EEPROM regions, per-region settings/HDD/log/quick-slot files, DLL work folders and XBE-hash snapshot identity. Clean build, unit tests, regressions and preliminary live probes passed; the full live USA parity pass (tutorial, F5/F6, cross-region rejection, both-dump switching, graphics/texture smoke) is deferred/pending, and full-game validation across missions, minigames and long sessions remains open.

## Library & Recomp Coverage Progress

The [coverage dashboard](https://neck0l.github.io/warriors-recomp/) tracks what is actually in the repository at the deployed commit. It is generated by `scripts/generate_coverage_dashboard.py` from tracked metadata only (`git ls-files`, tracked file contents, git tags, this roadmap, the committed recompilation snapshot manifest, and an optional GitHub Releases lookup) and published with GitHub Pages by `.github/workflows/pages.yml`.

The dashboard shows the commit, date, branch, tags, and release metadata, a treemap and status grid of tracked module groups (recompiler/codegen, runtime CPU, kernel, GPU, XDK/D3D, audio, runtime state/savestate, app/input, game hooks, PC layer, SDK harness/config/tools, docs, and the dashboard/CI files), and verified file and line counts for each group. Counts cover tracked text files only; binary files are counted as files, not lines. No untracked files, `out/`, disc images, XBE files, extracted game data, or compiled binaries are read.

Per-library coverage is **partially measured** in the committed [docs/coverage-manifest.json](docs/coverage-manifest.json) at commit `5232b2c4a90efcc261d6e55ac909240cbf7058fe` (v0.3.0 main code). Fresh LLVM source-based line coverage measured the runtime/game modules with an instrumented **live host** that compiles and links all 55 tracked runtime/game `.cpp` files (including the state sources, now a first-class `runtime-state` module) and provides each file's canonical mapped executable line set. The independent temp M0/M1/M3/M4/audio test harnesses link the relevant subset (43 of the 55 runtime/game `.cpp` files, plus dependencies and test sources; all passed: M0 172/0 observations=1, M1 597/0, M3 2328/0, M4 3282/0, audio 1020/0), and targeted temp copies of `PRESENT_HELPERS` (96/0) and `SETTINGS_TEST` (113/0) exercise the v0.3.0 present/settings code. The live host ran once in an instrumented tutorial smoke run (Coney Island tutorial, clean exit 0) with shipped v0.3.0 default settings (`present_look=auto` → filmic, `upscaler=off`, `render_percent=100`). The `recompiler` module was measured by compiling `xbe_recomp` with LLVM coverage and running it once on the EUR XBE (full codegen: 27,262 functions; 135 generated files byte-identical to the v0.3.0 clean-build generated tree); `tools-symbols` covers the C++ `xbe_symbols` tool run once on the EUR XBE with temp output (Python helpers and example TOML are excluded). Line hits are unioned across all measured binaries on each file's canonical executable line set (runtime/game modules: live host mapping; `recompiler`: `xbe_recomp` mapping; `tools-symbols`: `xbe_symbols` mapping). The result is **20,887 / 29,796 executable lines (70.1%)** across **11 of 15** tracked module groups; every measured module is `partial` (none is `complete`). This baseline includes the v0.3.0 graphics (`gpu/present.h`, `gpu/d3d12.cpp`, `gpu/fsr_con.h`) and settings (`app/settings.cpp`, `app/app.h`) changes and replaces the stale v0.2.0 measurement at `3739494` (65.4%, 8 groups):

| Module | Covered / total mapped executable lines | Percent | Status |
| --- | ---: | ---: | --- |
| Recompiler / codegen | 2,241 / 2,588 | 86.6% | partial |
| Runtime CPU | 374 / 605 | 61.8% | partial |
| Kernel / XBE | 4,601 / 6,484 | 71.0% | partial |
| GPU / D3D12 | 3,924 / 6,727 | 58.3% | partial |
| XDK / D3D8 / HLE | 3,860 / 5,582 | 69.2% | partial |
| Runtime audio | 327 / 353 | 92.6% | partial |
| Runtime state / savestate | 2,517 / 2,743 | 91.8% | partial |
| App / input / core | 1,074 / 2,031 | 52.9% | partial |
| Game hooks | 940 / 1,227 | 76.6% | partial |
| PC layer / overlay | 299 / 358 | 83.5% | partial |
| Symbol / sync tools | 730 / 1,098 | 66.5% | partial |

The overall percentage covers only these 11 measured code/tool modules; totals count executable lines mapped in tracked files (uninstantiated templates, declaration-only headers, and comment-only `src/game/hooks.cpp` have no mapped lines; tracked HLSL shader sources under `gpu/fsr/` (`easu.hlsl`, `rcas.hlsl`) and template-only FSR headers (`ffx_a.h`, `ffx_fsr1.h`) are not instrumented by C++ LLVM line coverage and are excluded from mapped executable-line totals, though they remain tracked text in repository file/line counts; the post-v0.3.0 `exp/usa-support` branch adds `sdk/runtime/app/region.cpp` and edits region profiles into existing runtime files, none of which are included in the baseline's measured totals; `sdk/runtime/kernel/rtl.cpp` and `sdk/runtime/xdk/bink.cpp` are mapped at 0 hits, and `sdk/runtime/kernel/boot.cpp` used a temp-only line-preserving profile flush hook before `std::_Exit` for the live smoke). The remaining 4 of 15 groups are **not counted**: `sdk-harness` stays **untracked** (not measured) because it is a Linux-only headless harness (POSIX sockets/`setenv`, `build.sh`) that is not built on Windows and expects extracted game files; `sdk-config` (CMake/TOML/templates/build config), `coverage-ci` (static dashboard, generator, Pages workflow), and `docs` (Markdown, media, licences, metadata) are **non-runtime** groups marked **not applicable**. Every tracked file maps to a named group; the old `other` catch-all is empty and omitted. Unmeasured modules are not rendered as 0% or 100%, and coverage is never estimated. The manifest schema and validation rules are documented in [docs/dashboard/README.md](docs/dashboard/README.md).

**Limitations of this baseline.** The live coverage comes from a single tutorial smoke run with shipped v0.3.0 default settings (`present_look=auto` → filmic, `upscaler=off`, `render_percent=100`). FSR EASU/RCAS shader branches (the HLSL shader sources are not C++ LLVM-instrumented), non-default look/upscale modes, and rare resize/present paths were not live-exercised in this coverage run; the CPU present/FSR helpers and settings were exercised by the targeted `PRESENT_HELPERS` and `SETTINGS_TEST` tests. Live-run line hits can vary slightly with interaction, resize, and focus path. These results are a baseline, not 100% coverage or completion. The measurement baseline is commit `5232b2c`; the post-v0.3.0 Phase 2 texture-pipeline changes merged after it (`texturepack.h`, `texturedumper.cpp`, `d3d12.cpp` additions) and the `exp/usa-support` branch's region-profile/dump-selection changes (`region.cpp`, `game_files.cpp`, `game_code.cpp`, settings/clock/kernel/identity edits) are not included in the totals and need a future re-measurement.

The README and dashboard also show a clearly separated **Recompilation snapshot** from the committed [docs/recompilation-manifest.json](docs/recompilation-manifest.json) alongside one overall progress bar generated from the coverage manifest (`docs/dashboard/data/overall-progress.svg` and the `overall` summary in `docs/dashboard/data/coverage.json`). The verified snapshot (from the v0.3.0 clean build, with counts unchanged from v0.2.0) records **27,262 mapped functions** across 128 partitions, 191 SEH functions, 3 EH continuations, and 621 unimplemented-instruction trap sites (all in library sections; none in `.text`) for the EUR target (Title ID `5454009B`, EUR XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`). These are recompilation build statistics, not a coverage percentage. The overall state reads `Recompiled: 27,262 functions mapped · Coverage measurement: 70.1% measured` with `percent: 70.1`, `status: "partial"`, `modules_tracked: 11`, `modules_not_applicable: 3`, `modules_untracked: 1`, and `modules_total: 15`; the 70.1% comes from the manifest measured at `5232b2c` (v0.3.0 main code), the bar fills to the measured percentage, non-runtime groups are not applicable, the unmeasured harness stays untracked, and coverage is not shown as complete until every runtime/tool module has a complete measured entry.

Milestones on the dashboard come from git tags and this roadmap: `v0.3.0` is the latest released tag (with `v0.2.0`, `v0.1.4`, and earlier releases listed as released tags), while Graphics & Rendering, Audio Fixes, 100% Code Coverage, and Native Playability remain not complete and USA game dump support is in progress on the unreleased `exp/usa-support` branch (not tagged or shipped in v0.3.0; full live smoke deferred). Quick Save / Quick Load appears as released through the `v0.2.0` tag (preserved in v0.3.0) rather than a separate in-progress roadmap entry; full-game validation of it and the v0.3.0 graphics features remains open. The committed `docs/dashboard/data/*` files are refreshed from the code/docs commit and committed as a data refresh; the Pages workflow regenerates and validates them from the checked-out commit on deploy. Nothing incomplete or planned is shown as shipped.

**Stub / no-op rule.** Unimplemented or partial modules are labeled `partial` or `untracked` and are never counted as complete. No dummy or empty functions, no-op shims, hardcoded `return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths are used to make builds or tests pass. The Pages workflow regenerates and validates the data on every push to `main`; validation fails on malformed JSON, missing required fields, forbidden artifact paths, or invalid or invented coverage values.
