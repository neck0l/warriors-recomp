# Licenses and provenance

## This repository

The original host, recompiler SDK, and PC-layer work in this repository are licensed under the **MIT License**. See [LICENSE](LICENSE).

- `warriors-recomp/` is derived from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at commit `ab1d1060c13d92a84384b36fb8feec7481586891` (MIT, Copyright 2026 Matt-code-d / Matteo Santoro).
- The PC input and overlay changes in this release are described in [CHANGELOG.md](CHANGELOG.md) and [docs/PROVENANCE.md](docs/PROVENANCE.md).
- `warriors-recomp/sdk/` is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT, Copyright 2026 TGP482). Its license is at `warriors-recomp/sdk/LICENSE`; third-party notices are in `warriors-recomp/sdk/THIRD_PARTY.txt`.

## The game

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated.

Nothing from the game is licensed by this repository. That includes the disc image, `default.xbe`, WAD files, Bink movies, audio banks (XWB/XSB), textures, fonts, and extracted game files. **No such files are in this repository or in the release archive.**

You must supply your own legally obtained European multi-language (`En,Fr,De,Es,It`) Xbox copy of *The Warriors*. The EUR `default.xbe` this project targets has SHA-1 `1126266f440762d00303760c23990c3278025797`.

## Host-only release archive

The GitHub Release ships **`Warriors-v0.1.2-host.zip`** only (alpha/experimental). It contains:

- `Warriors.exe`, built from the MIT-licensed source in this repository;
- the compiler bundle (`compiler/` without `work/`) used to translate the player's own XBE on first launch;
- FSR shaders and Visual C++ runtime DLLs needed by the host and compiler;
- documentation, notices, and a clean `assets/` folder.

It does **not** contain `Warriors.dll`, generated C++, object files, the XBE, the ISO, or any extracted game data. `Warriors.dll` is generated locally on the player's machine from their own disc.

Upstream's `LICENSES.md` explicitly provides for release binaries of the host and tooling under the MIT-licensed project. This release uses a locally built host executable, not an upstream prebuilt binary.

## Third-party components

| Component | License / notice |
|---|---|
| XboxXBERecomp runtime and recompiler | MIT — `warriors-recomp/sdk/LICENSE` |
| toml++, Dear ImGui, AMD FidelityFX FSR 1.0 | MIT — `warriors-recomp/sdk/THIRD_PARTY.txt` |
| SDL 3 | zlib — `warriors-recomp/sdk/THIRD_PARTY.txt` |
| Clang / LLD (in the host archive's compiler bundle) | Apache-2.0 with LLVM Exception — `LLVM-LICENSE.txt` in the release archive |
| Microsoft Visual C++ runtime DLLs | Microsoft redistributable terms |

## Screenshots

Images under `docs/media/` are documentation captures from the maintainer's own test session (plus two diagrams drawn for this README). They are not extracted game assets. *The Warriors* imagery remains the property of its rights holders.
