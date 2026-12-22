# Licenses and provenance

## This repository

The host, recompiler SDK, and PC-layer additions use the **MIT License**. See [LICENSE](LICENSE).

- `warriors-recomp/` derives from [Matt-code-d/TheWarriorsRecomp](https://github.com/Matt-code-d/TheWarriorsRecomp) at commit `ab1d1060c13d92a84384b36fb8feec7481586891` (MIT, Copyright 2026 Matt-code-d / Matteo Santoro).
- [CHANGELOG.md](CHANGELOG.md) and [docs/PROVENANCE.md](docs/PROVENANCE.md) list the PC input, prompt, and overlay changes.
- `warriors-recomp/sdk/` is [TGP482/XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) (MIT, Copyright 2026 TGP482). Its license is at `warriors-recomp/sdk/LICENSE`. Third-party notices are in `warriors-recomp/sdk/THIRD_PARTY.txt`.

## The game

*The Warriors* is © Rockstar Games / Take-Two Interactive and related rights holders. This project is unofficial and unaffiliated.

This repository does not license any game content. Game content includes the disc image, `default.xbe`, WAD files, Bink movies, audio banks (XWB/XSB), textures, fonts, and extracted game files. **No such files are in this repository or in the release archive.**

You must supply your own legally obtained Xbox copy of *The Warriors*. The European multi-language (`En,Fr,De,Es,It`) `default.xbe` has SHA-1 `1126266f440762d00303760c23990c3278025797`; the North American (USA) `default.xbe` has SHA-1 `fe246a74501cd10d2ce89ca5dbda5080d2b2edcc`. The v0.4.1 host archive (`Warriors-v0.4.1-host.zip`, with a `Warriors-v0.4.1-host.tar.gz` mirror) runs either dump from one `Warriors.exe` (EUR is the default when both dumps are present; `--region usa` selects the USA dump); its Windows host code is unchanged from the v0.4.0 host archive (`Warriors-v0.4.0-host.zip`), which remains unchanged too. The earlier v0.3.0 host archive (`Warriors-v0.3.0-host.zip`) remains unchanged and runs only the EUR dump.

## Host-only release archive

The v0.4.1 GitHub Release ships **`Warriors-v0.4.1-host.zip`** and its **`Warriors-v0.4.1-host.tar.gz`** mirror, marked alpha/experimental, plus `SHA256SUMS.txt`. They contain:

- `Warriors.exe`, built from the MIT-licensed source in this repository; one executable for the EUR and USA retail dumps (fresh rebuild of the unchanged v0.4.0 Windows host code).
- the compiler bundle (`compiler/` without `work/`) that translates the player's own XBE on first launch.
- FSR 1.0 shaders (`fsr/`, including the centered-viewport `fsr/rcas.hlsl`) and Visual C++ runtime DLLs needed by the host and compiler.
- `linux/run-warriors.sh` and `linux/README.md` (MIT-licensed experimental Wine/Proton launch layer; no native Linux executable, no third-party binaries or drop-in DLLs).
- `settings.toml` (v0.4.0/v0.4.1 EUR defaults, including the `movie_hd` / `movie_hd_source` keys and the texture-pack budget/dump-manifest keys), `HOW_TO_RUN.md` (EUR and USA dumps, HD movies, Linux quick start and limits, controls, limits), documentation, notices, and an empty `assets/` folder.

The archives do not contain `Warriors.dll`, generated C++, object files, the XBE, the ISO, movie files, extracted game data, drop-in DLLs (vkd3d-proton, DXVK), Wine/Proton/umu-launcher, or `winetricks`. The player's machine generates `Warriors.dll` locally from their own disc. The optional EUR HD movie redirect reads the player's own local USA dump or HD movie folder read-only at runtime; no movie data is shipped or copied. The earlier v0.4.0 archive (`Warriors-v0.4.0-host.zip`) shipped the same host-only layout without `linux/` and remains unchanged.

Upstream's `LICENSES.md` allows release binaries for the host and tooling under the MIT-licensed project. This release uses a locally built host executable, not an upstream prebuilt binary.

## Linux launch layer (released in v0.4.1)

`linux/run-warriors.sh`, `linux/README.md`, `scripts/test_linux_launcher.sh` and `.github/workflows/linux-launcher.yml` are MIT-licensed work of this repository, like the rest of the host and PC layer. They are a **Wine/Proton launch layer, not a native Linux build**, and they ship no game data and no third-party binaries. The scripts and `linux/README.md` are included in the v0.4.1 host archives (`Warriors-v0.4.1-host.zip` and `.tar.gz`, with `linux/run-warriors.sh` mode 0755 in the tar.gz); the mock tests and CI workflow are in the repository only.

- The wrapper only orchestrates runtimes the user installs separately: umu-launcher, Steam Proton (Valve/Proton or GE-Proton), Wine, `winetricks` (which downloads the native 64-bit fxc2 `d3dcompiler_47.dll` and Microsoft's 32-bit DLL for the user's own prefix), and on Steam Deck Protontricks. Each remains under its own licence and is not redistributed here or in the release archive.
- Optional plain-Wine drop-ins (vkd3d-proton `d3d12.dll` + `d3d12core.dll`, DXVK `dxgi.dll`) are LGPL-2.1 projects. They are **not bundled**: the user downloads them from their official releases into `linux/vkd3d-proton/x64/` and `linux/dxvk/x64/` (or points `WARRIORS_VKD3D_PROTON_DIR` / `WARRIORS_DXVK_DIR` at extracted releases). Those folders are git-ignored and must never be committed.
- The v0.4.1 host archives stay host/tooling-only: no `Warriors.dll`, generated C++, ISO, XBE, movie, texture, save or third-party DLL is added to the archive.

## Third-party components

| Component | License | Notice |
|---|---|---|
| XboxXBERecomp runtime and recompiler | MIT | `warriors-recomp/sdk/LICENSE` |
| toml++, Dear ImGui, AMD FidelityFX FSR 1.0 | MIT | `warriors-recomp/sdk/THIRD_PARTY.txt` |
| SDL 3 | zlib | `warriors-recomp/sdk/THIRD_PARTY.txt` |
| Clang / LLD (in the host archive's compiler bundle) | Apache-2.0 with LLVM Exception | `LLVM-LICENSE.txt` in the release archive |
| Microsoft Visual C++ runtime DLLs | Microsoft redistributable terms |  |

## Screenshots

Images under `docs/media/` are documentation captures from the maintainer's test sessions, plus two diagrams drawn for the README. They are not extracted game assets. *The Warriors* imagery remains the property of its rights holders.
