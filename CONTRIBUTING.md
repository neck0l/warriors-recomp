# Contributing

This repository holds the Windows host, the PC input/prompt/overlay layer, and the bundled XboxXBERecomp SDK for *The Warriors Recomp* (EUR + USA retail targets, Title ID `5454009B`, one `Warriors.exe` since v0.4.0; EUR + USA support merged at `3444f89`). Changes are accepted when they are scoped, verified, and fit the existing layers.

## Scope and pull requests

- One branch, one purpose. Keep a fix, feature, or documentation change scoped to its branch and milestone; do not bundle unrelated edits, formatting churn, or drive-by refactors.
- No cosmetic or AI-generated rewrites, and no unverified tweaks. If you cannot explain what changed, why it is needed, and how it was tested, do not open a pull request.
- No fake stubs or shortcut workarounds. Do not add dummy or empty functions, hardcoded `return true`/`return 0` bypasses, placeholder TODOs, or mocked runtime paths just to make a build or test pass. Partial or unimplemented modules must be labeled as such in code and in the pull request.
- Match the target branch and milestone. Do not mix work from an experimental branch into `main` or into an unrelated branch unless a maintainer asks for it.
- Keep pull requests small enough to review. Split independent changes.

## Reuse existing layers

Extend the existing runtime, hook, input, audio, and GPU paths instead of adding a parallel helper or a second API for the same purpose:

- `warriors-recomp/sdk/runtime/`: runtime services, including `core/input.cpp`, `app/settings.cpp`, `app/region.cpp` (active dump region and `--region` policy), `audio/`, and `gpu/`.
- `warriors-recomp/src/game/`: game hooks and adapters shared by the EUR and USA dumps (their XBE sections are byte-identical): `hooks.cpp`, `pc_context_hooks.cpp`, `pc_prompts.cpp`, `timing.cpp`, `dsound.cpp`, `xact_eur.cpp`, `d3d.cpp`, `movies.cpp`, `drawdist.cpp`.
- `warriors-recomp/src/common/`: shared PC-layer state and UI (`pc_context.h`, `pc_context.cpp`, `pc_overlay.cpp`, `game_info.cpp` with the EUR/USA region table).

Follow the naming, logging, error handling, and style of the surrounding code. Change the existing path when it already owns the behavior. Game data on disc stays read-only at runtime; prompt and HUD rewrites happen at draw/measure time, as the existing hook code does.

## Protected artifacts and hygiene

Never commit, push, or attach:

- Disc images (`.iso`, `.xcp`), `default.xbe`, or extracted game data (textures, fonts, string or Lua dumps, saves).
- Game media: `WAD`, `BIK`, `XWB`, `XSB`.
- `Warriors.dll`, `compiler/work/`, or any recompiled/generated C++ (`warriors-recomp/generated/`).
- Build output and local state: `out/`, `build/`, object files, PDBs, logs, local `hdd/`.

Keep reference trees, disc dumps, and other local inputs read-only; do not edit them in place. Do not paste game code or extracted game content into issues, pull requests, or logs. Do not force-add files covered by `.gitignore`.

`LICENSE` (MIT), `LICENSES.md`, `warriors-recomp/sdk/LICENSE`, and `warriors-recomp/sdk/THIRD_PARTY.txt` govern use and redistribution. New third-party code must be license-compatible, and its notice must be added to the relevant file. Before committing, run `git status` and `git diff --check`.

## Verification

- Build with `warriors-recomp\build.bat` or the CMake/Ninja route in `docs/BUILDING.md`, then test the behavior you changed.
- State what you ran: build result, test steps, and observed outcome. For release assets, record exact SHA-256 hashes of the shipped files.
- Linux launch-layer changes (`linux/`, `scripts/test_linux_launcher.sh`, `.github/workflows/linux-launcher.yml`): keep `linux/run-warriors.sh` POSIX `sh` with LF endings, run `shellcheck -s sh linux/run-warriors.sh`, `shellcheck -s bash scripts/test_linux_launcher.sh` and `bash scripts/test_linux_launcher.sh` (mock runtimes only; no Wine, ISO or game data). Never add game data, ISOs, XBEs, `Warriors.dll`, or third-party DLL drop-ins under `linux/`; describe it as an experimental Wine/Proton launch layer, not a native Linux build.
- Call out what you did not test: unverified edge cases, input states, missions, or hardware.
- Do not fabricate test results or reuse logs and hashes from an older binary for a new build. A compile-only change is acceptable if it is labeled compile-only.

## Releases

Releases go through GitHub Releases and are published by maintainers. Do not push tags or create or edit releases without maintainer coordination.

When preparing a release:

- Mark in-progress builds accurately, for example **Alpha / Experimental**, in the release title, notes, and README.
- Include the BYO-disc notice: no ISO, XBE, WAD/BIK/XWB/XSB, generated C++, or `Warriors.dll` is shipped; players must supply their own legally obtained European or North American Xbox disc. Host-only archives keep that layout.
- Attach `SHA256SUMS.txt` covering the exact attached asset(s), and list the exact SHA-256 of shipped binaries in the notes. Checksums must match the uploaded files.
- Keep the release scoped to its milestone. Put unrelated cleanup or unrequested changes in a separate branch or pull request.
