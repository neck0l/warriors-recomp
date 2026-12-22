#!/usr/bin/env bash
# Mock-runtime tests for linux/run-warriors.sh.
#
# No Wine, Proton, umu-launcher, Vulkan driver, audio server, network, game
# data or disc image is needed: every runtime and helper is a small fake on a
# private PATH, and the game directory is a temp folder with placeholder files.
#
# Usage: bash scripts/test_linux_launcher.sh
# Exit status: 0 when every check passed, 1 otherwise.

set -u

ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SCRIPT="$ROOT/linux/run-warriors.sh"
README="$ROOT/linux/README.md"
ENV_BIN=$(command -v env)

PASS=0
FAIL=0

TMPBASE=$(mktemp -d)
trap 'rm -rf "$TMPBASE"' EXIT
SCRATCH="$TMPBASE/scratch"
mkdir -p "$SCRATCH"

ok() {
    PASS=$((PASS + 1))
    printf 'ok %d - %s\n' "$PASS" "$1"
}

fail() {
    FAIL=$((FAIL + 1))
    printf 'not ok %d - %s\n' "$FAIL" "$1"
    shift
    for line in "$@"; do
        printf '  %s\n' "$line"
    done
}

check_contains() { # name haystack needle
    if printf '%s' "$2" | grep -Fq -- "$3"; then
        ok "$1"
    else
        fail "$1" "expected to find: $3" "---- output ----" "$2" "----------------"
    fi
}

check_not_contains() { # name haystack needle
    if printf '%s' "$2" | grep -Fq -- "$3"; then
        fail "$1" "did not expect to find: $3" "---- output ----" "$2" "----------------"
    else
        ok "$1"
    fi
}

check_line() { # name haystack exact-line
    if printf '%s\n' "$2" | grep -Fxq -- "$3"; then
        ok "$1"
    else
        fail "$1" "expected line: $3" "---- output ----" "$2" "----------------"
    fi
}

check_eq() { # name actual expected
    if [ "$2" = "$3" ]; then
        ok "$1"
    else
        fail "$1" "expected: $3" "actual:   $2"
    fi
}

# ---------------------------------------------------------------------------
# Static checks
# ---------------------------------------------------------------------------

if bash -n "$SCRIPT" 2>"$SCRATCH/bashn.err"; then
    ok "bash -n linux/run-warriors.sh"
else
    fail "bash -n linux/run-warriors.sh" "$(cat "$SCRATCH/bashn.err" 2>/dev/null || true)"
fi

if sh -n "$SCRIPT" 2>"$SCRATCH/shn.err"; then
    ok "sh -n linux/run-warriors.sh"
else
    fail "sh -n linux/run-warriors.sh" "$(cat "$SCRATCH/shn.err" 2>/dev/null || true)"
fi

if LC_ALL=C grep -q "$(printf '\r')" "$SCRIPT"; then
    fail "linux/run-warriors.sh has LF line endings" "found CR byte(s)"
else
    ok "linux/run-warriors.sh has LF line endings"
fi

if [ -f "$README" ]; then
    if LC_ALL=C grep -q "$(printf '\r')" "$README"; then
        fail "linux/README.md has LF line endings" "found CR byte(s)"
    else
        ok "linux/README.md has LF line endings"
    fi
fi

if command -v shellcheck >/dev/null 2>&1; then
    if shellcheck -s sh -x "$SCRIPT" >"$SCRATCH/shellcheck.out" 2>&1; then
        ok "shellcheck -s sh linux/run-warriors.sh"
    else
        fail "shellcheck -s sh linux/run-warriors.sh" "$(cat "$SCRATCH/shellcheck.out")"
    fi
else
    printf '# shellcheck not installed; skipped (CI installs it)\n'
fi

# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------

# Core tools symlinked into a private PATH so no real runtime can leak in.
make_bin() { # $1 = dir
    mb_dir=$1
    mkdir -p "$mb_dir"
    for mb_t in sh bash dirname basename sed tr wc awk sort head grep cat mkdir cp cmp df rm mv chmod ln printf env uname id timeout expr tail touch cut dd; do
        mb_p=$(command -v "$mb_t" 2>/dev/null || true)
        if [ -n "$mb_p" ]; then
            ln -sf "$mb_p" "$mb_dir/$mb_t"
        fi
    done
}

write_wine_mock() { # $1 = path
    cat > "$1" <<'EOF'
#!/bin/sh
{
    printf 'wine cwd=%s' "$PWD"
    for a in "$@"; do printf ' [%s]' "$a"; done
    printf ' | WINEPREFIX=%s WINEARCH=%s WINEDLLOVERRIDES=%s WINEDEBUG=%s\n' "${WINEPREFIX:-}" "${WINEARCH:-}" "${WINEDLLOVERRIDES:-}" "${WINEDEBUG:-}"
} >> "${MOCK_LOG:-/dev/null}"
if [ "${1:-}" = "--version" ]; then
    printf 'wine-mock 11.0\n'
    exit 0
fi
if [ "${1:-}" = "wineboot" ] && [ -n "${WINEPREFIX:-}" ]; then
    mkdir -p "$WINEPREFIX/drive_c/windows/system32"
fi
exit 0
EOF
    chmod +x "$1"
}

write_proton_dir() { # $1 = dir
    mkdir -p "$1/files/bin"
    cat > "$1/proton" <<'EOF'
#!/bin/sh
{
    printf 'proton cwd=%s' "$PWD"
    for a in "$@"; do printf ' [%s]' "$a"; done
    printf ' | CLIENT=%s DATA=%s WINEDLLOVERRIDES=%s WINEDEBUG=%s PROTON_LOG=%s\n' "${STEAM_COMPAT_CLIENT_INSTALL_PATH:-}" "${STEAM_COMPAT_DATA_PATH:-}" "${WINEDLLOVERRIDES:-}" "${WINEDEBUG:-}" "${PROTON_LOG:-}"
} >> "${MOCK_LOG:-/dev/null}"
exit 0
EOF
    chmod +x "$1/proton"
    write_wine_mock "$1/files/bin/wine"
}

