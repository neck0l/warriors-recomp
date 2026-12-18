# Roadmap

This document lists the remaining engineering work for The Warriors Recomp. The milestones below are goals, not shipped features. None of them is complete.

## Status

| Release or milestone | Status |
|---|---|
| v0.1.3 | Released. Current public alpha build. |
| v0.1.4 | In progress. `Esc` menu work; not released. |
| Quick Save / Quick Load | In progress on `exp/savestate`; not complete. |
| Graphics & Rendering | Not complete. |
| Audio Fixes | Not complete. |
| 100% Code Coverage | Not complete. |
| Native Playability | Not complete. |
| USA game dump support | Planned; not implemented. |

v0.1.3 covers boot, menus, and the Coney Island tutorial in a scripted smoke run. Full missions, minigames, long sessions, and audio by ear were not tested for that release; the known gaps are listed under [Notes and known quirks](README.md#notes-and-known-quirks).

## 1. Quick Save / Quick Load

Goal: save and restore the full game state in process, without restarting the game or replaying from an earlier checkpoint.

- Take an in-process snapshot at cooperative safepoints where game state is consistent.
- Make recompiled game code resumable from a snapshot, including the recompiler runtime state needed to continue execution.
- Add serializers for host subsystems so saved state restores cleanly.

Status: in progress on `exp/savestate`. Not complete and not part of v0.1.3.

## 2. Graphics & Rendering

Goal: match the original Xbox renderer closely enough that scenes are stable and visually correct on PC.

- Improve D3D12 and render-target accuracy so rendering matches the Xbox original.
- Fix visual stability problems such as flicker, missing or incorrect effects, and presentation glitches.
- Fix resolution and aspect-ratio handling across window sizes and display modes.

Status: not complete.

## 3. Audio Fixes

Goal: clean, correct audio across gameplay, radio, and cutscenes.

- Fix DirectSound, XAudio2, and DSP behavior where mixing, resampling, or voice handling diverges from the original.
- Deliver clean loops with no crackling, clicks, or dropouts.
- Keep radio playback and cutscene audio stable through playback and transitions.

Status: not complete. Audio in v0.1.3 was checked in logs only, not by ear.

## 4. 100% Code Coverage

Goal: full static-recompilation and hook coverage across reachable game code, with no stubbed or partially handled paths left behind.

- Extend static recompilation and hooks to the remaining reachable game code.
- Replace stubbed and partially handled functions with accurate implementations.
- Keep coverage measurable so remaining gaps stay visible.

Status: not complete.

## 5. Native Playability

Goal: full end-to-end playability of the native PC build.

- Reach full end-to-end playability across missions, minigames, and side content.
- Provide clean keyboard and mouse ergonomics, including consistent capture and release behavior and sensible defaults.
- Reach menu parity with the console release so menus and prompts work correctly with PC input.
- Make saves reliable: create, load, and preserve profile progress without corruption.
- Add support for the North American (USA) Xbox game dump alongside the current EUR target: regional executable and data support, region-specific offsets and table handling, and validation against the USA dump.

Status: not complete. USA game dump support is planned and not implemented.
