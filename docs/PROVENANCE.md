# Provenance and boundaries

## Upstream

This repository is a derivative of [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp), pinned at commit `ab1d1060c13d92a84384b36fb8feec7481586891` ("Add initial keyboard/mouse support and launcher graphics presets"), which is MIT-licensed.

- Upstream author: Matt-code-d (Matteo Santoro).
- Recompiler/runtime SDK: [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp), MIT, with its license in `warriors-recomp/sdk/LICENSE`.
- Other bundled third-party notices: `warriors-recomp/sdk/THIRD_PARTY.txt`.

The upstream WPF launcher, old local research notes, scratch build scripts, and placeholder media are not included in this repository. The source here is the host, the EUR game hooks, the recompiler SDK, and the PC-layer additions below.

## Changes in this repository

Relative to upstream `ab1d106`:

- `warriors-recomp/sdk/runtime/core/input.cpp` (plus a comment update in `input.h`): explicit F1 mouse-capture toggle; cursor-free menu mapping (LMB=A, RMB=B, wheel=D-pad); captured gameplay mapping (mouse look, WASD, LMB=X, RMB=RT, Space=Y, E=B, R/MMB=A, Shift=LT, F/Q/Z/c/v, Enter, Tab); optional `XBE_PC_TRACE` logging.
- `warriors-recomp/sdk/runtime/app/app.h` and `settings.cpp`: `mouse_sensitivity` and `pc_hints` settings.
- `warriors-recomp/src/common/pc_overlay.cpp`: ImGui control overlay with keycap chips, held-key highlighting, and the gold `LOCK-ON / AIM` state.
- `warriors-recomp/src/common/game_info.cpp`: registers `PcOverlay` as the host UI callback.
- Documentation, screenshots, and the clean-build toolchain notes.

No auto-capture hook is present. A temporary world-tick hook was tested and removed because it also fired on the 3D title background.

## What is never committed or uploaded

- Disc images (`.iso`), `default.xbe`, extracted game folders, WAD files, Bink movies, audio banks (`.xwb` / `.xsb`), textures, fonts, saves.
- Generated/recompiled C++, object files, `compiler/work/`, `generated/`, `out/`.
- Game-derived `Warriors.dll` or any compiled executable inside Git history.
- Local research/workspace data outside this repository.

`.gitignore` excludes all of the above. The read-only source ISO and the EUR `default.xbe` used for testing were hashed before and after the work and did not change:

- Source ISO SHA-1: `8FB6C974F14E0D805E0C938E16D9AC0A01AAFA4C`
- EUR `default.xbe` SHA-1: `1126266F440762D00303760C23990C3278025797`

## What the release archive contains

Release `v0.1.2` (alpha/experimental) attaches two files:

1. `Warriors-v0.1.2-host.zip`
   - `Warriors.exe` — built from the source in this repository; SHA-256 `9662189689c75434a91223b41f8019085b1bae30aaaaf39e284c4245f27835cd`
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