write_winetricks_mock() { # $1 = path
    cat > "$1" <<'EOF'
#!/bin/sh
printf 'winetricks args=%s | WINE=%s WINEPREFIX=%s WINEARCH=%s\n' "$*" "${WINE:-}" "${WINEPREFIX:-}" "${WINEARCH:-}" >> "${MOCK_LOG:-/dev/null}"
if [ -n "${WINEPREFIX:-}" ]; then
    mkdir -p "$WINEPREFIX/drive_c/windows/system32"
    head -c 1200000 /dev/zero > "$WINEPREFIX/drive_c/windows/system32/d3dcompiler_47.dll"
fi
exit 0
EOF
    chmod +x "$1"
}

write_umu_mock() { # $1 = path
    cat > "$1" <<'EOF'
#!/bin/sh
{
    printf 'umu-run cwd=%s' "$PWD"
    for a in "$@"; do printf ' [%s]' "$a"; done
    printf ' | WINEPREFIX=%s PROTONPATH=%s GAMEID=%s WINEDLLOVERRIDES=%s WINEDEBUG=%s\n' "${WINEPREFIX:-}" "${PROTONPATH:-}" "${GAMEID:-}" "${WINEDLLOVERRIDES:-}" "${WINEDEBUG:-}"
} >> "${MOCK_LOG:-/dev/null}"
exit 0
EOF
    chmod +x "$1"
}

make_game() { # $1 = dir
    mkdir -p "$1/compiler" "$1/fsr" "$1/assets"
    printf 'placeholder\n' > "$1/Warriors.exe"
}

make_dropins() { # $1 = game dir
    mkdir -p "$1/linux/vkd3d-proton/x64" "$1/linux/dxvk/x64"
    printf 'fake-d3d12\n' > "$1/linux/vkd3d-proton/x64/d3d12.dll"
    printf 'fake-d3d12core\n' > "$1/linux/vkd3d-proton/x64/d3d12core.dll"
    printf 'fake-dxgi\n' > "$1/linux/dxvk/x64/dxgi.dll"
}

big_file() { # $1 = path, $2 = bytes
    head -c "${2:-1200000}" /dev/zero | tr '\0' 'x' > "$1"
}

# Wrapper runner with a clean environment and a private PATH.
# Globals used: BIN, HOME_T, XDG_D, MOCK_LOG, WENV (array).
W() {
    if [ "${#WENV[@]}" -gt 0 ]; then
        "$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" "${WENV[@]}" /bin/sh "$SCRIPT" "$@"
    else
        "$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" /bin/sh "$SCRIPT" "$@"
    fi
}

fresh_scenario() { # $1 = name; sets BASE, BIN, HOME_T, XDG_D, MOCK_LOG, GAME, PREFIX, WENV=()
    sc_dir="$TMPBASE/$1"
    mkdir -p "$sc_dir/home" "$sc_dir/xdg" "$sc_dir/game"
    BIN="$sc_dir/bin"
    HOME_T="$sc_dir/home"
    XDG_D="$sc_dir/xdg"
    MOCK_LOG="$sc_dir/mock.log"
    GAME="$sc_dir/game"
    PREFIX="$sc_dir/prefix"
    WENV=()
    make_bin "$BIN"
    make_game "$GAME"
}

# ---------------------------------------------------------------------------
# 1. CLI basics
# ---------------------------------------------------------------------------

fresh_scenario cli
OUT=$(W --help 2>&1); RC=$?
check_eq "--help exits 0" "$RC" 0
check_contains "--help explains this is not native" "$OUT" "NOT a native Linux build"
check_contains "--help lists --d3dcompiler47" "$OUT" "--d3dcompiler47"
check_contains "--help lists --region" "$OUT" "--region eur|usa"

OUT=$(W --doctor --bogus-option 2>&1); RC=$?
check_eq "unknown option exits 2" "$RC" 2
check_contains "unknown option message" "$OUT" "unknown option"

OUT=$(W --game-dir "$TMPBASE/cli/game" extra-arg 2>&1); RC=$?
check_eq "unexpected positional argument exits 2" "$RC" 2
check_contains "unexpected argument message hints at --" "$OUT" "after --"

OUT=$(W --game-dir "$TMPBASE/cli/game" --runtime bogus 2>&1); RC=$?
check_eq "invalid --runtime exits 2" "$RC" 2

OUT=$(W --game-dir "$TMPBASE/cli/game" --region 2>&1); RC=$?
check_eq "bare --region exits 2" "$RC" 2

OUT=$(W --game-dir "$TMPBASE/cli/game" --region= 2>&1); RC=$?
check_eq "--region= exits 2" "$RC" 2

OUT=$(W --game-dir "$TMPBASE/cli/game" --region moon 2>&1); RC=$?
check_eq "invalid --region exits 2" "$RC" 2
check_contains "invalid --region message" "$OUT" "invalid --region 'moon'"

OUT=$(W --game-dir "$TMPBASE/does-not-exist" --dry-run 2>&1); RC=$?
check_eq "missing game dir exits 1" "$RC" 1
check_contains "missing game dir message" "$OUT" "game directory not found"

mkdir -p "$TMPBASE/notahost"
OUT=$(W --game-dir "$TMPBASE/notahost" --dry-run 2>&1); RC=$?
check_eq "non-host folder exits 1" "$RC" 1
check_contains "non-host folder message" "$OUT" "not a Warriors Recomp host package"

mkdir -p "$TMPBASE/rohost/compiler" "$TMPBASE/rohost/fsr"
printf 'x\n' > "$TMPBASE/rohost/Warriors.exe"
if [ "$(id -u)" != 0 ]; then
    chmod a-w "$TMPBASE/rohost"
    OUT=$(W --game-dir "$TMPBASE/rohost" --dry-run 2>&1); RC=$?
    check_eq "read-only game dir exits 1" "$RC" 1
    check_contains "read-only game dir message" "$OUT" "not writable"
    chmod u+w "$TMPBASE/rohost"
fi

# ---------------------------------------------------------------------------
# 2. umu-run detection, Proton ranking, dry-run, region/arg forwarding
# ---------------------------------------------------------------------------

