# Roadmap

This document lists the engineering work for The Warriors Recomp. Quick Save / Quick Load shipped as an alpha feature in v0.2.0 and was verified in the Coney Island tutorial; v0.3.0 adds graphics quick wins (FSR 1.0 EASU + RCAS present path, `present_look` modes, and per-axis box downscaling) on top of it. The milestones below remain goals, not complete/shipped features, and full-game validation of Quick Save / Quick Load and the new present-chain features remains open. LLVM line coverage is measured at commit `3739494` (v0.2.0 main code) and was not re-measured for the v0.3.0 graphics changes.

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
| USA game dump support | Planned; not implemented. |

v0.3.0 covers boot, menus, pause-menu input, the Coney Island tutorial, F5/F6 quick save/load (same session and after relaunch), and focused graphics smoke (look modes, FSR sharpness 0/20/100, render_percent 150 box taps, 16:10 and 4:3 windowed viewports + F4 overlay) in scripted runs on the clean extracted host archive. Full missions, minigames, long sessions, performance, 4K/21:9/5:4 live, and audio by ear were not tested for that release; the known gaps are listed under [Notes and known quirks](README.md#notes-and-known-quirks).

## 1. Quick Save / Quick Load

Goal: save and restore the full game state in process, without restarting the game or replaying from an earlier checkpoint.

- Take an in-process snapshot at cooperative safepoints where game state is consistent.
- Make recompiled game code resumable from a snapshot, including the recompiler runtime state needed to continue execution.
- Add serializers for host subsystems so saved state restores cleanly.

Status: released as an alpha feature in v0.2.0 (2026-12-19) and preserved in v0.3.0. F5 writes the single quick slot `savestate\quick.wrs` (~218 MB in the tested tutorial state; 2.23 s and 218,401,406 bytes in the v0.3.0 clean-archive smoke) and F6 restores it (1.83 s same session; 1.85 s title restore marker in v0.3.0) in the same session or from the title screen after relaunch, with validation before live state is touched. Verified in the Coney Island tutorial only: full missions, minigames, cutscenes, long sessions, and game states beyond the tutorial remain unvalidated, and snapshots only load with the matching build and EUR XBE. Development history: `exp/savestate` commits `546e9e4`, `3622053`, `7a1d855`, `23c84f2`, `c549344`.

## 2. Graphics & Rendering

Goal: match the original Xbox renderer closely enough that scenes are stable and visually correct on PC.

- Improve D3D12 and render-target accuracy so rendering matches the Xbox original.
- Fix visual stability problems such as flicker, missing or incorrect effects, and presentation glitches.
- Fix resolution and aspect-ratio handling across window sizes and display modes.

Status: not complete. v0.3.0 adds partial present-chain improvements: an FSR 1.0 EASU + RCAS path with `sharpness`, selectable `present_look` modes (with the 8-tap glow neighbourhood compiled out of vivid when unused and output-pixel-locked filmic grain), per-axis box downscaling for supersampled and mixed-axis frames, centered whole-pixel 16:9/4:3 viewports with viewport-origin RCAS, and updated present-path logging. Renderer accuracy, visual stability, and the remaining resolution/aspect/presentation work are still open; the Graphics & Rendering milestone is not complete.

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

Status: not complete. Measured LLVM source-based line coverage at commit `3739494` (v0.2.0 main code) is 15,188 / 23,235 executable lines (65.4%) across 8 of 15 tracked module groups; all 8 measured modules are partial, and the remaining groups stay untracked. That measurement was **not re-measured for the v0.3.0 graphics changes** and does not describe v0.3.0 code. See [Library & Recomp Coverage Progress](#library--recomp-coverage-progress).

## 5. Native Playability

Goal: full end-to-end playability of the native PC build.

- Reach full end-to-end playability across missions, minigames, and side content.
- Provide clean keyboard and mouse ergonomics, including consistent capture and release behavior and sensible defaults.
- Reach menu parity with the console release so menus and prompts work correctly with PC input.
- Make saves reliable: create, load, and preserve profile progress without corruption.
- Add support for the North American (USA) Xbox game dump alongside the current EUR target: regional executable and data support, region-specific offsets and table handling, and validation against the USA dump.

Status: not complete. USA game dump support is planned and not implemented.

## Library & Recomp Coverage Progress

The [coverage dashboard](https://neck0l.github.io/warriors-recomp/) tracks what is actually in the repository at the deployed commit. It is generated by `scripts/generate_coverage_dashboard.py` from tracked metadata only (`git ls-files`, tracked file contents, git tags, this roadmap, the committed recompilation snapshot manifest, and an optional GitHub Releases lookup) and published with GitHub Pages by `.github/workflows/pages.yml`.

The dashboard shows the commit, date, branch, tags, and release metadata, a treemap and status grid of tracked module groups (recompiler/codegen, runtime CPU, kernel, GPU, XDK/D3D, audio, app/input, game hooks, PC layer, SDK harness/config/tools, docs, and the dashboard/CI files), and verified file and line counts for each group. Counts cover tracked text files only; binary files are counted as files, not lines. No untracked files, `out/`, disc images, XBE files, extracted game data, or compiled binaries are read.

Per-library coverage is **partially measured** in the committed [docs/coverage-manifest.json](docs/coverage-manifest.json) at commit `3739494be286bb831b849daa5019404ca45ee864` (v0.2.0 main code). LLVM source-based line coverage over tracked runtime/game sources compiled from v0.2.0 main, exercised by the M0/M1/M3/M4/audio test harnesses (all passed) and an instrumented live tutorial smoke run, measured **15,188 / 23,235 executable lines (65.4%)** across **8 of 15** tracked module groups, and every measured module is `partial` (none is `complete`). **This manifest was not re-measured for the v0.3.0 graphics changes**; the counts and percentage describe the v0.2.0 main code at commit `3739494`, not v0.3.0 code:

| Module | Covered / total mapped executable lines | Percent | Status |
| --- | ---: | ---: | --- |
| Runtime CPU | 380 / 605 | 62.8% | partial |
| Kernel / XBE | 4,589 / 6,484 | 70.8% | partial |
| GPU / D3D12 | 3,794 / 6,647 | 57.1% | partial |
| XDK / D3D8 / HLE | 3,851 / 5,582 | 69.0% | partial |
| Runtime audio | 327 / 353 | 92.6% | partial |
| App / input / core | 1,008 / 1,979 | 50.9% | partial |
| Game hooks | 940 / 1,227 | 76.6% | partial |
| PC layer / overlay | 299 / 358 | 83.5% | partial |

The overall percentage covers only these measured modules; totals count executable lines mapped in tracked files (uninstantiated templates, declaration-only headers, and comment-only `src/game/hooks.cpp` have no mapped lines; `sdk/runtime/kernel/rtl.cpp` is mapped at 0 hits, and `sdk/runtime/kernel/boot.cpp` used a temp-only line-preserving profile flush hook before `std::_Exit` for the live smoke). The remaining 7 of 15 groups stay **untracked** because they were not measured for this manifest: `recompiler`/codegen, `sdk-harness`, `sdk-config`, `tools-symbols`, `coverage-ci`, `docs`, and `other` (state sources and files outside the named groups). Unmeasured modules are not rendered as 0% or 100%, and coverage is never estimated. The manifest schema and validation rules are documented in [docs/dashboard/README.md](docs/dashboard/README.md).

The README and dashboard also show a clearly separated **Recompilation snapshot** from the committed [docs/recompilation-manifest.json](docs/recompilation-manifest.json) alongside one overall progress bar generated from the coverage manifest (`docs/dashboard/data/overall-progress.svg` and the `overall` summary in `docs/dashboard/data/coverage.json`). The verified snapshot (from the v0.3.0 clean build, with counts unchanged from v0.2.0) records **27,262 mapped functions** across 128 partitions, 191 SEH functions, 3 EH continuations, and 621 unimplemented-instruction trap sites (all in library sections; none in `.text`) for the EUR target (Title ID `5454009B`, EUR XBE SHA-1 `1126266F440762D00303760C23990C3278025797`, entry `00347897`, kernel thunk `0040FB20`). These are recompilation build statistics, not a coverage percentage. The overall state reads `Recompiled: 27,262 functions mapped · Coverage measurement: 65.4% measured` with `percent: 65.4`, `status: "partial"`, `modules_tracked: 8`, and `modules_total: 15`; the 65.4% comes from the manifest measured at `3739494` (v0.2.0 main code), was not re-measured for v0.3.0, the bar fills to the measured percentage, unmeasured modules stay untracked, and coverage is not shown as complete until every tracked module has a complete measured entry.

Milestones on the dashboard come from git tags and this roadmap: `v0.3.0` is the latest released tag (with `v0.2.0`, `v0.1.4`, and earlier releases listed as released tags), while Graphics & Rendering, Audio Fixes, 100% Code Coverage, and Native Playability remain not complete and USA game dump support is planned. Quick Save / Quick Load appears as released through the `v0.2.0` tag (preserved in v0.3.0) rather than a separate in-progress roadmap entry; full-game validation of it and the v0.3.0 graphics features remains open. The committed `docs/dashboard/data/*` files are refreshed post-tag from the tagged commit; before the v0.3.0 tag exists the checked-in snapshot reflects the previous tags. Nothing incomplete or planned is shown as shipped.

**Stub / no-op rule.** Unimplemented or partial modules are labeled `partial` or `untracked` and are never counted as complete. No dummy or empty functions, no-op shims, hardcoded `return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths are used to make builds or tests pass. The Pages workflow regenerates and validates the data on every push to `main`; validation fails on malformed JSON, missing required fields, forbidden artifact paths, or invalid or invented coverage values.
