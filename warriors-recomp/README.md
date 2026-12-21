# The Warriors Recomp — source tree

This folder holds the host, the PC input/overlay layer, and the bundled XboxXBERecomp SDK. The project README is one level up: [`../README.md`](../README.md).

## Layout

| Path | Contents |
|---|---|
| `src/common/` | Game metadata (including the EUR/USA region table in `game_info.cpp`), APU clock, and `pc_overlay.cpp` (ImGui control overlay) |
| `src/game/` | Game hooks shared by the EUR and USA dumps (identical XBE sections): timing, audio, movies, prompts, draw distance |
| `sdk/` | XboxXBERecomp runtime, recompiler, XDK signatures, and build glue (MIT); `sdk/runtime/app/region.cpp` holds the active dump region |
| `config/game.toml` | Recompiler configuration (symbols, partitions, code sections); valid for both the EUR and USA `default.xbe` because every XBE section is byte-identical |
| `assets/` | Your local game files (ignored; never commit) |
| `generated/` | Recompiled C++ output (ignored; never commit) |
| `out/` | Local build output (ignored; never commit) |

## Quick build

Put your legally obtained EUR or USA `default.xbe` (and its game folders under `assets/` for direct runs), install Visual Studio 2022 Build Tools with the Clang, CMake, and Ninja components, then run:

```bat
build.bat
```

One `Warriors.exe` runs either retail dump: at launch it hashes the dump's `default.xbe` against the EUR and USA profiles (different XBE hashes, identical code sections) and selects the console region (EUR PAL-I 50 Hz or USA NTSC-M 60 Hz), per-region settings/HDD/log/quick-slot files and the local DLL work folder. With both dumps in `assets/`, EUR is the default and `--region usa` selects the USA dump. For the exact clean-build setup used for v0.1.1 (Clang/LLD bundle workarounds, compiler flags, and test results), see [`../docs/BUILDING.md`](../docs/BUILDING.md).

The game's code is never part of this repository. `xbe_recomp.exe` translates your `default.xbe` into C++ locally, and `Warriors.dll` is linked from those local files. Do not commit `assets/`, `generated/`, `out/`, or `compiler/work/`.