fresh_scenario umu
write_umu_mock "$BIN/umu-run"
STEAM="$HOME_T/.local/share/Steam"
write_proton_dir "$STEAM/steamapps/common/Proton 11.0"
write_proton_dir "$STEAM/steamapps/common/Proton 10.0"
write_proton_dir "$STEAM/steamapps/common/Proton - Experimental"
write_proton_dir "$STEAM/steamapps/compatibilitytools.d/GE-Proton11-3"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "umu dry-run exits 0" "$RC" 0
check_line "auto prefers umu-run" "$OUT" "runtime: umu"
check_contains "Proton - Experimental ranked first" "$OUT" "proton: $STEAM/steamapps/common/Proton - Experimental (discovered)"
check_line "umu steam_root" "$OUT" "steam_root: $STEAM"
check_line "umu prefix base" "$OUT" "prefix: $PREFIX"
check_line "umu wineprefix" "$OUT" "wineprefix: $PREFIX/umu-prefix"
check_line "dry-run region auto" "$OUT" "region: auto"
check_line "dry-run fresh prefix has no overrides yet" "$OUT" "overrides: none"
check_line "dry-run quiet WINEDEBUG" "$OUT" "winedebug: -all"
check_contains "umu command WINEPREFIX" "$OUT" "env WINEPREFIX='$PREFIX/umu-prefix'"
check_contains "umu command PROTONPATH" "$OUT" "PROTONPATH='$STEAM/steamapps/common/Proton - Experimental'"
check_contains "umu command GAMEID" "$OUT" "GAMEID='0'"
check_not_contains "fresh prefix command has no WINEDLLOVERRIDES" "$OUT" "WINEDLLOVERRIDES="
check_contains "umu command executable" "$OUT" "'$BIN/umu-run' '$GAME/Warriors.exe'"
check_contains "umu command cwd" "$OUT" "command: cd '$GAME' && env "
check_not_contains "no region flag when auto" "$OUT" "'--region'"
if [ ! -e "$PREFIX" ]; then ok "dry-run does not create prefix"; else fail "dry-run does not create prefix" "$PREFIX exists"; fi
if [ ! -e "$MOCK_LOG" ]; then ok "dry-run does not invoke mocks"; else fail "dry-run does not invoke mocks" "$(cat "$MOCK_LOG")"; fi

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region usa 2>&1); RC=$?
check_eq "umu dry-run --region usa exits 0" "$RC" 0
check_line "region usa recorded" "$OUT" "region: usa"
check_contains "--region usa forwarded" "$OUT" "'$GAME/Warriors.exe' '--region' 'usa'"
check_contains "game_args with region" "$OUT" "game_args: '$GAME/Warriors.exe' '--region' 'usa'"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region=eur 2>&1); RC=$?
check_eq "--region=eur exits 0" "$RC" 0
check_contains "--region=eur forwarded as two args" "$OUT" "Warriors.exe' '--region' 'eur'"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region "" 2>&1); RC=$?
check_eq "--region '' exits 2" "$RC" 2
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "dry-run still works after empty-region rejection" "$RC" 0

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region USA 2>&1); RC=$?
check_eq "--region USA (uppercase) accepted" "$RC" 0
check_contains "--region USA normalized to usa" "$OUT" "'--region' 'usa'"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region usa -- --instance 2 --foo "bar baz" 2>&1); RC=$?
check_eq "extra args dry-run exits 0" "$RC" 0
check_contains "region precedes extra args" "$OUT" "'$GAME/Warriors.exe' '--region' 'usa' '--instance' '2' '--foo' 'bar baz'"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --debug 2>&1); RC=$?
check_line "debug WINEDEBUG" "$OUT" "winedebug: fixme-all,warn+all"
check_line "debug flag recorded" "$OUT" "debug: 1"

WENV=(WINEDLLOVERRIDES=foo=n WINEDEBUG=+dxgi)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_line "fresh prefix keeps existing WINEDLLOVERRIDES only" "$OUT" "overrides: foo=n"
check_line "existing WINEDEBUG respected" "$OUT" "winedebug: +dxgi"
WENV=()

# With a native d3dcompiler_47 in the umu prefix, the override is added.
mkdir -p "$PREFIX/umu-prefix/drive_c/windows/system32"
big_file "$PREFIX/umu-prefix/drive_c/windows/system32/d3dcompiler_47.dll" 1200000
WENV=(WINEDLLOVERRIDES=foo=n)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "umu dry-run with native d3dcompiler exits 0" "$RC" 0
check_line "native d3dcompiler override added" "$OUT" "overrides: d3dcompiler_47=n;foo=n"
check_contains "native d3dcompiler present in plan" "$OUT" "native_d3dcompiler47: present"
check_contains "command carries native override" "$OUT" "WINEDLLOVERRIDES='d3dcompiler_47=n;foo=n'"
WENV=()
rm -rf "$PREFIX/umu-prefix"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run -- --region usa 2>&1); RC=$?
check_contains "extra args after -- forwarded verbatim" "$OUT" "'$GAME/Warriors.exe' '--region' 'usa'"

# Environment overrides: prefix (CLI wins) and runtime.
WENV=(WARRIORS_PREFIX="$TMPBASE/env-prefix" WARRIORS_RUNTIME=proton)
OUT=$(W --game-dir "$GAME" --dry-run 2>&1); RC=$?
check_eq "WARRIORS_RUNTIME=proton dry-run exits 0" "$RC" 0
check_line "env runtime proton" "$OUT" "runtime: proton"
check_line "env prefix used" "$OUT" "prefix: $TMPBASE/env-prefix"
check_contains "proton command has waitforexitandrun" "$OUT" "'$STEAM/steamapps/common/Proton - Experimental/proton' waitforexitandrun '$GAME/Warriors.exe'"
check_contains "proton command has compat data path" "$OUT" "STEAM_COMPAT_DATA_PATH='$TMPBASE/env-prefix/compatdata'"
check_contains "proton command has client install path" "$OUT" "STEAM_COMPAT_CLIENT_INSTALL_PATH='$STEAM'"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_line "CLI --prefix wins over env" "$OUT" "prefix: $PREFIX"
WENV=(WARRIORS_RUNTIME=proton)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --debug 2>&1); RC=$?
check_contains "proton --debug sets PROTON_LOG=1" "$OUT" "PROTON_LOG=1 WINEDEBUG='fixme-all,warn+all'"
check_not_contains "proton fresh prefix has no d3dcompiler override" "$OUT" "WINEDLLOVERRIDES="
WENV=(WARRIORS_RUNTIME=umu)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_line "WARRIORS_RUNTIME=umu" "$OUT" "runtime: umu"
WENV=(WARRIORS_RUNTIME=wine)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "WARRIORS_RUNTIME=wine without wine binary fails" "$RC" 1
check_contains "env runtime wine error mentions wine" "$OUT" "'wine' was not found on PATH"
WENV=()

