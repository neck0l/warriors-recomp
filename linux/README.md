# The Warriors Recomp on Linux (Wine/Proton launch layer, experimental)

This folder runs the same Windows host (`Warriors.exe` and the locally built `Warriors.dll`) through umu-launcher, Steam Proton or plain Wine. There is no native Linux executable and no game data here or in the release archive: bring your own legally obtained European (PAL) or North American (USA / NTSC) Xbox dump (`assets/default.xbe` or `assets/*.iso`). Status: experimental / alpha.

## What you need

- x86-64 Linux with a Vulkan 1.3 GPU driver (Mesa RADV/ANV, NVIDIA or Intel; vkd3d-proton needs descriptor indexing and `VK_EXT_robustness2`). Software lavapipe works for testing but is very slow.
- PipeWire or PulseAudio (Wine's XAudio2 needs it; without one the game can crash at startup or stay silent).
- Steam with Proton 11.0 / 10.0 / Experimental / GE-Proton, umu-launcher (`umu-run`), or Wine 11 (Wine 9+ may work) plus the plain-Wine drop-ins below.
- Your own EUR or USA dump in `assets/`, and the extracted host package in a writable folder with about 1 GB free.

## Steam Deck / Steam desktop

Steam supplies Proton, vkd3d-proton, DXVK's `dxgi.dll` and FAudio; you only add the game and install the native HLSL compiler once.

1. Extract the host archive to a writable folder (for example `~/Games/WarriorsRecomp`) and put your dump in `assets/` (`assets/Warriors_EUR.iso` or `assets/Warriors_USA.iso`).
2. Steam (Desktop Mode on Steam Deck): Add a Non-Steam Game -> `Warriors.exe` in that folder.
3. Properties -> Compatibility -> force Proton 11.0, Proton - Experimental or GE-Proton 11+ (Proton 10.0 also bundles vkd3d-proton 3.x). Add `--region usa` in Launch Options only if both dumps are present and you want the USA dump (EUR is the default; a USA-only `assets/` is detected automatically).
4. One-time required step: install native `d3dcompiler_47` in that shortcut's prefix. Proton ships Wine's builtin HLSL compiler, which rejects the game's shaders (`E5000` on `1.#INF`); without the native compiler the game boots but movies and 3D do not render. On Steam Deck: install Protontricks once (`flatpak install flathub com.github.Matoking.protontricks`), then run `flatpak run com.github.Matoking.protontricks -c 'winetricks -q d3dcompiler_47' <shortcut-name>` (or use the Protontricks GUI: Install a Windows DLL or component -> `d3dcompiler_47`). Alternatively launch once through the wrapper with `--runtime proton --prefix <dir> --setup-only --proton <Proton dir>` and point Steam at that prefix.
5. Launch from Steam. First start builds `Warriors.dll` from your dump (progress window; about 1–3 minutes on a desktop, up to 5–15 minutes on a Steam Deck); press Enter or Start at *The game is ready*. Later launches reuse the DLL, and switching dumps restores the other region's cached DLL without compiling.
6. Controls match Windows (see the main [README](../README.md#controls)): F1 toggles mouse capture, Esc frees the cursor / opens the pause menu in 3D gameplay, F4 toggles the overlay, F5/F6 are Quick Save / Load.

After the first run, `logs/warriors.log` (`logs/warriors-usa.log` for USA) should show no `compile failed` lines from `d3d12`.

## Desktop Linux without adding to Steam

```sh
# From the extracted host package folder (the one with Warriors.exe):
bash linux/run-warriors.sh --doctor      # read-only environment report
bash linux/run-warriors.sh --setup-only  # prepare the prefix, then exit
bash linux/run-warriors.sh               # auto-pick runtime, launch (EUR default)
bash linux/run-warriors.sh --region usa  # run the USA dump when both are present
```

Runtime order: `umu-run` if on `PATH` (prefix `<prefix>/umu-prefix`, using the discovered Steam Proton or `--proton` / `PROTONPATH`); else Steam Proton (prefix `<prefix>/compatdata/pfx`; preference Proton - Experimental, newest numbered Proton, then `GE-Proton*`); else plain Wine when `wine` is on `PATH` and the vkd3d-proton and DXVK drop-ins exist (prefix `<prefix>/wine`). The dedicated prefix defaults to `${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp/`; `~/.wine` is never used. `--prefix DIR` (or `WARRIORS_PREFIX`) changes it.

umu caveat: automatic prefix preparation (`wineboot` and the native `d3dcompiler_47` install) needs a discoverable Steam Proton or `--proton PATH`. With only `umu-run` and no Proton, the wrapper warns, prints manual steps, `--setup-only` exits 1, and a launch continues with the builtin compiler. Pass `--proton PATH`, or copy native `d3dcompiler_47.dll` into `umu-prefix/drive_c/windows/system32/` yourself (for example with `--d3dcompiler47 PATH`). Real `umu-run` was not tested.

### Wrapper options

`bash linux/run-warriors.sh --help` lists every option: `--region eur|usa`, `--runtime auto|umu|proton|wine`, `--proton PATH`, `--prefix DIR`, `--game-dir DIR`, `--d3dcompiler47 PATH`, `--setup-only`, `--doctor`, `--dry-run`, `--debug`, `-h`/`--help`, and `--` followed by extra arguments for `Warriors.exe`. Environment overrides: `WARRIORS_RUNTIME`, `WARRIORS_PROTON` / `PROTONPATH`, `WARRIORS_PREFIX`, `WARRIORS_GAME_DIR`, `WARRIORS_D3DCOMPILER47`, `WARRIORS_VKD3D_PROTON_DIR`, `WARRIORS_DXVK_DIR`, `GAMEID` (default `0`), `WINEDLLOVERRIDES` (appended), `WINEDEBUG`. `--region` is validated by the wrapper and forwarded to `Warriors.exe`; the wrapper reports the dumps it sees in `assets/` and warns about missing dumps or a missing `Warriors.dll`.

### What the wrapper prepares (one-time, idempotent)

| Runtime | Prefix | Components checked / installed | `WINEDLLOVERRIDES` |
|---|---|---|---|
| `umu` | `<prefix>/umu-prefix` | native `d3dcompiler_47.dll` (Proton bundles vkd3d-proton, DXVK `dxgi.dll`, FAudio); automatic setup needs a discoverable Proton or `--proton PATH` | `d3dcompiler_47=n` |
| `proton` | `<prefix>/compatdata/pfx` | native `d3dcompiler_47.dll` (Proton bundles the rest) | `d3dcompiler_47=n` |
| `wine` | `<prefix>/wine` | vkd3d-proton `d3d12.dll` + `d3d12core.dll`, DXVK `dxgi.dll`, native `d3dcompiler_47.dll` | `d3d12,d3d12core,dxgi,d3dcompiler_47=n` |

Fresh prefixes run `wineboot -i` once. Native `d3dcompiler_47.dll` (required because Wine's builtin compiler rejects the game's shaders) comes from `--d3dcompiler47 PATH` / `WARRIORS_D3DCOMPILER47` (a builtin copy is rejected) or `winetricks -q d3dcompiler_47` (needs network; fxc2 64-bit plus Microsoft's 32-bit DLL); otherwise the wrapper prints manual commands and keeps going with a warning, and `--setup-only` exits non-zero. `d3dcompiler_47=n` is added only when the native DLL is present. Plain-Wine drop-ins (not bundled): vkd3d-proton `d3d12.dll` + `d3d12core.dll` (3.2 tested) in `linux/vkd3d-proton/x64/` or `WARRIORS_VKD3D_PROTON_DIR`, and DXVK's `dxgi.dll` (2.1+, 3.2.1 tested) in `linux/dxvk/x64/` or `WARRIORS_DXVK_DIR`; the wrapper copies them into `system32` when they differ and writes `.warriors-wine-provisioned` in the prefix base. Warnings cover software or missing Vulkan, missing audio server (a set `PULSE_SERVER` is trusted without probing), free disk space below 2 GB on first build, and missing/mismatched dumps.

### Plain Wine example

```sh
# Get the DLLs from the official releases (not included in this repo/archive):
#   https://github.com/HansKristian-Work/vkd3d-proton/releases  (vkd3d-proton-3.2.tar.zst -> x64/d3d12*.dll)
#   https://github.com/doitsujin/dxvk/releases                 (dxvk-3.2.1.tar.gz -> x64/dxgi.dll)
mkdir -p linux/vkd3d-proton/x64 linux/dxvk/x64
tar --zstd -xf vkd3d-proton-3.2.tar.zst
cp vkd3d-proton-3.2/x64/d3d12.dll vkd3d-proton-3.2/x64/d3d12core.dll linux/vkd3d-proton/x64/
tar -xzf dxvk-3.2.1.tar.gz
cp dxvk-3.2.1/x64/dxgi.dll linux/dxvk/x64/

bash linux/run-warriors.sh --runtime wine --setup-only
bash linux/run-warriors.sh --runtime wine --region eur
# Already have winetricks' native d3dcompiler_47.dll (or want no network)?
bash linux/run-warriors.sh --runtime wine --d3dcompiler47 /path/to/d3dcompiler_47.dll
```

The wrapper is POSIX `sh`, uses LF endings and quotes paths with spaces.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Movies are black/missing and the log shows `d3d12: vs_5_0 compile failed: ... E5000` | Native `d3dcompiler_47` is missing. Install it (Protontricks, `winetricks -q d3dcompiler_47` or `--d3dcompiler47 PATH`), delete `shader_cache/`, relaunch. |
| Plain Wine crashes right after `d3d: CreateDevice` (`QueryInterface ... E_NOINTERFACE`) | DXVK's `dxgi.dll` is missing or wrong; put it in `linux/dxvk/x64/` or set `WARRIORS_DXVK_DIR`. |
| Crash or silence around `XAudio2` | No audio server. Start PipeWire or PulseAudio for your user session (headless setups need a null sink). |
| Texture dump logs `texture dump: ...png not written (0x80004001)` | Wine 11's WIC PNG encoder is unsupported. Use `texture_dump_format = 1` for DDS dumps; PNG replacement packs work. |
| Black screen, `vulkaninfo` fails, or very low FPS | Missing Vulkan 1.3 driver or software `llvmpipe`/`lavapipe` in use. Install Mesa RADV/ANV or your vendor driver. |
| `Linking Warriors.dll failed...` | Another copy of `Warriors.exe` is still running in the same prefix. Close it and relaunch. |
| First launch seems stuck | It is compiling `Warriors.dll` (progress window, then *The game is ready*). |
| Stutter or pacing issues on a real GPU | Try another Proton (Experimental or current GE-Proton), or `VKD3D_CONFIG=no_descriptor_heap`. |
| `--region usa` shows an error dialog | USA dump is not in `assets/`. Add it or omit `--region`. |
| `plain Wine needs both vkd3d-proton ... and DXVK's dxgi.dll ...` | See [Plain Wine example](#plain-wine-example); or use Proton/umu. |

Logs are beside `Warriors.exe`: `logs/warriors.log` (EUR), `logs/warriors-usa.log` (USA), `logs/compile.log` (first-run build). Use `--debug` or `WINEDEBUG=+dxgi` / `VKD3D_DEBUG=warn` for deeper traces.

## Tested and not tested

Verified in clean Linux containers (Ubuntu 24.04, WineHQ 11.0, DXVK 3.2.1, vkd3d-proton 3.2, native `d3dcompiler_47` via `winetricks -q d3dcompiler_47`, Mesa 25.2.8 lavapipe software Vulkan, Xvfb 1280×720, PulseAudio null sink, read-only ISOs), launched through `bash linux/run-warriors.sh --runtime wine`, and re-checked on clean extractions of the exact `Warriors-v0.4.1-host.zip` and `.tar.gz`:

- Static/mock: `bash -n`, `sh -n`, `dash -n`, ShellCheck 0.9.0 clean, LF clean, YAML parse, `scripts/test_linux_launcher.sh` 245 passed / 0 failed.
- Wrapper: `--help`, `--doctor`, `--dry-run`, `--setup-only` (fresh, idempotent, drop-in copy, winetricks install, `--d3dcompiler47` including space paths, reuse, builtin DLL rejected, missing-native warning + rc 1, umu no-Proton caveat with a mock `umu-run`).
- EUR and USA: first-run DLL builds under Wine (about 97–124 s; 268 files, `compile.log` 41 lines, 0 errors), `CreateDevice 640x480` at 50 Hz for EUR, `CreateDevice 1280x720` at 60 Hz for USA, HD redirect and quad fit, native `_hd` movies (`logo_hd.bik` 391,896 bytes, `plogo_hd.bik` 3,979,612 bytes, `l1_in_hd.bik` 66,178,888 bytes, `l99_in_hd.bik` 40,871,588 bytes), title/tutorial/overlay, F5 `savestate/quick.wrs` (165,309,041 and 165,309,001 bytes in two runs; `WRSSNAP1` v3, 10 chunks) and `savestate/quick_usa.wrs`, F6 same session and relaunch, `settings_usa.toml` (`fps_cap = 60`), cached DLL restore, USA-only auto-detect.
- FSR / textures: `easu.hlsl` + `rcas.hlsl` compiled and logged with `present_look` `vivid` and `off`; PNG dump logs `texture dump: ...png not written (0x80004001)` and leaves zero-byte `.png` placeholders plus `manifest.json`; `texture_dump_format = 1` writes valid `.dds` files (218/218 in the final archive pass); a 3-file synthetic PNG replacement pack was decoded and uploaded.
- Independent verification on a separate clean `ubuntu:24.04` container reproduced the mock suite 245/0, wrapper setup/error paths, EUR/USA builds, HD movies, F5/F6, FSR looks, DDS dump, PNG replacement pack and clean exits (`Exit (0)`, wrapper rc 0) with 0 shader compile failures; 8 wrapper-launched sessions exited 0 on the exact zip/tar.gz; ISO SHA-1s unchanged.

Not verified (needs real Linux hardware): real GPU drivers (RADV/NVK/Intel), performance and pacing, Proton itself (10.0/11.0/Experimental/GE-Proton), umu-launcher itself (mock/dry-run only), Steam Deck / gamescope and mouse-look feel, audio by ear (container audio went to a null sink), gamepads, system link, long sessions, full missions/minigames/cutscenes, other distributions. A benign vkd3d-proton swapchain-recreate message at shutdown leaves exit code 0.

Optional `1.#INF` shader-source fix (evaluated, not included): replacing the two `1.#INF` / `-1.#INF` literals in `sdk/runtime/gpu/shaders.cpp` with `asfloat(0x7f800000)` / `asfloat(0xff800000)` was probed: Wine 11's builtin `d3dcompiler_47` rejects the literal (`E5000`) and accepts the `asfloat` form, and native fxc2 accepts both. The change is not in v0.4.1, so native `d3dcompiler_47` remains required.

## Files and licences

- `linux/run-warriors.sh`: POSIX `sh` launch wrapper (MIT, same as this repository). `linux/README.md`: this file.
- `scripts/test_linux_launcher.sh` and `.github/workflows/linux-launcher.yml`: mock-runtime tests and CI checks (no game data, ISO, XBE or Windows DLL).
- No third-party binaries are bundled. Optional plain-Wine drop-ins (vkd3d-proton, DXVK) are LGPL-2.1 projects the user downloads separately; `winetricks`, `umu-launcher`, Proton, Wine, Protontricks and distribution Vulkan/audio packages are separate installs under their own licences.

See [docs/PROVENANCE.md](../docs/PROVENANCE.md) for repository provenance and the main [README.md](../README.md) for controls, settings, per-region files and known alpha limits.
