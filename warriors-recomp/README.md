# The Warriors Recomp — source tree

This folder holds the host, the PC input/overlay layer, and the bundled XboxXBERecomp SDK. The project README is one level up: [`../README.md`](../README.md).

## Layout

| Path | Contents |
|---|---|
| `src/common/` | Game metadata, APU clock, and `pc_overlay.cpp` (ImGui control overlay) |
| `src/game/` | EUR-specific host hooks (timing, audio, movies, draw distance) |
| `sdk/` | XboxXBERecomp runtime, recompiler, XDK signatures, and build glue (MIT) |
| `config/game.toml` | EUR recompiler configuration (symbols, partitions, code sections) |
| `assets/` | Your local game files (ignored; never commit) |
| `generated/` | Recompiled C++ output (ignored; never commit) |
| `out/` | Local build output (ignored; never commit) |

## Quick build

Put your legally obtained EUR `default.xbe` and game folders under `assets/`, install Visual Studio 2022 Build Tools with the Clang, CMake, and Ninja components, then run:

```bat
build.bat
```

For the exact clean-build setup used for v0.1.1 (Clang/LLD bundle workarounds, compiler flags, and test results), see [`../docs/BUILDING.md`](../docs/BUILDING.md).

The game's code is never part of this repository. `xbe_recomp.exe` translates your `default.xbe` into C++ locally, and `Warriors.dll` is linked from those local files. Do not commit `assets/`, `generated/`, `out/`, or `compiler/work/`.