# Proton ranking without Experimental: Proton 11.0 beats Proton 10.0 and GE-Proton.
rm -rf "$STEAM/steamapps/common/Proton - Experimental"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_contains "Proton 11.0 preferred next" "$OUT" "proton: $STEAM/steamapps/common/Proton 11.0 (discovered)"

# Direct proton runtime: remove umu-run, Proton 11.0 -> Proton 10.0.
rm -f "$BIN/umu-run" "$STEAM/steamapps/common/Proton 11.0/proton"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "auto falls back to proton when umu-run is absent" "$RC" 0
check_line "auto picks proton" "$OUT" "runtime: proton"
check_contains "Proton 10.0 picked when 11.0 is gone" "$OUT" "proton: $STEAM/steamapps/common/Proton 10.0 (discovered)"

# Only GE-Proton remains in compatibilitytools.d.
rm -rf "$STEAM/steamapps/common/Proton 10.0"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_contains "GE-Proton picked from compatibilitytools.d" "$OUT" "proton: $STEAM/steamapps/compatibilitytools.d/GE-Proton11-3 (discovered)"

# Explicit --proton and PROTONPATH override discovery.
write_proton_dir "$STEAM/steamapps/common/Proton 11.0"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --proton "$STEAM/steamapps/common/Proton 10.0-old" 2>&1); RC=$?
check_eq "nonexistent --proton exits 1" "$RC" 1
check_contains "nonexistent --proton message" "$OUT" "Proton installation not found"
write_proton_dir "$STEAM/steamapps/common/Proton 10.0-old"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --proton "$STEAM/steamapps/common/Proton 10.0-old" 2>&1); RC=$?
check_eq "--proton explicit exits 0" "$RC" 0
check_contains "--proton explicit used" "$OUT" "proton: $STEAM/steamapps/common/Proton 10.0-old (explicit)"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --proton "$STEAM/steamapps/common/Proton 10.0-old/proton" 2>&1); RC=$?
check_contains "--proton accepts the proton script path" "$OUT" "proton: $STEAM/steamapps/common/Proton 10.0-old (explicit)"
WENV=(PROTONPATH="$STEAM/steamapps/common/Proton 10.0-old")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_contains "PROTONPATH env override used" "$OUT" "proton: $STEAM/steamapps/common/Proton 10.0-old (explicit)"
WENV=()

# PATH-discovered proton (no Steam dirs).
fresh_scenario pathproton
write_proton_dir "$BIN/Proton 10.0-path"
WENV=(PATH="$BIN:$BIN/Proton 10.0-path")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "PATH proton dry-run exits 0" "$RC" 0
check_line "PATH proton selected" "$OUT" "runtime: proton"
check_contains "PATH proton dir recorded" "$OUT" "proton: $BIN/Proton 10.0-path (discovered)"
WENV=()

# No runtimes at all.
fresh_scenario none
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "no runtime exits 1" "$RC" 1
check_contains "no runtime explains install options" "$OUT" "no supported runtime found"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --runtime proton 2>&1); RC=$?
check_eq "--runtime proton without Proton exits 1" "$RC" 1
check_contains "--runtime proton message" "$OUT" "no Proton installation was found"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --runtime umu 2>&1); RC=$?
check_eq "--runtime umu without umu-run exits 1" "$RC" 1
check_contains "--runtime umu message" "$OUT" "'umu-run' was not found on PATH"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --runtime wine 2>&1); RC=$?
check_eq "--runtime wine without wine exits 1" "$RC" 1
check_contains "--runtime wine message" "$OUT" "'wine' was not found on PATH"

# ---------------------------------------------------------------------------
# 3. Plain Wine: drop-ins, overrides, dry-run, native d3dcompiler detection
# ---------------------------------------------------------------------------

fresh_scenario wine
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "wine auto dry-run exits 0" "$RC" 0
check_line "auto picks wine with drop-ins" "$OUT" "runtime: wine"
check_line "wine binary recorded" "$OUT" "wine: $BIN/wine"
check_line "wine prefix" "$OUT" "wineprefix: $PREFIX/wine"
check_line "wine overrides without native d3dcompiler" "$OUT" "overrides: d3d12,d3d12core,dxgi=n"
check_contains "wine command WINEPREFIX" "$OUT" "env WINEPREFIX='$PREFIX/wine' WINEARCH='win64' WINEDLLOVERRIDES='d3d12,d3d12core,dxgi=n' WINEDEBUG='-all' '$BIN/wine' '$GAME/Warriors.exe'"
check_line "wine vkd3d drop-in path" "$OUT" "vkd3d_proton_dropin: $GAME/linux/vkd3d-proton/x64"
check_line "wine dxvk drop-in path" "$OUT" "dxvk_dropin: $GAME/linux/dxvk/x64"
check_line "native d3dcompiler missing message" "$OUT" "native_d3dcompiler47: missing (winetricks not found; pass --d3dcompiler47 PATH or install it manually)"
if [ ! -e "$PREFIX" ]; then ok "wine dry-run does not create prefix"; else fail "wine dry-run does not create prefix"; fi

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --region usa 2>&1); RC=$?
check_contains "wine region usa forwarded" "$OUT" "'$GAME/Warriors.exe' '--region' 'usa'"

# Existing WINEDLLOVERRIDES is appended for wine too.
WENV=(WINEDLLOVERRIDES=bar=n)
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_line "wine existing overrides appended" "$OUT" "overrides: d3d12,d3d12core,dxgi=n;bar=n"
WENV=()

# A native d3dcompiler_47 in the wine prefix adds d3dcompiler_47=n.
mkdir -p "$PREFIX/wine/drive_c/windows/system32"
big_file "$PREFIX/wine/drive_c/windows/system32/d3dcompiler_47.dll" 1200000
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_line "wine overrides with native d3dcompiler" "$OUT" "overrides: d3d12,d3d12core,dxgi,d3dcompiler_47=n"
check_contains "wine command carries d3dcompiler override" "$OUT" "WINEDLLOVERRIDES='d3d12,d3d12core,dxgi,d3dcompiler_47=n'"
rm -rf "$PREFIX/wine"

