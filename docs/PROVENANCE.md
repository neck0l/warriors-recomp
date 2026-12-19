# Provenance and boundaries

## Upstream

This repository is a derivative of [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp), pinned at commit `ab1d1060c13d92a84384b36fb8feec7481586891` ("Add initial keyboard/mouse support and launcher graphics presets"), which is MIT-licensed.

- Upstream author: Matt-code-d (Matteo Santoro).
- Recompiler/runtime SDK: [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp), MIT, with its license in `warriors-recomp/sdk/LICENSE`.
- Other bundled third-party notices: `warriors-recomp/sdk/THIRD_PARTY.txt`.

The upstream WPF launcher, old local research notes, scratch build scripts, and placeholder media are not included in this repository. The source here is the host, the EUR game hooks, the recompiler SDK, and the PC-layer additions below.

## Changes in this repository

Relative to upstream `ab1d106`:

- `warriors-recomp/sdk/runtime/core/input.cpp`: automatic mouse capture in focused 3D gameplay; release and pending-input clear on `WM_KILLFOCUS` / `WM_ACTIVATE(WA_INACTIVE)`; F1 manual toggle; Esc in 3D gameplay frees the cursor and opens the pause menu via a one-shot Start pulse, while outside gameplay it only releases capture; Enter is reserved for cursor-free menus and title prompts and does not send Start/A in 3D gameplay; cursor-free Enter/Backspace menu mapping; captured gameplay mapping (mouse look, WASD, LMB=X, RMB=RT, Space=Y, E=B unless a live pickup/steal/Flash-buy action label is active, R/MMB=A, Shift=LT, F/Q/Z/C/V, Enter, Tab); optional `XBE_PC_TRACE` logging. `OnStateLoaded()` (Quick Load) clears pending look, wheel, E, and Esc-pulse input and syncs the menu-confirm Enter edge to the physical key while leaving capture state intact.
- `warriors-recomp/sdk/runtime/state/` (`snapshot.{h,cpp}`, `exec.{h,cpp}`, `gamestate.{h,cpp}`, `controller.{h,cpp}`): Quick Save / Quick Load. `snapshot` implements the versioned `WRSSNAP1` v3 container (80-byte header, XBE identity, generated-code ABI fingerprint, 16-byte chunk headers, per-chunk and payload/header CRC32, strict limits, atomic write/read). `exec` implements the pause/quiesce barrier, safepoint parking, load-abort unwinding, per-thread SEH frame-base adoption, kernel-call recording, wait-deadline tracking, and the resume trampoline. `gamestate` captures/validates/restores the `IDNT`, `ABIF`, `MEM`, `KRNL`, `THRD`, `UDAT`, `CLCK`, `HOST`, `GPU`, and `AUD ` chunks with two-phase host state modules and transactional rollback. `controller` runs the single F5/F6 worker, the `savestate\quick.wrs` quick slot, request coalescing, quarantine after failed loads, and overlay status lines.
- `warriors-recomp/sdk/tools/recomp/` (`codegen*.{h,cpp}`): resumable code generation. Emits safepoints at function entry, branch-target labels, and call-return addresses; records per-owner resume mappings (`X86FuncRanges` / `X86ResumeMapping`) for overlapping bodies; entry dispatch through `ctx.resume_pc`; `X86SehGuard` frame-base tracking for SEH functions.
- `warriors-recomp/sdk/runtime/cpu/` (`x86_ops.h`, `x86_context.h`, `dispatch.cpp`): `X86_SAFEPOINT` fast-path flag check and `x86_safepoint` slow path, `X86LoadAbort`, `x86_seh_enter` / `x86_seh_leave` (`noexcept` for the CRT-free DLL), resume trampoline and owner lookup, pause/quiesce/abort coordination, and `X86Context` resume/SEH fields.
- `warriors-recomp/sdk/runtime/kernel/` (`memory`, `objects`, `threads`, `files`, `disc`, `kstate`, `xboxkrnl`, `boot`, `kernel.h`): guest memory-map serialization, kernel object/handle restore, thread/timer/DPC state, UDATA file staging and rollback, guest clock capture/restore, and kernel wait replay.
- `warriors-recomp/sdk/runtime/gpu/` (`d3d12_state.h`, `backend.h`, `d3d12.cpp`, `render_thread.cpp`, `texturedumper.cpp`): D3D12 snapshot DTOs with no COM pointers across the boundary; capture/validate/restore of render targets, states, tags, gamma ramp, present fences, query/report state, and normalized recent-target ring; render-thread `Capture` / `Restore` / `Flush` control requests; restored command-list/allocator rebind before target/gamma uploads; restored threaded batch IDs kept contiguous with the completed fence.
- `warriors-recomp/sdk/runtime/xdk/` (`d3d8`, `dsound`, `dsound_host.h`, `dsp_image`, `xnet`, `xapi`, `vblank_wait`) and `audio/xaudio2.cpp`: D3D8 host-state module, DirectSound voice/packet/listener/headroom/effect-segment state, DSP effects image state and X-memory buffers, XAudio2 pause/idle/flush/resume handshake, XNet quiesce checks, and restored object factories that are link-order independent.
- `warriors-recomp/sdk/runtime/app/` (`main.cpp`, `clock.cpp`, `identity.{h,cpp}`, `app.h`): F5/F6 window messages queue quick save/load and consume the matching key-up; host frame clock and present-baseline snapshot/restore; XBE identity and generated-code ABI fingerprint for snapshot validation.
- `warriors-recomp/src/common/` (`pc_overlay.cpp`, `apu_clock.cpp`, `pc_context.{h,cpp}`) and `src/game/` (`d3d.cpp`, `dsound.cpp`, `movies.cpp`, `pc_context_hooks.cpp`, `pc_prompts.cpp`, `timing.cpp`, `xact_eur.cpp`): F5/F6 overlay chips and always-visible save/load status toast (4 s hold), APU sample counter host-worker state, and D3D8 / DirectSound / prompt / timing hook state for snapshots.
- `warriors-recomp/src/common/pc_context.h`, `pc_context.cpp`: action-prompt timestamp, world-update timestamp, camera timestamp, and `In3DGameplay()` query.
- `warriors-recomp/src/game/pc_context_hooks.cpp`: whole-function hooks on `sub_0016D8D0` (world update) and `sub_0003EEC0` (camera stick update, port 0).
- `warriors-recomp/src/game/pc_prompts.cpp`: runtime PC prompt and HUD rewriting; Flash-use prompt fixes (Right Arrow, no `<DL>` left tag); `[E]` HUD action tags and pickup/steal tutorial prompts for allowed action labels; action-label tracking for the input gate.
- `warriors-recomp/sdk/runtime/app/app.h` and `settings.cpp`: `mouse_sensitivity`, `pc_hints`, and `pc_overlay_seconds` settings.
- `warriors-recomp/src/common/pc_overlay.cpp`: ImGui control overlay with keycap chips, held-key highlighting, context E label, startup auto-hide, and the gold `LOCK-ON / AIM` state.
- `warriors-recomp/src/common/game_info.cpp`: registers `PcOverlay` as the host UI callback.
- `warriors-recomp/src/game/game_code.cpp`: first-run progress labels and Enter/Esc/Space handling.
- Documentation, screenshots, and the clean-build toolchain notes.

