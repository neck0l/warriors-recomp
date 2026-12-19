# Provenance and boundaries

## Upstream

This repository is a derivative of [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp), pinned at commit `ab1d1060c13d92a84384b36fb8feec7481586891` ("Add initial keyboard/mouse support and launcher graphics presets"), which is MIT-licensed.

- Upstream author: Matt-code-d (Matteo Santoro).
- Recompiler/runtime SDK: [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp), MIT, with its license in `warriors-recomp/sdk/LICENSE`.
- Other bundled third-party notices: `warriors-recomp/sdk/THIRD_PARTY.txt`.

The upstream WPF launcher, old local research notes, scratch build scripts, and placeholder media are not included in this repository. The source here is the host, the EUR game hooks, the recompiler SDK, and the PC-layer additions below.

## Changes in this repository

Relative to upstream `ab1d106`:

- `warriors-recomp/sdk/runtime/core/input.cpp`: automatic mouse capture in focused 3D gameplay; release and pending-input clear on `WM_KILLFOCUS` / `WM_ACTIVATE(WA_INACTIVE)`; F1 manual toggle; Esc in 3D gameplay frees the cursor and opens the pause menu via a one-shot Start pulse, while outside gameplay it only releases capture; Enter is reserved for cursor-free menus and title prompts and does not send Start/A in 3D gameplay; cursor-free Enter/Backspace menu mapping; captured gameplay mapping (mouse look, WASD, LMB=X, RMB=RT, Space=Y, E=B unless a live pickup/steal/Flash-buy action label is active, R/MMB=A, Shift=LT, F/Q/Z/C/V, Enter, Tab); optional `XBE_PC_TRACE` logging.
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

Release `v0.1.4` (alpha/experimental) attaches two files:

1. `Warriors-v0.1.4-host.zip`
   - `Warriors.exe` — built from the source in this repository; SHA-256 `0f44bd125a903ebb71dfd14eb74fd4a5c7ff191c60db8094d1ecf5652ed21306`
   - `compiler/` — `xbe_recomp.exe`, `clang.exe`, `lld-link.exe`, `Warriors.lib`, XDK configs, support headers, and runtime DLLs, **without** `work/`
   - `fsr/`, Visual C++ runtime DLLs, `language.cfg`, `settings.toml`, `LICENSE`, `LICENSES.md`, `THIRD_PARTY.txt`, `LLVM-LICENSE.txt`, `HOW_TO_RUN.md`, and an empty `assets/` folder
2. `SHA256SUMS.txt`

It does **not** contain `Warriors.dll`, generated C++, objects, XBE, ISO, WAD/BIK/audio files, or saves. On first start, the host reads the XBE from the player's own dump, translates and compiles it locally, and links `Warriors.dll` beside the executable.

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