# Prefix with spaces + relative --prefix path.
SPACE_PREFIX="$TMPBASE/prefix with space"
OUT=$(W --game-dir "$GAME" --prefix "$SPACE_PREFIX" --dry-run 2>&1); RC=$?
check_line "prefix with spaces" "$OUT" "wineprefix: $SPACE_PREFIX/wine"
check_contains "quoted prefix in command" "$OUT" "WINEPREFIX='$SPACE_PREFIX/wine'"
OUT=$(cd "$TMPBASE" && "$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" /bin/sh "$SCRIPT" --game-dir "$GAME" --prefix "rel prefix" --dry-run 2>&1); RC=$?
check_eq "relative --prefix dry-run exits 0" "$RC" 0
check_contains "relative --prefix resolved against cwd" "$OUT" "wineprefix: $TMPBASE/rel prefix/wine"

# Missing drop-ins: auto does not pick wine, explicit wine explains what is missing.
fresh_scenario nodropins
write_wine_mock "$BIN/wine"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "wine without drop-ins is not auto-selected" "$RC" 1
check_contains "auto wine missing drop-ins message" "$OUT" "plain Wine needs vkd3d-proton"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run --runtime wine 2>&1); RC=$?
check_eq "--runtime wine without drop-ins exits 1" "$RC" 1
check_contains "--runtime wine missing drop-ins guidance" "$OUT" "linux/vkd3d-proton/x64/"
check_contains "--runtime wine missing drop-ins mentions dxvk" "$OUT" "linux/dxvk/x64/"

# Env drop-in dirs (extracted release layout with x64/).
mkdir -p "$TMPBASE/drop/vkd3d-proton-3.2/x64" "$TMPBASE/drop/dxvk-3.2.1/x64"
printf 'a\n' > "$TMPBASE/drop/vkd3d-proton-3.2/x64/d3d12.dll"
printf 'b\n' > "$TMPBASE/drop/vkd3d-proton-3.2/x64/d3d12core.dll"
printf 'c\n' > "$TMPBASE/drop/dxvk-3.2.1/x64/dxgi.dll"
WENV=(WARRIORS_VKD3D_PROTON_DIR="$TMPBASE/drop/vkd3d-proton-3.2" WARRIORS_DXVK_DIR="$TMPBASE/drop/dxvk-3.2.1")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "env drop-in dirs dry-run exits 0" "$RC" 0
check_line "env vkd3d drop-in" "$OUT" "vkd3d_proton_dropin: $TMPBASE/drop/vkd3d-proton-3.2/x64"
check_line "env dxvk drop-in" "$OUT" "dxvk_dropin: $TMPBASE/drop/dxvk-3.2.1/x64"
WENV=(WARRIORS_VKD3D_PROTON_DIR="$TMPBASE/drop/nope")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "invalid WARRIORS_VKD3D_PROTON_DIR exits 1" "$RC" 1
check_contains "invalid WARRIORS_VKD3D_PROTON_DIR message" "$OUT" "WARRIORS_VKD3D_PROTON_DIR"
WENV=(WARRIORS_DXVK_DIR="$TMPBASE/drop/nope")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "invalid WARRIORS_DXVK_DIR exits 1" "$RC" 1
check_contains "invalid WARRIORS_DXVK_DIR message" "$OUT" "WARRIORS_DXVK_DIR"
WENV=()

# Native d3dcompiler detection (> 1 MB in system32) and --d3dcompiler47.
fresh_scenario native
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
mkdir -p "$PREFIX/wine/drive_c/windows/system32"
printf 'tiny\n' > "$PREFIX/wine/drive_c/windows/system32/d3dcompiler_47.dll"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_contains "small d3dcompiler_47 is not treated as native" "$OUT" "native_d3dcompiler47: missing"
{ printf '__wine_dbch_d3dcompiler fake builtin\n'; head -c 1200000 /dev/zero | tr '\0' 'x'; } > "$PREFIX/wine/drive_c/windows/system32/d3dcompiler_47.dll"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_contains "Wine builtin marker d3dcompiler_47 (>1 MB) is not treated as native" "$OUT" "native_d3dcompiler47: missing"
big_file "$PREFIX/wine/drive_c/windows/system32/d3dcompiler_47.dll" 1200000
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "native present dry-run exits 0" "$RC" 0
check_line "native d3dcompiler present" "$OUT" "native_d3dcompiler47: present"
big_file "$TMPBASE/d3dcompiler_47.dll" 1300000
OUT=$(W --game-dir "$GAME" --prefix "$TMPBASE/fresh-prefix" --dry-run --d3dcompiler47 "$TMPBASE/d3dcompiler_47.dll" 2>&1); RC=$?
check_eq "--d3dcompiler47 dry-run exits 0" "$RC" 0
check_contains "--d3dcompiler47 reported in plan" "$OUT" "native_d3dcompiler47: missing (will copy $TMPBASE/d3dcompiler_47.dll)"

# A prefix previously provisioned by the wrapper counts as available even
# without drop-ins.
PROV="$TMPBASE/provisioned-prefix"
mkdir -p "$PROV/wine/drive_c/windows/system32"
for f in d3d12.dll d3d12core.dll dxgi.dll; do printf 'provisioned\n' > "$PROV/wine/drive_c/windows/system32/$f"; done
printf 'vkd3d-proton=x\ndxvk=y\n' > "$PROV/.warriors-wine-provisioned"
OUT=$(W --game-dir "$TMPBASE/nodropins/game" --prefix "$PROV" --dry-run 2>&1); RC=$?
check_eq "provisioned prefix satisfies auto wine" "$RC" 0
check_line "provisioned prefix runtime wine" "$OUT" "runtime: wine"
check_line "provisioned prefix drop-in note" "$OUT" "vkd3d_proton_dropin: (none; expecting previously provisioned prefix)"
check_line "provisioned prefix keeps wine drop-in overrides" "$OUT" "overrides: d3d12,d3d12core,dxgi=n"

# ---------------------------------------------------------------------------
# 4. --doctor (read-only)
# ---------------------------------------------------------------------------