Car-radio mouse assist is not implemented. The active unscrew-state hook was not pinned; WASD input is unchanged. The E context gate follows the live HUD action prompt rather than reading `player + 0x600` directly; unlabelled ground pickups through `CfgPickupIsAction` may still need Space.

## What is never committed or uploaded

- Disc images (`.iso`), `default.xbe`, extracted game folders, WAD files, Bink movies, audio banks (`.xwb` / `.xsb`), textures, fonts, saves.
- Generated/recompiled C++, object files, `compiler/work/`, `generated/`, `out/`.
- Game-derived `Warriors.dll` or any compiled executable inside Git history.
- Local research/workspace data outside this repository.

`.gitignore` excludes all of the above. The read-only source ISO and the EUR `default.xbe` used for testing were hashed before and after the work and did not change:

- Source ISO SHA-1: `8FB6C974F14E0D805E0C938E16D9AC0A01AAFA4C`
- EUR `default.xbe` SHA-1: `1126266F440762D00303760C23990C3278025797`

## What the release archive contains

Release `v0.2.0` (alpha/experimental) attaches two files:

1. `Warriors-v0.2.0-host.zip` — 72,918,915 bytes, SHA-256 `7f7506d4140ec9b7bd06f1eef01c8ca07eca5fdc3b43a62b26d9ad2022ad7e53` (33 entries)
   - `Warriors.exe` — built from the source in this repository; 6,382,592 bytes, SHA-256 `a558705c101f8b9dd3dc62036cbf834869c1aceb2021acc255bfcaf608f2e87b`
   - `compiler/` — `xbe_recomp.exe`, `clang.exe`, `lld-link.exe`, `Warriors.lib`, XDK configs, support headers (including the updated `include/cpu/x86_ops.h` with the `noexcept` SEH guard), and runtime DLLs, **without** `work/`
   - `fsr/`, Visual C++ runtime DLLs, `language.cfg`, `settings.toml`, `LICENSE`, `LICENSES.md`, `THIRD_PARTY.txt`, `LLVM-LICENSE.txt`, `HOW_TO_RUN.md`, and an empty `assets/` folder
2. `SHA256SUMS.txt`

It does **not** contain `Warriors.dll`, generated C++, objects, XBE, ISO, WAD/BIK/audio files, or saves. On first start, the host reads the XBE from the player's own dump, translates and compiles it locally, and links `Warriors.dll` beside the executable. The Quick Save slot `savestate\quick.wrs` is created locally by F5 and is not shipped.

Quick Save / Quick Load was developed on the `exp/savestate` branch in commits `546e9e4` (M0–M2), `3622053` (M3), `7a1d855` (M4), `23c84f2` and `c549344` (live F5/F6 fixes), merged into `main` for v0.2.0. Snapshots carry the XBE identity and generated-code ABI fingerprint, so a `.wrs` file only loads with the matching build and dump.

Why this is acceptable under the upstream terms: upstream's `LICENSES.md` explicitly separates MIT-licensed project work from the game and states that public Windows zips ship the host, launcher, and VC runtime without ISO/XBE/assets. This release ships a host executable compiled from that MIT-licensed source and omits the launcher. It does not redistribute any upstream prebuilt host binary or any game-derived DLL.

## License and takedown posture

- *The Warriors* and all game content remain © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated.
- The repository is source-only (plus documentation captures and diagrams). There is no game data in Git.
- The release archive is host/tooling only and is useless without a legally obtained European Xbox disc.
- If a rights holder objects to documentation captures under `docs/media/`, those images can be removed without affecting the source or the host-only archive.

## Rollback

The port is portable and leaves no system install:

- Delete the extracted folder to remove the port; `hdd/` inside it holds the local profile/save data.
- Delete `Warriors.dll` and `compiler/work/` to rebuild from the XBE on the next launch.
- Delete `compiler/` after a successful build to reclaim space (keep `Warriors.dll`).
