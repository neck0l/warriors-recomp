# The Warriors Recomp on Linux (Wine/Proton launch layer, experimental)

**Scope: this is a Wine/Proton launch layer, not a native Linux build.** The
Linux support in this folder runs the same Windows host (`Warriors.exe` and the
locally built `Warriors.dll`) that ships in the Windows host package, through
umu-launcher, Steam Proton, or plain Wine. There is no native Linux executable
and no game data in this repository or in the release archive: bring your own
legally obtained European (PAL) or North American (USA/NTSC) Xbox dump
(`assets/default.xbe` or `assets/*.iso`).

**Status: experimental / alpha.** The Windows host runs under Wine, and the
wrapper in this folder prepares a dedicated Wine/Proton prefix. See
[Tested and not tested](#tested-and-not-tested) for exactly what was verified
(clean Linux container with software Vulkan) and what still needs real Linux
hardware (real GPU, Steam Deck/gamescope, Proton/umu-launcher themselves,
audio by ear, gamepad, mouse-look feel).

## What you need

- x86-64 Linux with a **Vulkan 1.3** GPU driver (Mesa RADV or ANV, NVIDIA, or
  Intel; vkd3d-proton requires Vulkan 1.3 with descriptor indexing and
  `VK_EXT_robustness2`). Software lavapipe works for testing but is very slow.
- A working **PipeWire or PulseAudio** audio server (Wine's XAudio2 needs it;
  without a sound server the game can crash at startup or stay silent).
- One of: **Steam with Proton 11.0 / Proton 10.0 / Proton - Experimental /
  GE-Proton**, **umu-launcher** (`umu-run`), or **Wine 11** (distro Wine 9+ may
  work) plus the plain-Wine drop-ins below.
- Your own legally obtained **EUR or USA** Xbox dump in `assets/`.
- The extracted host package in a **writable** folder (ext4/home recommended,
  not a read-only or oddly mounted path). About 1 GB free for the local build
  plus the game cache; the archive has no `Warriors.dll`, generated C++, or
  game data.

## Quick start: Steam Deck / Steam desktop (recommended on Steam)

Steam already supplies Proton, vkd3d-proton, DXVK's `dxgi.dll` and FAudio. You
only need to add the game to Steam and install the native HLSL compiler once.

1. Extract the host archive to a writable folder, for example
   `~/Games/WarriorsRecomp`, and put your dump in `assets/` (for example
   `assets/Warriors_EUR.iso` or `assets/Warriors_USA.iso`).
2. In Steam (Desktop Mode on Steam Deck): **Add a Non-Steam Game** → browse to
   `Warriors.exe` inside that folder.
3. Game **Properties → Compatibility → Force the use of a specific Steam Play
   compatibility tool** → **Proton 11.0**, **Proton - Experimental** (or
   **GE-Proton 11+**; Proton 10.0 also bundles vkd3d-proton 3.x). In **Launch
   Options**, add `--region usa` only if both dumps are in `assets/` and you
   want the USA dump (EUR is the default when both are present; a USA-only
   `assets/` is detected automatically).
4. **One-time required step: install native `d3dcompiler_47` in that shortcut's
   prefix.** Proton ships Wine's builtin HLSL compiler, which rejects the
   game's shaders (`E5000` on `1.#INF`); without the native compiler the game
   boots but movies and 3D do not render. On Steam Deck (Desktop Mode):
   - Install Protontricks once:
     `flatpak install flathub com.github.Matoking.protontricks`
   - Run it against the non-Steam shortcut and let it install the component:
     `flatpak run com.github.Matoking.protontricks -c 'winetricks -q d3dcompiler_47' <shortcut-name>`
     (or open Protontricks → select the shortcut → *Install a Windows DLL or
     component* → `d3dcompiler_47`). In the GUI, the shortcut may appear as
     its own name or under "Non-Steam Game".
   - Alternatively, launch once through the wrapper (below) with
     `--runtime proton --prefix <dir> --setup-only --proton <Proton dir>` so
     it prepares a dedicated prefix, and point Steam at that prefix if you
     prefer not to touch Steam's own `compatdata`.
5. Launch from Steam. On first start `Warriors.exe` compiles `Warriors.dll`
   locally from your own dump and shows a progress window: allow about 1–3
   minutes on a desktop and up to **5–15 minutes on a Steam Deck** (the
   emulated game runs through Wine/Proton). Press **Enter** or click **Start**
   when *The game is ready* appears. Later launches reuse the DLL; switching
   dumps restores the other region's cached DLL without a compiler run.
6. Controls are the same as on Windows (mouse/keyboard, or a controller through
   SDL3/XInput with Steam Input). See the main [README](../README.md#controls)
   for the full control table. F4 toggles the overlay, F5/F6 are Quick
   Save/Quick Load, F1 toggles mouse capture, Esc frees the cursor / opens the
   pause menu in 3D gameplay.

Check `logs/warriors.log` (`logs/warriors-usa.log` for USA) after the first
run: there should be no `compile failed` lines from `d3d12`.

## Quick start: desktop Linux without adding to Steam

Use the wrapper in this folder. Run it with `bash` (works even if the archive
did not preserve the executable bit):

```sh
# From the extracted host package folder (the one with Warriors.exe):
bash linux/run-warriors.sh --doctor      # read-only environment report
bash linux/run-warriors.sh --setup-only  # prepare the prefix, then exit
bash linux/run-warriors.sh               # auto-pick runtime, launch (EUR default)
bash linux/run-warriors.sh --region usa  # run the USA dump when both are present
```

The wrapper auto-detects a runtime in this order:

1. **`umu-run`** (umu-launcher) if it is on `PATH`. It uses the discovered
   Steam Proton (or `--proton` / `PROTONPATH`) as `PROTONPATH`; without one,
   umu-run falls back to its own default Proton. Prefix:
   `<prefix>/umu-prefix`. **umu caveat:** automatic prefix preparation
   (`wineboot` and the native `d3dcompiler_47` install) needs a discoverable
   Steam Proton or `--proton PATH` because the wrapper uses that Proton's
   `wine` binary. With only `umu-run` and no Proton found, the wrapper warns,
   prints the manual install steps, `--setup-only` exits 1, and a launch
   continues with Wine's builtin compiler (shaders fail). In that case pass
   `--proton PATH` so the wrapper can prepare the prefix, or install native
   `d3dcompiler_47.dll` into `umu-prefix/drive_c/windows/system32/` yourself
   (Protontricks, or `--d3dcompiler47 PATH` which copies the DLL into the
   prefix even without a Proton binary; a not-yet-created prefix is then
   initialized by `umu-run` on first launch). This no-Proton umu path is
   covered by mock tests and `--dry-run` only; real `umu-run` was not tested.
2. **Steam Proton**: the `proton` script under `~/.steam/steam`,
   `~/.local/share/Steam`, `~/.steam/root`, Flatpak Steam
   (`~/.var/app/com.valvesoftware.Steam/.local/share/Steam`), `/usr/share/steam`,
   `compatibilitytools.d`, or `PATH`. Preference order: `Proton - Experimental`,
   then the newest numbered `Proton` (for example 11.0 before 10.0), then
   `GE-Proton*`. Prefix: `<prefix>/compatdata/pfx` with
   `STEAM_COMPAT_DATA_PATH=<prefix>/compatdata`.
3. **Plain Wine** (only when `wine` is on `PATH` **and** the vkd3d-proton and
   DXVK `dxgi.dll` drop-ins exist; see below). Prefix: `<prefix>/wine`.

The dedicated prefix defaults to
`${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp/`; `~/.wine` is never
used. `--prefix DIR` (or `WARRIORS_PREFIX`) changes the base directory.

### Wrapper options

```
bash linux/run-warriors.sh [options] [-- extra args for Warriors.exe]

  --region eur|usa        Force EUR (PAL 50 Hz) or USA (NTSC 60 Hz). Omitted:
                          auto-detect, EUR default when both dumps are present.
  --runtime auto|umu|proton|wine   Runtime (default: auto, order above).
  --proton PATH           Proton directory containing the 'proton' script.
  --prefix DIR            Base directory for the dedicated prefix.
  --game-dir DIR          Host package folder (default: parent of linux/).
  --d3dcompiler47 PATH    Copy this native 64-bit d3dcompiler_47.dll into the
                          prefix's system32 instead of running winetricks.
  --setup-only            Prepare the prefix and exit (no launch).
  --doctor                Read-only environment/prefix/game report.
  --dry-run               Print resolved runtime/prefix/command; change nothing.
  --debug                 Verbose Wine/Proton logging (WINEDEBUG=fixme-all,
                          warn+all; PROTON_LOG=1 for Proton).
  -h, --help              Show help.

  --                      Everything after -- is passed to Warriors.exe
                          (for example: -- --region usa).
```

Environment overrides: `WARRIORS_RUNTIME` (same values as `--runtime`),
`WARRIORS_PROTON` / `PROTONPATH`, `WARRIORS_PREFIX`, `WARRIORS_GAME_DIR`,
`WARRIORS_D3DCOMPILER47`, `WARRIORS_VKD3D_PROTON_DIR`, `WARRIORS_DXVK_DIR`,
`GAMEID` (umu game id, default `0`), `WINEDLLOVERRIDES` (appended), `WINEDEBUG`
(respected if set). `WINEESYNC` / `WINEFSYNC` are never overridden.

`--region` is validated by the wrapper before launching (the game's own error
dialog would otherwise block), and forwarded to `Warriors.exe` as
`--region <value>`. The wrapper also reports the dumps it sees in `assets/`,
warns if none are present, warns when `--region` does not match any dump name,
and reminds you about the first-run local DLL build when `Warriors.dll` is
absent. Passing `--region usa` (or `--region=usa`) as an extra argument after
`--` also works; the wrapper simply forwards it.

### What the wrapper prepares (one-time, idempotent)

| Runtime | Prefix | Components the wrapper checks / installs | `WINEDLLOVERRIDES` |
|---|---|---|---|
| `umu` | `<prefix>/umu-prefix` | native `d3dcompiler_47.dll` (Proton bundles vkd3d-proton, DXVK `dxgi.dll`, FAudio); automatic setup requires a discoverable Steam Proton or `--proton PATH` — with only `umu-run` and no Proton, the wrapper warns, prints the manual steps, `--setup-only` exits 1, and a launch continues without native `d3dcompiler_47` unless you install it manually | `d3dcompiler_47=n` |
| `proton` | `<prefix>/compatdata/pfx` | native `d3dcompiler_47.dll` (Proton bundles the rest) | `d3dcompiler_47=n` |
| `wine` | `<prefix>/wine` | vkd3d-proton `d3d12.dll` + `d3d12core.dll`, DXVK `dxgi.dll`, native `d3dcompiler_47.dll` | `d3d12,d3d12core,dxgi,d3dcompiler_47=n` |

Any existing `WINEDLLOVERRIDES` value is appended after a `;`. `d3dcompiler_47=n`
is only added once the prefix really contains a native 64-bit
`d3dcompiler_47.dll`: forcing native-only without that file makes `Warriors.exe`
fail to load at startup, so if the native compiler could not be installed the
wrapper leaves the override out, the game still boots with Wine's builtin
compiler, and the missing shaders are logged as `d3d12: ... compile failed`
(see Troubleshooting).

- **Fresh prefix:** `wineboot -i` is run once (`WINEARCH=win64`, with
  `mscoree,mshtml=` disabled during setup).
- **Native `d3dcompiler_47.dll` (required for all runtimes):** Wine and Proton
  ship a builtin `d3dcompiler_47` (vkd3d-shader's HLSL compiler) that rejects
  the game's generated shader source (`E5000` on `1.#INF`), so movies and 3D
  fail to compile their shaders. The wrapper detects the builtin DLL (Wine 11
  copies it into the prefix during `wineboot`) and installs the native 64-bit
  compiler once:
  1. from `--d3dcompiler47 PATH` / `WARRIORS_D3DCOMPILER47` (copied to
     `drive_c/windows/system32/d3dcompiler_47.dll`; a file that is actually
     Wine's builtin compiler is rejected), or
  2. with `winetricks -q d3dcompiler_47` when `winetricks` is on `PATH`
     (needs network access; installs the 64-bit fxc2 DLL and Microsoft's
     32-bit DLL and sets the override in the prefix), or
  3. otherwise the wrapper prints the exact manual commands (including the
     Protontricks steps) and keeps going with a warning (the game boots, but
     shaders fail). `--setup-only` exits non-zero if the prefix is incomplete.
- **Plain Wine drop-ins (not bundled; user-supplied):**
  - vkd3d-proton: `d3d12.dll` and `d3d12core.dll` from a vkd3d-proton release
    (3.2 tested), placed in `linux/vkd3d-proton/x64/` inside the host package
    (or point `WARRIORS_VKD3D_PROTON_DIR` at the extracted release directory,
    which contains `x64/`).
  - DXVK: only `dxgi.dll` from a DXVK 2.1+ release (3.2.1 tested), placed in
    `linux/dxvk/x64/` (or point `WARRIORS_DXVK_DIR` at the extracted release
    directory). vkd3d-proton shares DXVK's DXGI implementation for swapchains;
    Wine's builtin `dxgi.dll` lacks the interface vkd3d-proton needs and
    crashes at swapchain creation.
  - The wrapper copies them into `system32` (only when they differ), writes a
    `.warriors-wine-provisioned` marker in the prefix base, and sets
    `d3d12,d3d12core,dxgi,d3dcompiler_47=n`. If they are missing for plain
    Wine, the wrapper stops with instructions instead of crashing in-game.
- **Warnings:** `--doctor`, `--setup-only` and launches report the Vulkan
  device (warning on `llvmpipe`/`lavapipe` software rendering or missing
  Vulkan), the audio server (warning when no PulseAudio/PipeWire socket or
  reachable `pactl` server exists; if `PULSE_SERVER` is set in the environment
  the wrapper trusts it without probing reachability, so unset a stale value
  if audio is silent), free disk space below 2 GB on first build, and
  missing/mismatched dumps.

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

The wrapper is POSIX `sh` (`bash linux/run-warriors.sh` or
`sh linux/run-warriors.sh`), uses LF line endings, and quotes paths with
spaces. `--dry-run` prints the exact resolved runtime, prefix, overrides,
drop-in paths and command without creating or changing anything; `--doctor` is
also read-only.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Game boots, but movies are black/missing and `logs/warriors.log` shows `d3d12: vs_5_0 compile failed: ... E5000: syntax error, unexpected invalid token` (or similar `compile failed` lines) | Native `d3dcompiler_47.dll` is not installed in the prefix (Wine/Proton's builtin compiler rejects the game's shaders). Run `bash linux/run-warriors.sh --setup-only` (uses winetricks or `--d3dcompiler47`), or on Steam Deck install the `d3dcompiler_47` component with Protontricks into that shortcut's prefix. |
| Plain Wine crashes right after `d3d: CreateDevice ...` (page fault; `+dxgi` shows `QueryInterface ... E_NOINTERFACE` / `Ignoring swap effect`) | DXVK's `dxgi.dll` is missing from a plain-Wine prefix. Put `dxgi.dll` in `linux/dxvk/x64/` or set `WARRIORS_DXVK_DIR`, then rerun `--runtime wine --setup-only`. Proton/umu bundle it. |
| Crash or no sound around `XAudio2`, or `xaudio2_9` page fault | No audio server/device. Start PipeWire or PulseAudio for your user session; headless containers need a PulseAudio null sink. Check `--doctor` → Audio. |
| Texture dump (`dump_textures = true`) writes `manifest.json` but logs `texture dump: ...png not written (0x80004001)` and leaves zero-byte `.png` placeholder files in `textures/dumps/` | Wine's WIC PNG **encoder** returns E_NOTIMPL (`0x80004001`); this is a Wine `windowscodecs` limitation, not a game bug. Set `texture_dump_format = 1` in `settings.toml` to dump DDS instead (the DDS dump works under Wine; `manifest.json` is still written and lists every texture). PNG/DDS replacement packs still load fine because WIC's PNG **decoder** works. |
| Black screen, `vulkaninfo` fails, or very low FPS | Vulkan 1.3 GPU driver missing, or software `llvmpipe`/`lavapipe` in use. Install Mesa RADV/ANV or your GPU vendor's Vulkan driver; check `--doctor` → Vulkan. |
| `Linking Warriors.dll failed. If the game is already running, close it, then start it again.` | Another copy of `Warriors.exe` is still running in the same prefix and holds `Warriors.dll` (close it, or run the same `wineboot`/`wineserver -k` with the same `WINEPREFIX`), or the game folder is not writable. |
| First launch seems stuck | It is compiling `Warriors.dll` locally (progress window, then *The game is ready* → Enter/Start). Under Wine/Proton this takes about 1–3 minutes on a desktop and up to 5–15 minutes on a Steam Deck; check `logs/compile.log` and free disk space. |
| Stutter, pacing or present issues on a real GPU | Try another Proton (Proton - Experimental or current GE-Proton), try `VKD3D_CONFIG=no_descriptor_heap` in the environment, or windowed vs borderless in `settings.toml`. Software Vulkan is not representative of real performance. |
| Mouse look/focus feels wrong on Wayland/gamescope | Use F1 to toggle capture, Esc to free the cursor, or try Desktop Mode / X11. Mouse-look feel on real hardware is not yet verified; tune `mouse_sensitivity` in `settings.toml`. |
| `--region usa` shows an error dialog | USA dump is not in `assets/` (only EUR-named dump present). Put your own USA `default.xbe`/ISO in `assets/` or omit `--region`. The wrapper warns before launching when it sees the mismatch. |
| `plain Wine needs both vkd3d-proton ... and DXVK's dxgi.dll ...` | See [Plain Wine example](#plain-wine-example). To use Proton/umu instead, install umu-launcher or Steam Proton (or pass `--proton PATH`). |

Logs are written beside `Warriors.exe`: `logs/warriors.log` (EUR),
`logs/warriors-usa.log` (USA), `logs/compile.log` (first-run build). Use
`--debug` or `WINEDEBUG=+dxgi` / `VKD3D_DEBUG=warn` for deeper traces.

## Tested and not tested

**Verified in clean Linux containers** (Ubuntu 24.04.5, WineHQ 11.0, DXVK
3.2.1 `x64/dxgi.dll`, vkd3d-proton 3.2 `x64`, native `d3dcompiler_47.dll`
installed by the wrapper through `winetricks -q d3dcompiler_47` (fxc2, 4.25 MB),
Mesa 25.2.8 **lavapipe software Vulkan** / Vulkan 1.4.318, Xvfb 1280×720,
PulseAudio null sink, both ISOs bind-mounted read-only, launched through
`bash linux/run-warriors.sh --runtime wine`; implementer evidence used the
exact `Warriors-v0.4.0-host.zip` with the `linux/` folder overlaid, and the
v0.4.1 release was re-verified on clean extractions of the exact
`Warriors-v0.4.1-host.zip` and `Warriors-v0.4.1-host.tar.gz`):

- **Static/mock checks:** `bash -n`, `sh -n` (dash), `shellcheck -s sh` clean,
  LF endings, workflow YAML parse, and `scripts/test_linux_launcher.sh` (mock
  runtimes only: auto-detection/ranking, umu/Proton/Wine dry-run commands,
  region/extra-arg forwarding, prefix and override logic, drop-in and env
  errors, `--doctor`, audio/Vulkan warnings, mocked `--setup-only`/launches;
  no Wine, ISO or game data involved).
- **Wrapper in the container:** `--doctor`; `--dry-run`; fresh
  `--setup-only` (prefix via `wineboot -i`, drop-in copy from
  `linux/vkd3d-proton/x64` + `linux/dxvk/x64`, automatic
  `winetricks -q d3dcompiler_47`, idempotent second run, builtin-vs-native
  `d3dcompiler_47` detection); a second fresh prefix with
  `--d3dcompiler47 PATH` (real copy instead of winetricks); dropping the
  drop-ins later still reuses the provisioned prefix; with no winetricks,
  `--d3dcompiler47` or native DLL the wrapper prints the manual instructions
  and continues (the game boots and logs the expected
  `d3d12: vs_5_0 compile failed: <anonymous>:46:51: E5000 ...` once the shader
  cache is empty — Wine's builtin compiler really does reject `1.#INF`).
- **EUR first run (`--region eur`):** local `Warriors.dll` built under Wine in
  ≈124 s (`compiler/work/Warriors`: 268 files, `compile.log` 41 lines, 0
  errors), *The game is ready* progress window, `CreateDevice 640x480`,
  `D3D12 adapter: llvmpipe`, `frame latency waitable, max=2`, VBlank 50 Hz,
  HD movie redirect from the local USA ISO (`logo_w_pal`/`plogo_w_pal`/
  `l1_in_w_pal`/`l99_in_w_pal` → `bik/*_hd.bik (1280x720)` + quad fit), title,
  Coney Island tutorial, PC overlay (`PC MENUS`, auto-capture,
  `PRESS START`→`PRESS ENTER`, WASD prompt rewrite), F5 `savestate/quick.wrs`
  (165,309,041 bytes, `WRSSNAP1` v3, 10 chunks `IDNT ABIF MEM KRNL THRD UDAT
  CLCK HOST GPU AUD `, SHA-256 `619de6168a815304…`), F6 same-session restore
  (toast `Quick Load: loading...`, VBlank epoch re-locked at 50 Hz).
- **EUR relaunch / cache switch:** next launch restored the DLL instantly (no
  `building Warriors.dll` lines), F6 at the title loaded straight into the
  saved tutorial, and WM_CLOSE exited cleanly (`Exit (0)`, wrapper exit code
  0). After a USA build, a EUR launch without `--region` chose EUR by default
  with both ISOs visible, logged `Game code: restored Warriors.dll (EUR) from
  the local cache` (no compiler run), kept the HD redirect, and exited cleanly.
- **FSR / present looks / textures:** `upscaler = "fsr"`, `present_look =
  "vivid"` and `"off"` (plus shipped `auto` → filmic earlier): `easu.hlsl`
  and `rcas.hlsl` compiled through `D3DCompileFromFile` + includes, present
  paths logged (`FSR1 EASU + RCAS -> 1280x720 viewport at 0,0`, `look vivid`
  / `look off`, `front 643x482` in movies and `front 960x720` after F6),
  screenshots captured. **Texture dump (`dump_textures = true`):** default PNG
  format logs `texture dump: ...png not written (0x80004001)` (Wine 11's WIC
  PNG encoder returns `E_NOTIMPL`), while `manifest.json` is written (239
  entries). With `texture_dump_format = 1` (DDS) the dump works: 190 `.dds`
  files + `manifest.json` (190 entries). A synthetic replacement pack of 3
  PNGs (256×256, 256×256, 32×32, no mip levels) placed in
  `textures/replacement/` was accepted (3 files seen / 3 accepted), decoded by
  WIC (`BGRA8`, 9/9/6 levels generated) and uploaded; the replaced deck
  texture is visibly different in the tutorial screenshot.
- **USA:** `--region usa` with both ISOs visible built `Warriors.dll` into
  `compiler/work/Warriors_usa` on first run, showed the progress window,
  `CreateDevice 1280x720`, `D3D12 adapter: llvmpipe`, VBlank 60 Hz, native
  `_hd` movies opened: `logo_hd.bik (391896 bytes)`, `plogo_hd.bik (3979612
  bytes)`, `l1_in_hd.bik (66178888 bytes)`, `l99_in_hd.bik (40871588 bytes)`;
  tutorial, overlay, F5 `savestate/quick_usa.wrs` (162,646,954 bytes,
  `WRSSNAP1` v3, 10 chunks, `IDNT` carries USA XBE SHA-1 `fe246a74…`), F6
  same-session restore (60 Hz epoch re-locked), `settings_usa.toml` written
  with `fps_cap = 60`, clean exit (`Exit (0)`, wrapper rc 0).
- **USA-only auto-detect + relaunch:** with only `Warriors_USA.iso` visible,
  `bash linux/run-warriors.sh --runtime wine` (no `--region`) logged
  `Game: running USA dump`, `/work/game/logs/warriors-usa.log`, restored the
  cached DLL (no rebuild), 1280×720 + `_hd` movies, F6 at the title restored
  `quick_usa.wrs` at 60 Hz, clean exit (`Exit (0)`, rc 0). All wrapper-launched
  sessions logged no shader compile failures with native `d3dcompiler_47`.
- **Independent verification (GO — no blockers or majors; 5 non-blocking
  doc/edge-case notes folded into the v0.4.1 docs):** a separate clean
  `ubuntu:24.04` container (WineHQ stable 11.0, Mesa 25.2.8 llvmpipe, Xvfb
  1280x720, PulseAudio null sink, both ISOs read-only) ran the wrapper from
  exact git blobs: static checks clean (`bash -n`, `sh -n`, `dash -n`,
  ShellCheck 0.9.0, LF, workflow YAML), mock suite **245 passed / 0 failed**;
  `--help`/`--doctor`/`--dry-run` read-only, `--setup-only` fresh/idempotent/
  reuse/`--d3dcompiler47` (path with spaces), real Wine 11 builtin
  `d3dcompiler_47.dll` rejected via `--d3dcompiler47`, missing-native launch
  warned and booted with the builtin compiler (`E5000`); EUR first run
  (`Warriors.dll` built in about 97 s, 268 files, `compile.log` 41 lines /
  0 errors), `CreateDevice 640x480`, 50 Hz, HD redirect + quad fit,
  title/tutorial, overlay, F5 `quick.wrs` (165,309,001 bytes, `WRSSNAP1` v3,
  10 chunks) + F6 same session and relaunch with cached DLL; FSR EASU+RCAS
  compiled with `present_look` `vivid`/`off`; PNG dump: 161 x
  `not written (0x80004001)`, 161 zero-byte `.png` placeholders, 0 non-empty
  PNGs, `manifest.json` written (114 entries); DDS dump: 235 `.dds` files with
  valid `DDS ` magic + `manifest.json` (235 entries); 3-file synthetic PNG
  replacement pack accepted, decoded/uploaded via WIC; USA `--region usa`
  built `compiler/work/Warriors_usa`, `CreateDevice 1280x720`, 60 Hz, native
  `_hd` movies, tutorial, overlay, F5 `quick_usa.wrs` (162,646,990 bytes) +
  F6, `settings_usa.toml` (`fps_cap = 60`); USA-only auto-detect + F6 at
  title; EUR default with both ISOs after the USA build restored the cached
  EUR DLL; every wrapper-launched session with native `d3dcompiler_47` exited
  cleanly (`Exit (0)`, wrapper rc 0) with 0 shader compile failures; ISO
  SHA-1s unchanged. A benign vkd3d-proton swapchain-recreate message at
  shutdown leaves exit code 0.

**Not verified (needs the maintainer's Linux hardware):** real GPU Vulkan
drivers (RADV/NVK/Intel), actual performance and frame pacing, Proton itself
(10.0/11.0/Experimental/GE-Proton), umu-launcher itself (both covered only by
mock tests and `--dry-run`), Steam Deck / Steam Desktop / gamescope fullscreen
and cursor/mouse-look feel, audio by ear (container audio went to a null
sink), gamepads, system link, long sessions, full missions/minigames/cutscenes,
and other distributions. The container evidence proves functional
compatibility of the Windows host under Wine with this wrapper; it does not
prove performance or Steam Deck behavior.

**Optional `1.#INF` shader-source fix (not included):** replacing the two
`1.#INF` / `-1.#INF` literals in `sdk/runtime/gpu/shaders.cpp` with
`asfloat(0x7f800000)` / `asfloat(0xff800000)` was evaluated in a compile probe:
Wine 11's builtin `d3dcompiler_47` rejects the literal (`E5000` at
`probe.hlsl:1:51`) and accepts the `asfloat` form, and the native fxc2 compiler
accepts both. The change is **not** included in v0.4.1 (the Windows host code
and binary behavior are unchanged from v0.4.0): it needs a rebuilt
`Warriors.exe` (new host zip) and full Windows clean-build/regression/live
re-verification plus proof that every runtime-generated shader variant (not
just this helper) compiles under the builtin compiler. The wrapper therefore
keeps provisioning native `d3dcompiler_47` as a required component.

## Files and licences

- `linux/run-warriors.sh` - POSIX `sh` launch wrapper (MIT, same as this
  repository).
- `linux/README.md` - this file.
- `scripts/test_linux_launcher.sh` and
  `.github/workflows/linux-launcher.yml` - mock-runtime tests and CI checks;
  they use no game data, ISO, XBE, or Windows DLL.
- No third-party binaries are bundled. The optional plain-Wine drop-ins
  (vkd3d-proton, DXVK) are LGPL-2.1 projects that the user downloads
  separately; `winetricks`, `umu-launcher`, Proton, Wine, Protontricks and
  your distribution's Vulkan/audio packages are likewise separate installs
  under their own licences.

See [docs/PROVENANCE.md](../docs/PROVENANCE.md) for the repository provenance
boundaries and the main [README.md](../README.md) for controls, settings,
per-region files and known alpha limits.