fresh_scenario doctor
write_umu_mock "$BIN/umu-run"
write_proton_dir "$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
printf 'dummy\n' > "$GAME/assets/Warriors_USA.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --doctor 2>&1); RC=$?
check_eq "--doctor exits 0" "$RC" 0
check_contains "doctor System section" "$OUT" "== System =="
check_contains "doctor Vulkan section" "$OUT" "== Vulkan =="
check_contains "doctor Audio section" "$OUT" "== Audio =="
check_contains "doctor Runtimes section" "$OUT" "== Runtimes =="
check_contains "doctor Prefix section" "$OUT" "== Prefix =="
check_contains "doctor Game section" "$OUT" "== Game =="
check_contains "doctor Hints section" "$OUT" "== Hints =="
check_contains "doctor selected runtime" "$OUT" "selected runtime: umu (requested: auto)"
check_contains "doctor lists Proton candidate" "$OUT" "Proton 11.0 (steam root:"
check_contains "doctor predicts EUR default with both dumps" "$OUT" "predicted region: EUR default (both EUR and USA dumps present"
check_contains "doctor lists EUR dump" "$OUT" "Warriors_EUR.iso (disc image)"
check_contains "doctor reports native d3dcompiler missing" "$OUT" "native d3dcompiler_47.dll: missing"
check_contains "doctor warns about audio" "$OUT" "audio server: NOT detected"
if [ ! -e "$PREFIX" ]; then ok "--doctor does not create prefix"; else fail "--doctor does not create prefix"; fi

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --doctor --region usa 2>&1); RC=$?
check_eq "doctor --region usa exits 0" "$RC" 0
check_contains "doctor forced region" "$OUT" "predicted region: forced by --region usa"

rm -f "$GAME/assets/Warriors_EUR.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --doctor 2>&1); RC=$?
check_contains "doctor predicts USA auto-detect" "$OUT" "predicted region: USA auto-detect (USA-named dump only)"

rm -f "$GAME/assets/Warriors_USA.iso"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --doctor 2>&1); RC=$?
check_contains "doctor predicts EUR only" "$OUT" "predicted region: EUR (EUR-named dump only)"

# Doctor with no runtimes and no game files still exits 0.
fresh_scenario doctorempty
OUT=$(W --game-dir "$TMPBASE/doctorempty/missing" --prefix "$PREFIX" --doctor 2>&1); RC=$?
check_eq "--doctor with nothing installed exits 0" "$RC" 0
check_contains "doctor empty selected runtime none" "$OUT" "selected runtime: none (requested: auto)"
check_contains "doctor empty missing game dir" "$OUT" "NOT FOUND"
check_contains "doctor empty no Proton candidates" "$OUT" "proton candidates: none found"
check_contains "doctor empty no dump" "$OUT" "predicted region: none (no assets/default.xbe or assets/*.iso found)"

# ---------------------------------------------------------------------------
# 5. --setup-only and launches with mocked runtimes
# ---------------------------------------------------------------------------

fresh_scenario setupwine
write_wine_mock "$BIN/wine"
write_winetricks_mock "$BIN/winetricks"
cat > "$BIN/vulkaninfo" <<'EOF'
#!/bin/sh
printf '==========\nVulkan Instance Version: 1.4.318\nGPU0:\n\tdeviceName = AMD Radeon RX (RADV)\n\tdriverName = radv\n'
EOF
chmod +x "$BIN/vulkaninfo"
make_dropins "$GAME"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"

OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only 2>&1); RC=$?
check_eq "wine --setup-only exits 0" "$RC" 0
check_contains "setup runs wineboot" "$OUT" "Initializing the Wine prefix"
check_contains "setup copies vkd3d-proton" "$OUT" "Provisioned vkd3d-proton d3d12.dll"
check_contains "setup copies DXVK dxgi" "$OUT" "Provisioned DXVK dxgi.dll"
check_contains "setup runs winetricks" "$OUT" "Installing native d3dcompiler_47.dll with winetricks"
check_contains "setup reports winetricks success" "$OUT" "winetricks installed native d3dcompiler_47.dll"
check_contains "setup complete message" "$OUT" "prefix setup complete (wine): $PREFIX/wine"
check_contains "setup warns about missing audio server" "$OUT" "no PulseAudio/PipeWire audio server detected"
check_not_contains "setup with RADV does not warn about software Vulkan" "$OUT" "software Vulkan (llvmpipe/lavapipe) detected"
check_contains "setup prints dump prediction" "$OUT" "predicted region: EUR (EUR-named dump only)"
S32="$PREFIX/wine/drive_c/windows/system32"
if [ -f "$S32/d3d12.dll" ] && [ -f "$S32/d3d12core.dll" ] && [ -f "$S32/dxgi.dll" ]; then
    ok "drop-ins copied to system32"
else
    fail "drop-ins copied to system32"
fi
if [ -f "$S32/d3dcompiler_47.dll" ] && [ "$(wc -c < "$S32/d3dcompiler_47.dll")" -gt 1048576 ]; then
    ok "winetricks mock installed native d3dcompiler_47"
else
    fail "winetricks mock installed native d3dcompiler_47"
fi
if [ -f "$PREFIX/.warriors-wine-provisioned" ]; then ok "provisioning marker written"; else fail "provisioning marker written"; fi
WT_LINE=$(grep -F 'winetricks args=' "$MOCK_LOG" | tail -n 1)
check_contains "winetricks called with -q d3dcompiler_47" "$WT_LINE" "args=-q d3dcompiler_47"
check_contains "winetricks gets WINE binary" "$WT_LINE" "WINE=$BIN/wine"
check_contains "winetricks gets WINEPREFIX" "$WT_LINE" "WINEPREFIX=$PREFIX/wine"
WB_LINE=$(grep -F 'wine cwd=' "$MOCK_LOG" | head -n 1)
check_contains "wineboot invoked through wine" "$WB_LINE" "[wineboot] [-i]"

# Second run is idempotent: no new wineboot, no new winetricks.
NLOG=$(wc -l < "$MOCK_LOG")
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only 2>&1); RC=$?
check_eq "second --setup-only exits 0" "$RC" 0
NLOG2=$(wc -l < "$MOCK_LOG")
check_eq "second --setup-only does not re-run wineboot/winetricks" "$NLOG2" "$NLOG"
check_not_contains "second --setup-only skips winetricks" "$OUT" "Installing native d3dcompiler_47.dll with winetricks"
check_not_contains "second --setup-only does not re-copy identical drop-ins" "$OUT" "Provisioned vkd3d-proton"

# Removing the drop-ins later still reuses the provisioned prefix copy.
mv "$GAME/linux" "$TMPBASE/setupwine/linux-dropins-away"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only 2>&1); RC=$?
check_eq "setup-only reuses provisioned prefix without drop-ins" "$RC" 0
check_contains "reuse message for vkd3d-proton" "$OUT" "reusing the previously provisioned copy"
check_contains "reuse message for DXVK" "$OUT" "DXVK dxgi.dll drop-in not present; reusing the previously provisioned copy"
mv "$TMPBASE/setupwine/linux-dropins-away" "$GAME/linux"

# Launch through the wrapper with mocked wine: args, cwd, env, absolute prefix.
: > "$MOCK_LOG"
OUT=$(cd "$TMPBASE" && "$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" /bin/sh "$SCRIPT" --game-dir "$GAME" --prefix "setupwine/relprefix" --region usa -- --foo "bar baz" 2>&1); RC=$?
check_eq "wine launch exits 0" "$RC" 0
check_contains "launch announces runtime" "$OUT" "launching via wine (prefix: $TMPBASE/setupwine/relprefix/wine)"
RUN_LINE=$(grep -F 'wine cwd=' "$MOCK_LOG" | tail -n 1)
check_contains "launch cwd is game dir" "$RUN_LINE" "wine cwd=$GAME"
check_contains "launch passes exe and region" "$RUN_LINE" "[$GAME/Warriors.exe] [--region] [usa] [--foo] [bar baz]"
check_contains "launch sets absolute WINEPREFIX" "$RUN_LINE" "WINEPREFIX=$TMPBASE/setupwine/relprefix/wine"
check_contains "launch sets wine overrides" "$RUN_LINE" "WINEDLLOVERRIDES=d3d12,d3d12core,dxgi,d3dcompiler_47=n"
check_contains "launch sets WINEARCH=win64" "$RUN_LINE" "WINEARCH=win64"
check_contains "launch sets WINEDEBUG=-all" "$RUN_LINE" "WINEDEBUG=-all"

# Launch on a fresh prefix without winetricks or --d3dcompiler47 warns and continues.
fresh_scenario launchwarn
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
cat > "$BIN/vulkaninfo" <<'EOF'
#!/bin/sh
printf 'GPU0:\n\tdeviceName = llvmpipe (LLVM 20.1.2, 256 bits)\n\tdriverName = llvmpipe\n'
EOF
chmod +x "$BIN/vulkaninfo"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine 2>&1); RC=$?
check_eq "launch without native d3dcompiler continues with warning" "$RC" 0
check_contains "missing native d3dcompiler warning" "$OUT" "native d3dcompiler_47.dll is not installed"
check_contains "manual d3dcompiler instructions show winetricks" "$OUT" "winetricks -q d3dcompiler_47"
check_contains "manual d3dcompiler instructions mention Protontricks" "$OUT" "Protontricks"
check_contains "continue warning" "$OUT" "continuing without a fully prepared prefix"
check_contains "software Vulkan warning" "$OUT" "software Vulkan (llvmpipe/lavapipe) detected"
check_contains "first launch notice" "$OUT" "First launch: Warriors.exe compiles Warriors.dll locally"
check_contains "launch still invokes wine" "$OUT" "launching via wine"
WARN_LINE=$(grep -F 'wine cwd=' "$MOCK_LOG" | tail -n 1)
check_contains "launch without native d3dcompiler does not force native-only override" "$WARN_LINE" "WINEDLLOVERRIDES=d3d12,d3d12core,dxgi=n "
check_not_contains "launch without native d3dcompiler omits d3dcompiler_47=n" "$WARN_LINE" "d3dcompiler_47=n"

# --d3dcompiler47 copy path (no winetricks on PATH).
fresh_scenario copy47
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
big_file "$TMPBASE/supplied-d3dcompiler_47.dll" 1250000
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only --d3dcompiler47 "$TMPBASE/supplied-d3dcompiler_47.dll" 2>&1); RC=$?
check_eq "--d3dcompiler47 setup-only exits 0" "$RC" 0
check_contains "d3dcompiler copied from supplied file" "$OUT" "Installed native d3dcompiler_47.dll from $TMPBASE/supplied-d3dcompiler_47.dll"
if cmp -s "$TMPBASE/supplied-d3dcompiler_47.dll" "$PREFIX/wine/drive_c/windows/system32/d3dcompiler_47.dll"; then
    ok "supplied d3dcompiler_47 copied into system32"
else
    fail "supplied d3dcompiler_47 copied into system32"
fi

# Setup-only with drop-ins but no way to install d3dcompiler: exit 1 and instructions.
fresh_scenario setuppartial
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only 2>&1); RC=$?
check_eq "incomplete setup-only exits 1" "$RC" 1
check_contains "incomplete setup message" "$OUT" "prefix setup incomplete for wine"
check_contains "incomplete setup prints manual winetricks" "$OUT" "winetricks -q d3dcompiler_47"
check_contains "incomplete setup suggests --d3dcompiler47" "$OUT" "--d3dcompiler47"

# A supplied --d3dcompiler47 file that is actually Wine's builtin compiler is rejected.
fresh_scenario copybuiltin
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
{ printf '__wine_dbch_d3dcompiler fake builtin\n'; head -c 1200000 /dev/zero | tr '\0' 'x'; } > "$TMPBASE/builtin-d3dcompiler_47.dll"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only --d3dcompiler47 "$TMPBASE/builtin-d3dcompiler_47.dll" 2>&1); RC=$?
check_eq "supplied builtin d3dcompiler_47 does not satisfy setup" "$RC" 1
check_contains "supplied builtin d3dcompiler_47 warning" "$OUT" "looks like Wine's builtin d3dcompiler_47.dll"

# Launch with no dump and --region mismatch warnings.
fresh_scenario dumps
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --dry-run 2>&1); RC=$?
check_eq "dump-less dry-run exits 0" "$RC" 0
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only --d3dcompiler47 "$TMPBASE/empty.bin" 2>&1); RC=$?
check_contains "missing dump warning" "$OUT" "no game dump found in '$GAME/assets'"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
big_file "$TMPBASE/dummy47.dll" 1200000
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime wine --setup-only --d3dcompiler47 "$TMPBASE/dummy47.dll" --region usa 2>&1); RC=$?
check_contains "region/usa mismatch warning" "$OUT" "--region usa was requested but assets/ only has EUR-named disc images"

# Mocked umu launch on a fresh prefix.
fresh_scenario umulaunch
write_umu_mock "$BIN/umu-run"
write_winetricks_mock "$BIN/winetricks"
cat > "$BIN/vulkaninfo" <<'EOF'
#!/bin/sh
printf 'GPU0:\n\tdeviceName = AMD Radeon RX (RADV)\n\tdriverName = radv\n'
EOF
chmod +x "$BIN/vulkaninfo"
write_proton_dir "$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0"
cat > "$BIN/pactl" <<'EOF'
#!/bin/sh
printf 'Server Name: PulseAudio (mock)\nDefault Sink: auto_null\n'
exit 0
EOF
chmod +x "$BIN/pactl"
printf 'dummy\n' > "$GAME/assets/Warriors_EUR.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --region eur -- --foo "bar baz" 2>&1); RC=$?
check_eq "umu launch exits 0" "$RC" 0
check_contains "umu launch runs winetricks for d3dcompiler_47" "$OUT" "winetricks installed native d3dcompiler_47.dll"
check_not_contains "no audio warning when pactl works" "$OUT" "no PulseAudio/PipeWire audio server detected"
check_contains "umu launch announces runtime" "$OUT" "launching via umu (prefix: $PREFIX/umu-prefix)"
UL_LINE=$(grep -F 'umu-run cwd=' "$MOCK_LOG" | tail -n 1)
check_contains "umu-run cwd game dir" "$UL_LINE" "umu-run cwd=$GAME"
check_contains "umu-run args with region and extras" "$UL_LINE" "[$GAME/Warriors.exe] [--region] [eur] [--foo] [bar baz]"
check_contains "umu-run env WINEPREFIX" "$UL_LINE" "WINEPREFIX=$PREFIX/umu-prefix"
check_contains "umu-run env PROTONPATH" "$UL_LINE" "PROTONPATH=$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0"
check_contains "umu-run env GAMEID" "$UL_LINE" "GAMEID=0"
check_contains "umu-run env overrides" "$UL_LINE" "WINEDLLOVERRIDES=d3dcompiler_47=n"
check_contains "umu-run env WINEDEBUG" "$UL_LINE" "WINEDEBUG=-all"
WT_LINE=$(grep -F 'winetricks args=' "$MOCK_LOG" | tail -n 1)
check_contains "umu winetricks uses Proton wine" "$WT_LINE" "WINE=$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0/files/bin/wine"
check_contains "umu winetricks uses umu prefix" "$WT_LINE" "WINEPREFIX=$PREFIX/umu-prefix"

# Mocked Proton launch on a fresh prefix.
fresh_scenario protonlaunch
write_winetricks_mock "$BIN/winetricks"
cat > "$BIN/vulkaninfo" <<'EOF'
#!/bin/sh
printf 'GPU0:\n\tdeviceName = AMD Radeon RX (RADV)\n\tdriverName = radv\n'
EOF
chmod +x "$BIN/vulkaninfo"
write_proton_dir "$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0"
printf 'dummy\n' > "$GAME/assets/Warriors_USA.iso"
OUT=$(W --game-dir "$GAME" --prefix "$PREFIX" --runtime proton --region usa 2>&1); RC=$?
check_eq "proton launch exits 0" "$RC" 0
check_contains "proton launch runs winetricks" "$OUT" "winetricks installed native d3dcompiler_47.dll"
check_contains "proton launch announces runtime" "$OUT" "launching via proton (prefix: $PREFIX/compatdata/pfx)"
PL_LINE=$(grep -F 'proton cwd=' "$MOCK_LOG" | tail -n 1)
check_contains "proton cwd game dir" "$PL_LINE" "proton cwd=$GAME"
check_contains "proton waitforexitandrun and args" "$PL_LINE" "[waitforexitandrun] [$GAME/Warriors.exe] [--region] [usa]"
check_contains "proton data path" "$PL_LINE" "DATA=$PREFIX/compatdata"
check_contains "proton client install path" "$PL_LINE" "CLIENT=$HOME_T/.local/share/Steam"
check_contains "proton overrides" "$PL_LINE" "WINEDLLOVERRIDES=d3dcompiler_47=n"
check_contains "proton WINEDEBUG" "$PL_LINE" "WINEDEBUG=-all"
check_contains "proton region argument recorded" "$OUT" "predicted region: forced by --region usa"
if [ -f "$PREFIX/compatdata/pfx/drive_c/windows/system32/d3dcompiler_47.dll" ]; then
    ok "proton prefix got native d3dcompiler_47"
else
    fail "proton prefix got native d3dcompiler_47"
fi
WT_LINE=$(grep -F 'winetricks args=' "$MOCK_LOG" | tail -n 1)
check_contains "proton winetricks uses compatdata pfx" "$WT_LINE" "WINEPREFIX=$PREFIX/compatdata/pfx"
check_contains "proton winetricks uses Proton wine" "$WT_LINE" "WINE=$HOME_T/.local/share/Steam/steamapps/common/Proton 11.0/files/bin/wine"

# Default game dir = parent of linux/ (copy the wrapper into a fake package).
fresh_scenario defaultdir
write_wine_mock "$BIN/wine"
make_dropins "$GAME"
mkdir -p "$GAME/linux"
cp "$SCRIPT" "$GAME/linux/run-warriors.sh"
OUT=$("$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" /bin/sh "$GAME/linux/run-warriors.sh" --prefix "$PREFIX" --dry-run 2>&1); RC=$?
check_eq "default game dir dry-run exits 0" "$RC" 0
check_line "default game dir is parent of linux/" "$OUT" "game_dir: $GAME"
check_contains "default game dir command" "$OUT" "'$GAME/Warriors.exe'"

# Default prefix base under XDG_DATA_HOME.
OUT=$("$ENV_BIN" -i PATH="$BIN" HOME="$HOME_T" XDG_DATA_HOME="$XDG_D" MOCK_LOG="$MOCK_LOG" /bin/sh "$GAME/linux/run-warriors.sh" --dry-run 2>&1); RC=$?
check_eq "default prefix dry-run exits 0" "$RC" 0
check_line "default prefix under XDG_DATA_HOME" "$OUT" "prefix: $XDG_D/warriors-recomp"
check_line "default wineprefix under XDG_DATA_HOME" "$OUT" "wineprefix: $XDG_D/warriors-recomp/wine"

# ---------------------------------------------------------------------------

printf '\n%d passed, %d failed\n' "$PASS" "$FAIL"
if [ "$FAIL" -ne 0 ]; then
    exit 1
fi
exit 0
