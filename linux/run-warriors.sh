#!/bin/sh
# The Warriors Recomp - Linux launch wrapper (Wine/Proton, experimental).
#
# Runs the Windows host (Warriors.exe) from the extracted host package on Linux
# through umu-launcher, a Steam Proton install, or plain Wine provisioned with
# vkd3d-proton and DXVK's dxgi.dll. This is a compatibility/launch layer, not a
# native Linux build.
#
# POSIX sh, LF line endings (see .gitattributes). Run it as:
#   bash linux/run-warriors.sh [options] [-- args for Warriors.exe]
# or
#   sh linux/run-warriors.sh --help
#
# No game data is shipped or downloaded by this script. It only prepares a
# dedicated Wine/Proton prefix under the user's data directory (or --prefix)
# and launches the user's own Warriors.exe with the user's own dump.

set -eu

PROG=run-warriors.sh
TAB=$(printf '\t')

die() { printf '%s: error: %s\n' "$PROG" "$*" >&2; exit 1; }
usage_die() {
    printf '%s: error: %s\n' "$PROG" "$*" >&2
    printf "Try 'sh linux/%s --help' for usage.\n" "$PROG" >&2
    exit 2
}
warn() { printf '%s: warning: %s\n' "$PROG" "$*" >&2; }
info() { printf '%s: %s\n' "$PROG" "$*"; }

usage() {
    cat <<'EOF'
The Warriors Recomp - Linux launch wrapper (Wine/Proton, experimental)

Runs the Windows host (Warriors.exe) from the extracted host package on Linux
through umu-launcher, Steam Proton, or plain Wine. This is a Wine/Proton
compatibility layer, NOT a native Linux build. Bring your own legally obtained
EUR or USA Xbox dump (assets/default.xbe or assets/*.iso inside the package).

Usage:
  bash linux/run-warriors.sh [options] [-- extra args for Warriors.exe]

Options:
  --region eur|usa        Force the EUR (PAL 50 Hz) or USA (NTSC 60 Hz) dump.
                          Omit it to let the game auto-detect (EUR is the
                          default when both dumps are present).
  --runtime auto|umu|proton|wine
                          Runtime to use (default: auto). Auto order:
                          umu-run -> Steam Proton -> system Wine (only when
                          the vkd3d-proton and DXVK dxgi.dll drop-ins exist).
  --proton PATH           Proton install directory containing the 'proton'
                          script (e.g. .../steamapps/common/Proton 11.0).
  --prefix DIR            Base directory for the dedicated prefix (default:
                          ${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp).
                          Subdirectories: umu-prefix/, compatdata/, wine/.
  --game-dir DIR          Host package directory (default: parent of linux/).
  --d3dcompiler47 PATH    Copy this native 64-bit d3dcompiler_47.dll into the
                          prefix's system32 (instead of winetricks).
  --setup-only            Prepare the prefix (wineboot, drop-ins, native
                          d3dcompiler_47) and exit without launching.
  --doctor                Print a read-only environment/prefix/game report.
  --dry-run               Print the resolved runtime, prefix and command, then
                          exit without changing anything or launching.
  --debug                 Verbose Wine/Proton logging (WINEDEBUG=fixme-all,
                          warn+all; PROTON_LOG=1 for Proton).
  -h, --help              Show this help.

Environment overrides:
  WARRIORS_RUNTIME=auto|umu|proton|wine   Same as --runtime.
  WARRIORS_PROTON / PROTONPATH            Same as --proton.
  WARRIORS_PREFIX                         Same as --prefix.
  WARRIORS_GAME_DIR                       Same as --game-dir.
  WARRIORS_D3DCOMPILER47                  Same as --d3dcompiler47.
  WARRIORS_VKD3D_PROTON_DIR               Directory with x64/d3d12.dll and
                                          x64/d3d12core.dll for plain Wine
                                          (default: linux/vkd3d-proton/).
  WARRIORS_DXVK_DIR                       Directory with x64/dxgi.dll for plain
                                          Wine (default: linux/dxvk/).
  GAMEID                                  umu game id (default: 0).
  WINEDLLOVERRIDES, WINEDEBUG             Appended / respected if already set.

What gets provisioned (one-time, idempotent):
  - Dedicated prefix:
      umu    -> <prefix>/umu-prefix
      proton -> <prefix>/compatdata/pfx
      wine   -> <prefix>/wine
  - Native d3dcompiler_47.dll in the prefix's system32. Wine/Proton's builtin
    HLSL compiler rejects the game's shaders (E5000 on 1.#INF), so this is
    required for movies and 3D. Installed with winetricks when available, or
    copied from --d3dcompiler47 PATH / WARRIORS_D3DCOMPILER47.
    umu: with only umu-run and no discoverable Steam Proton or --proton PATH
    there is no Proton wine binary to prepare the prefix; the wrapper warns,
    prints the manual steps, --setup-only exits 1, and a launch continues
    without the native compiler (shaders fail). Pass --proton PATH, or install
    native d3dcompiler_47 in that prefix manually (Protontricks / winetricks /
    --d3dcompiler47 PATH).
  - Plain Wine only: vkd3d-proton d3d12.dll + d3d12core.dll and DXVK dxgi.dll
    copied into system32 from the drop-in directories. Proton and umu bundle
    both, so they do not need the drop-ins.

Exit status: 0 on success/help/dry-run/doctor, 1 on setup/launch errors, 2 on
invalid usage.

Examples:
  bash linux/run-warriors.sh
  bash linux/run-warriors.sh --region usa
  bash linux/run-warriors.sh --doctor
  bash linux/run-warriors.sh --runtime wine --setup-only
  bash linux/run-warriors.sh --runtime wine --d3dcompiler47 ~/d3dcompiler_47.dll
  bash linux/run-warriors.sh -- --region usa
EOF
}

# ---------------------------------------------------------------------------
# Option parsing (CLI overrides environment)
# ---------------------------------------------------------------------------

REGION=${WARRIORS_REGION:-}
REGION_SET=0
if [ -n "$REGION" ]; then REGION_SET=1; fi
RUNTIME_ARG=${WARRIORS_RUNTIME:-auto}
PROTON_ARG=${WARRIORS_PROTON:-${PROTONPATH:-}}
PREFIX_ARG=${WARRIORS_PREFIX:-}
GAME_DIR_ARG=${WARRIORS_GAME_DIR:-}
D3DCOMPILER47_ARG=${WARRIORS_D3DCOMPILER47:-}
VKD3D_ENV=${WARRIORS_VKD3D_PROTON_DIR:-}
DXVK_ENV=${WARRIORS_DXVK_DIR:-}
SETUP_ONLY=0
DOCTOR=0
DRY_RUN=0
DEBUG=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --region)
            [ "$#" -ge 2 ] || usage_die "--region requires a value (eur or usa)"
            REGION=$2
            REGION_SET=1
            shift 2
            ;;
        --region=*) REGION=${1#--region=}; REGION_SET=1; shift ;;
        --runtime)
            [ "$#" -ge 2 ] || usage_die "--runtime requires a value (auto, umu, proton or wine)"
            RUNTIME_ARG=$2
            shift 2
            ;;
        --runtime=*) RUNTIME_ARG=${1#--runtime=}; shift ;;
        --proton)
            [ "$#" -ge 2 ] || usage_die "--proton requires a path"
            PROTON_ARG=$2
            shift 2
            ;;
        --proton=*) PROTON_ARG=${1#--proton=}; shift ;;
        --prefix)
            [ "$#" -ge 2 ] || usage_die "--prefix requires a directory"
            PREFIX_ARG=$2
            shift 2
            ;;
        --prefix=*) PREFIX_ARG=${1#--prefix=}; shift ;;
        --game-dir)
            [ "$#" -ge 2 ] || usage_die "--game-dir requires a directory"
            GAME_DIR_ARG=$2
            shift 2
            ;;
        --game-dir=*) GAME_DIR_ARG=${1#--game-dir=}; shift ;;
        --d3dcompiler47)
            [ "$#" -ge 2 ] || usage_die "--d3dcompiler47 requires a file path"
            D3DCOMPILER47_ARG=$2
            shift 2
            ;;
        --d3dcompiler47=*) D3DCOMPILER47_ARG=${1#--d3dcompiler47=}; shift ;;
        --setup-only) SETUP_ONLY=1; shift ;;
        --doctor) DOCTOR=1; shift ;;
        --dry-run) DRY_RUN=1; shift ;;
        --debug) DEBUG=1; shift ;;
        -h|--help) usage; exit 0 ;;
        --)
            shift
            break
            ;;
        --*) usage_die "unknown option '$1' (pass extra arguments for Warriors.exe after --)" ;;
        *) usage_die "unexpected argument '$1' (pass extra arguments for Warriors.exe after --)" ;;
    esac
done
# Anything left in "$@" is forwarded to Warriors.exe after the wrapper options.

if [ "$REGION_SET" = 1 ] && [ -z "$REGION" ]; then
    usage_die "--region requires a non-empty value (eur or usa)"
fi
case "$REGION" in
    "") ;;
    [Ee][Uu][Rr]) REGION=eur ;;
    [Uu][Ss][Aa]) REGION=usa ;;
    *) usage_die "invalid --region '$REGION' (use 'eur' or 'usa')" ;;
esac

case "$RUNTIME_ARG" in
    auto|umu|proton|wine) ;;
    *) usage_die "invalid --runtime '$RUNTIME_ARG' (use auto, umu, proton or wine)" ;;
esac

GAMEID=${GAMEID:-0}

# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------

file_size() {
    if [ -f "$1" ]; then
        wc -c < "$1" 2>/dev/null | tr -d ' '
    else
        printf '0'
    fi
}

shquote() {
    sq_out=$(printf '%s' "$1" | sed "s/'/'\\\\''/g")
    printf "'%s'" "$sq_out"
}

# Print all arguments shell-quoted, space separated.
qjoin() {
    qj_out=""
    qj_sep=""
    for qj_a in "$@"; do
        qj_q=$(shquote "$qj_a")
        qj_out="$qj_out$qj_sep$qj_q"
        qj_sep=" "
    done
    printf '%s' "$qj_out"
}

# Make a path absolute relative to the current directory (without requiring it
# to exist). Existing "." / ".." components are not normalized for missing paths.
abs_path() {
    case "$1" in
        /*) printf '%s' "$1" ;;
        *) printf '%s/%s' "$(pwd -P)" "$1" ;;
    esac
}

# Split a TAB-separated string into ST2/ST3 (fields 2 and 3) without glob
# expansion or IFS side effects outside this function.
split_tabs() {
    st_old_ifs=$IFS
    set -f
    IFS=$TAB
    # shellcheck disable=SC2086
    set -- $1
    IFS=$st_old_ifs
    set +f
    ST2=${2:-}
    ST3=${3:-}
}

default_steam_root() {
    for dsr in \
        "$HOME/.local/share/Steam" \
        "$HOME/.steam/steam" \
        "$HOME/.steam/root" \
        "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" \
        "/usr/share/steam"
    do
        if [ -d "$dsr" ]; then
            printf '%s\n' "$dsr"
            return 0
        fi
    done
    printf '%s\n' "$HOME/.steam/steam"
}

# ---------------------------------------------------------------------------
# Game directory and prefix base
# ---------------------------------------------------------------------------

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
DEFAULT_GAME_DIR=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd -P)

if [ -n "$GAME_DIR_ARG" ]; then
    if [ -d "$GAME_DIR_ARG" ]; then
        GAME_DIR=$(CDPATH='' cd -- "$GAME_DIR_ARG" && pwd -P)
        GAME_DIR_EXISTS=1
    else
        GAME_DIR=$(abs_path "$GAME_DIR_ARG")
        GAME_DIR_EXISTS=0
    fi
else
    GAME_DIR=$DEFAULT_GAME_DIR
    GAME_DIR_EXISTS=1
fi

if [ -n "$PREFIX_ARG" ]; then
    PREFIX_BASE=$(abs_path "$PREFIX_ARG")
else
    PREFIX_BASE="${XDG_DATA_HOME:-$HOME/.local/share}/warriors-recomp"
    PREFIX_BASE=$(abs_path "$PREFIX_BASE")
fi

# Normalize the default too in case HOME/XDG_DATA_HOME was relative.
case "$PREFIX_BASE" in
    /*) ;;
    *) PREFIX_BASE=$(abs_path "$PREFIX_BASE") ;;
esac

if [ -n "$PROTON_ARG" ]; then PROTON_ARG=$(abs_path "$PROTON_ARG"); fi
if [ -n "$D3DCOMPILER47_ARG" ]; then D3DCOMPILER47_ARG=$(abs_path "$D3DCOMPILER47_ARG"); fi
if [ -n "$VKD3D_ENV" ]; then VKD3D_ENV=$(abs_path "$VKD3D_ENV"); fi
if [ -n "$DXVK_ENV" ]; then DXVK_ENV=$(abs_path "$DXVK_ENV"); fi

if [ "$DOCTOR" != 1 ]; then
    [ "$GAME_DIR_EXISTS" = 1 ] || die "game directory not found: ${GAME_DIR_ARG:-$GAME_DIR} (use --game-dir DIR)"
    if [ ! -f "$GAME_DIR/Warriors.exe" ] || [ ! -d "$GAME_DIR/compiler" ] || [ ! -d "$GAME_DIR/fsr" ]; then
        die "not a Warriors Recomp host package: $GAME_DIR (expected Warriors.exe, compiler/ and fsr/). Extract the whole host archive and keep linux/ inside it, or pass --game-dir DIR."
    fi
    [ -w "$GAME_DIR" ] || die "game directory is not writable: $GAME_DIR. The host writes Warriors.dll, logs/, hdd*/ and savestate/ beside Warriors.exe; extract the package to a writable folder (ext4/home recommended)."
fi

# ---------------------------------------------------------------------------
# Drop-in discovery (plain Wine) and Proton discovery
# ---------------------------------------------------------------------------

# Echo the directory holding d3d12.dll and d3d12core.dll for plain Wine.
find_vkd3d_src() {
    if [ -n "$VKD3D_ENV" ]; then
        for fv_d in "$VKD3D_ENV/x64" "$VKD3D_ENV"; do
            if [ -f "$fv_d/d3d12.dll" ] && [ -f "$fv_d/d3d12core.dll" ]; then
                printf '%s\n' "$fv_d"
                return 0
            fi
        done
        return 1
    fi
    for fv_d in "$GAME_DIR/linux/vkd3d-proton/x64" "$GAME_DIR/linux/vkd3d-proton"; do
        if [ -f "$fv_d/d3d12.dll" ] && [ -f "$fv_d/d3d12core.dll" ]; then
            printf '%s\n' "$fv_d"
            return 0
        fi
    done
    return 1
}

# Echo the directory holding dxgi.dll for plain Wine.
find_dxvk_src() {
    if [ -n "$DXVK_ENV" ]; then
        for fd_d in "$DXVK_ENV/x64" "$DXVK_ENV"; do
            if [ -f "$fd_d/dxgi.dll" ]; then
                printf '%s\n' "$fd_d"
                return 0
            fi
        done
        return 1
    fi
    for fd_d in "$GAME_DIR/linux/dxvk/x64" "$GAME_DIR/linux/dxvk"; do
        if [ -f "$fd_d/dxgi.dll" ]; then
            printf '%s\n' "$fd_d"
            return 0
        fi
    done
    return 1
}

check_dropin_env() {
    if [ -n "$VKD3D_ENV" ]; then
        if ! find_vkd3d_src >/dev/null; then
            die "WARRIORS_VKD3D_PROTON_DIR='$VKD3D_ENV' has no d3d12.dll and d3d12core.dll (looked in DIR/x64 and DIR). Point it at an extracted vkd3d-proton release (for example vkd3d-proton-3.2, which contains x64/d3d12.dll and x64/d3d12core.dll)."
        fi
    fi
    if [ -n "$DXVK_ENV" ]; then
        if ! find_dxvk_src >/dev/null; then
            die "WARRIORS_DXVK_DIR='$DXVK_ENV' has no dxgi.dll (looked in DIR/x64 and DIR). Point it at an extracted DXVK release (for example dxvk-3.2.1, which contains x64/dxgi.dll)."
        fi
    fi
}

# True when plain Wine has the needed native DLLs: either both drop-in
# sources are present (they will be copied by --setup-only / first launch) or
# a previous run provisioned them into <prefix>/wine.
wine_pieces_available() {
    wpa_vk=0
    wpa_dx=0
    find_vkd3d_src >/dev/null 2>&1 && wpa_vk=1
    find_dxvk_src >/dev/null 2>&1 && wpa_dx=1
    if [ "$wpa_vk" = 1 ] && [ "$wpa_dx" = 1 ]; then
        return 0
    fi
    wpa_s32="$PREFIX_BASE/wine/drive_c/windows/system32"
    if [ -f "$PREFIX_BASE/.warriors-wine-provisioned" ] && \
       [ -f "$wpa_s32/d3d12.dll" ] && [ -f "$wpa_s32/d3d12core.dll" ] && [ -f "$wpa_s32/dxgi.dll" ]; then
        return 0
    fi
    return 1
}

# Rank a Proton directory name. Higher is preferred:
#   Proton - Experimental > Proton 11.0+ > Proton 10.0 ... > GE-Proton* > other.
proton_rank() {
    awk -v n="$1" 'BEGIN {
        if (n ~ /^Proton - Experimental/) { printf "3000000"; exit }
        s = n;
        if (n ~ /^GE-Proton/) { tier = 1000000; sub(/^GE-Proton/, "", s) }
        else if (n ~ /^Proton/) { tier = 2000000; sub(/^Proton[ -]*/, "", s) }
        else { tier = 500000; sub(/^[^0-9]*/, "", s) }
        gsub(/-/, ".", s);
        if (match(s, /[0-9]+(\.[0-9]+)?/)) {
            num = substr(s, RSTART, RLENGTH);
            split(num, parts, ".");
            major = parts[1] + 0;
            minor = (2 in parts ? parts[2] + 0 : 0);
            printf "%d", tier + major * 1000 + minor * 10;
        } else {
            printf "%d", tier;
        }
    }'
}

# Candidate lines: rank<TAB>steam_root<TAB>proton_dir (deduplicated by real path
# in pick_proton, sorted best first).
proton_candidates() {
    for pc_root in \
        "$HOME/.steam/steam" \
        "$HOME/.local/share/Steam" \
        "$HOME/.steam/root" \
        "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" \
        "/usr/share/steam"
    do
        [ -d "$pc_root" ] || continue
        for pc_base in "$pc_root/steamapps/common" "$pc_root/steamapps/compatibilitytools.d" "$pc_root/compatibilitytools.d"; do
            [ -d "$pc_base" ] || continue
            for pc_d in "$pc_base"/*; do
                [ -d "$pc_d" ] || continue
                [ -f "$pc_d/proton" ] || continue
                pc_name=$(basename -- "$pc_d")
                case "$pc_name" in
                    *[Pp]roton*) ;;
                    *) continue ;;
                esac
                pc_real=$(CDPATH='' cd -- "$pc_d" && pwd -P)
                pc_rank=$(proton_rank "$pc_name")
                printf '%s\t%s\t%s\n' "$pc_rank" "$pc_root" "$pc_real"
            done
        done
    done
    pc_onpath=$(command -v proton 2>/dev/null || true)
    if [ -n "$pc_onpath" ] && [ -f "$pc_onpath" ]; then
        pc_dir=$(dirname -- "$pc_onpath")
        pc_real=$(CDPATH='' cd -- "$pc_dir" && pwd -P)
        pc_name=$(basename -- "$pc_real")
        pc_rank=$(proton_rank "$pc_name")
        pc_root=$(default_steam_root)
        printf '%s\t%s\t%s\n' "$pc_rank" "$pc_root" "$pc_real"
    fi
}

sorted_proton_candidates() {
    proton_candidates | sort -t "$TAB" -k1,1nr -k3,3 | awk -F "$TAB" '!seen[$3]++'
}

# Sets PROTON_DIR, PROTON_ORIGIN, STEAM_ROOT. Returns 0 if resolved, 1 if no
# explicit --proton/PROTONPATH was given, 2 if the explicit path is invalid.
resolve_proton_explicit() {
    PROTON_DIR=""
    PROTON_ORIGIN=""
    STEAM_ROOT=""
    [ -n "$PROTON_ARG" ] || return 1
    if [ -d "$PROTON_ARG" ] && [ -f "$PROTON_ARG/proton" ]; then
        PROTON_DIR=$(CDPATH='' cd -- "$PROTON_ARG" && pwd -P)
    elif [ -f "$PROTON_ARG" ] && [ "$(basename -- "$PROTON_ARG")" = "proton" ]; then
        PROTON_DIR=$(CDPATH='' cd -- "$(dirname -- "$PROTON_ARG")" && pwd -P)
    else
        return 2
    fi
    PROTON_ORIGIN="explicit"
    if [ -n "${STEAM_COMPAT_CLIENT_INSTALL_PATH:-}" ]; then
        STEAM_ROOT=$STEAM_COMPAT_CLIENT_INSTALL_PATH
    else
        case "$PROTON_DIR" in
            */steamapps/*) STEAM_ROOT=${PROTON_DIR%%/steamapps/*} ;;
            *) STEAM_ROOT=$(default_steam_root) ;;
        esac
    fi
    return 0
}

# Sets PROTON_DIR, PROTON_ORIGIN, STEAM_ROOT from Steam dirs / PATH.
resolve_proton_discovered() {
    PROTON_DIR=""
    PROTON_ORIGIN=""
    STEAM_ROOT=""
    rpd_best=$(sorted_proton_candidates | head -n 1)
    [ -n "$rpd_best" ] || return 1
    split_tabs "$rpd_best"
    STEAM_ROOT=$ST2
    PROTON_DIR=$ST3
    PROTON_ORIGIN="discovered"
    return 0
}

# Sets RT (umu|proton|wine or empty), RT_ERR, PROTON_DIR, PROTON_ORIGIN,
# STEAM_ROOT, UMU_BIN, WINE_BIN. Read-only: never creates or runs anything.
set_proton_arg_error() {
    RT_ERR="Proton installation not found: '$PROTON_ARG' (expected a directory containing the 'proton' script, for example .../steamapps/common/Proton 11.0, or the proton script itself)."
}

resolve_runtime() {
    RT=""
    RT_ERR=""
    UMU_BIN=""
    WINE_BIN=""
    PROTON_DIR=""
    PROTON_ORIGIN=""
    STEAM_ROOT=""
    rr_pstat=1

    case "$RUNTIME_ARG" in
        umu)
            UMU_BIN=$(command -v umu-run 2>/dev/null || true)
            if [ -z "$UMU_BIN" ]; then
                RT_ERR="--runtime umu requested but 'umu-run' was not found on PATH. Install umu-launcher or use --runtime proton/auto."
                return 0
            fi
            rr_pstat=0
            resolve_proton_explicit || rr_pstat=$?
            if [ "$rr_pstat" = 2 ]; then set_proton_arg_error; return 0; fi
            if [ "$rr_pstat" = 1 ]; then resolve_proton_discovered || true; fi
            RT=umu
            return 0
            ;;
        proton)
            rr_pstat=0
            resolve_proton_explicit || rr_pstat=$?
            if [ "$rr_pstat" = 2 ]; then set_proton_arg_error; return 0; fi
            if [ "$rr_pstat" = 1 ]; then resolve_proton_discovered || true; fi
            if [ -z "$PROTON_DIR" ]; then
                RT_ERR="--runtime proton requested but no Proton installation was found. Pass --proton PATH (a directory containing the 'proton' script) or install Steam Proton under ~/.steam/steam, ~/.local/share/Steam or compatibilitytools.d."
                return 0
            fi
            RT=proton
            return 0
            ;;
        wine)
            WINE_BIN=$(command -v wine 2>/dev/null || true)
            if [ -z "$WINE_BIN" ]; then
                RT_ERR="--runtime wine requested but 'wine' was not found on PATH. Install Wine (WineHQ 11.0 was tested) or use --runtime proton/auto."
                return 0
            fi
            RT=wine
            return 0
            ;;
        auto)
            UMU_BIN=$(command -v umu-run 2>/dev/null || true)
            if [ -n "$UMU_BIN" ]; then
                rr_pstat=0
                resolve_proton_explicit || rr_pstat=$?
                if [ "$rr_pstat" = 2 ]; then set_proton_arg_error; return 0; fi
                if [ "$rr_pstat" = 1 ]; then resolve_proton_discovered || true; fi
                RT=umu
                return 0
            fi
            rr_pstat=0
            resolve_proton_explicit || rr_pstat=$?
            if [ "$rr_pstat" = 2 ]; then set_proton_arg_error; return 0; fi
            if [ "$rr_pstat" = 1 ]; then resolve_proton_discovered || true; fi
            if [ -n "$PROTON_DIR" ]; then
                RT=proton
                return 0
            fi
            WINE_BIN=$(command -v wine 2>/dev/null || true)
            if [ -n "$WINE_BIN" ] && wine_pieces_available; then
                RT=wine
                return 0
            fi
            if [ -n "$WINE_BIN" ]; then
                RT_ERR="only system 'wine' was found, and plain Wine needs vkd3d-proton (d3d12.dll + d3d12core.dll) and DXVK's dxgi.dll drop-ins, which are missing. Put them in linux/vkd3d-proton/x64/ and linux/dxvk/x64/ (or set WARRIORS_VKD3D_PROTON_DIR and WARRIORS_DXVK_DIR), or install umu-launcher or Steam Proton. See linux/README.md."
            else
                RT_ERR="no supported runtime found: install umu-launcher, Steam Proton (in a standard Steam directory), or Wine with the vkd3d-proton and DXVK dxgi.dll drop-ins. See linux/README.md."
            fi
            return 0
            ;;
    esac
}

pfx_for_runtime() {
    case "$1" in
        umu) printf '%s\n' "$PREFIX_BASE/umu-prefix" ;;
        proton) printf '%s\n' "$PREFIX_BASE/compatdata/pfx" ;;
        wine) printf '%s\n' "$PREFIX_BASE/wine" ;;
    esac
}

# Print the WINEDLLOVERRIDES value for a runtime. `d3dcompiler_47=n` is only
# added when the prefix really has a native 64-bit d3dcompiler_47.dll: forcing
# native-only without that file makes Warriors.exe fail to load at startup
# (STATUS_DLL_NOT_FOUND), while omitting the override lets the builtin compiler
# load so the game still boots (with shader compile errors logged).
for_runtime_overrides() {
    fro_rt=$1
    fro_pfx=$(pfx_for_runtime "$fro_rt")
    fro_list=""
    case "$fro_rt" in
        umu|proton) fro_list="" ;;
        wine) fro_list="d3d12,d3d12core,dxgi" ;;
    esac
    if native_d3dcompiler_present "$fro_pfx"; then
        if [ -n "$fro_list" ]; then
            fro_list="$fro_list,d3dcompiler_47"
        else
            fro_list="d3dcompiler_47"
        fi
    fi
    fro_base=""
    if [ -n "$fro_list" ]; then
        fro_base="${fro_list}=n"
    fi
    if [ -n "${WINEDLLOVERRIDES:-}" ]; then
        if [ -n "$fro_base" ]; then
            printf '%s;%s\n' "$fro_base" "$WINEDLLOVERRIDES"
        else
            printf '%s\n' "$WINEDLLOVERRIDES"
        fi
    elif [ -n "$fro_base" ]; then
        printf '%s\n' "$fro_base"
    fi
}

wine_debug_value() {
    if [ -n "${WINEDEBUG:-}" ]; then
        printf '%s\n' "$WINEDEBUG"
    elif [ "$DEBUG" = 1 ]; then
        printf 'fixme-all,warn+all\n'
    else
        printf '%s\n' "-all"
    fi
}

# True when the prefix's d3dcompiler_47.dll is Wine's builtin compiler: Wine 11
# copies its builtin DLLs (including d3dcompiler_47.dll) into the prefix during
# wineboot. Builtin compilers carry Wine/vkd3d-shader markers; native compilers
# (winetricks' fxc2 or Microsoft's DLL) do not.
d3dcompiler_is_builtin() {
    dib_f="$1/drive_c/windows/system32/d3dcompiler_47.dll"
    [ -f "$dib_f" ] || return 1
    if grep -aq '__wine_dbch_' "$dib_f" 2>/dev/null || grep -aq 'vkd3d_shader_parse_dxbc' "$dib_f" 2>/dev/null; then
        return 0
    fi
    return 1
}

# True when a native 64-bit d3dcompiler_47.dll (not Wine's builtin) is present
# in the prefix. Native DLLs are > 1 MB (fxc2 is about 4.2 MB) and carry no
# Wine/vkd3d-shader builtin markers.
native_d3dcompiler_present() {
    ndc_f="$1/drive_c/windows/system32/d3dcompiler_47.dll"
    [ -f "$ndc_f" ] || return 1
    ndc_sz=$(file_size "$ndc_f")
    case "$ndc_sz" in
        ''|*[!0-9]*) return 1 ;;
    esac
    [ "$ndc_sz" -gt 1048576 ] || return 1
    if d3dcompiler_is_builtin "$1"; then
        return 1
    fi
    return 0
}

# ---------------------------------------------------------------------------
# Audio / Vulkan checks
# ---------------------------------------------------------------------------

audio_server_available() {
    if [ -n "${PULSE_SERVER:-}" ]; then return 0; fi
    if [ -n "${XDG_RUNTIME_DIR:-}" ] && [ -S "$XDG_RUNTIME_DIR/pulse/native" ]; then return 0; fi
    if [ -S "/run/user/$(id -u)/pulse/native" ]; then return 0; fi
    if command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then return 0; fi
    return 1
}

check_audio() {
    if audio_server_available; then
        return 0
    fi
    warn "no PulseAudio/PipeWire audio server detected (no \$XDG_RUNTIME_DIR/pulse/native socket and pactl cannot reach a server). Wine's builtin XAudio2 can fail or crash and the game will have no sound. Start PipeWire or PulseAudio for your session (on a headless box, run a PulseAudio null sink) before launching."
    return 1
}

vulkan_summary() {
    if command -v vulkaninfo >/dev/null 2>&1; then
        if command -v timeout >/dev/null 2>&1; then
            timeout 15 vulkaninfo --summary 2>&1 || true
        else
            vulkaninfo --summary 2>&1 || true
        fi
    fi
}

check_vulkan() {
    if command -v vulkaninfo >/dev/null 2>&1; then
        cv_out=$(vulkan_summary)
        if [ -z "$cv_out" ]; then
            warn "vulkaninfo produced no output; cannot confirm a working Vulkan driver (run 'vulkaninfo --summary'). The game needs Vulkan 1.3 (vkd3d-proton)."
            return 1
        fi
        if printf '%s\n' "$cv_out" | grep -qiE 'llvmpipe|lavapipe'; then
            warn "software Vulkan (llvmpipe/lavapipe) detected. The game will run very slowly; install your GPU's Vulkan driver (Mesa RADV/ANV, NVIDIA, Intel) for real rendering."
            return 1
        fi
        if printf '%s\n' "$cv_out" | grep -qi 'Cannot create Vulkan instance'; then
            warn "vulkaninfo could not create a Vulkan instance; Vulkan may not work (run 'vulkaninfo --summary')."
            return 1
        fi
        return 0
    fi
    for cv_dir in /usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d; do
        if [ -d "$cv_dir" ]; then
            for cv_f in "$cv_dir"/*.json; do
                if [ -f "$cv_f" ]; then
                    return 0
                fi
            done
        fi
    done
    warn "Vulkan was not detected (no vulkaninfo and no Vulkan ICD files under /usr/share/vulkan/icd.d). The game needs Vulkan 1.3 GPU drivers (vkd3d-proton); install Mesa RADV/ANV or your GPU vendor's Vulkan driver."
    return 1
}

# ---------------------------------------------------------------------------
# Dumps / region preflight
# ---------------------------------------------------------------------------

scan_dumps() {
    DUMP_XBE=0
    DUMP_ISO_EUR=0
    DUMP_ISO_USA=0
    DUMP_ISO_OTHER=0
    DUMP_TEXT=""
    sd_assets="$GAME_DIR/assets"
    if [ -d "$sd_assets" ]; then
        for sd_f in "$sd_assets"/*; do
            [ -f "$sd_f" ] || continue
            sd_base=$(basename -- "$sd_f")
            sd_low=$(printf '%s' "$sd_base" | tr '[:upper:]' '[:lower:]')
            case "$sd_low" in
                default.xbe)
                    DUMP_XBE=$((DUMP_XBE + 1))
                    DUMP_TEXT="${DUMP_TEXT}  $sd_base (extracted XBE)
"
                    ;;
                *.iso)
                    case "$sd_low" in
                        *usa*) DUMP_ISO_USA=$((DUMP_ISO_USA + 1)) ;;
                        *eur*|*pal*|*australia*) DUMP_ISO_EUR=$((DUMP_ISO_EUR + 1)) ;;
                        *) DUMP_ISO_OTHER=$((DUMP_ISO_OTHER + 1)) ;;
                    esac
                    DUMP_TEXT="${DUMP_TEXT}  $sd_base (disc image)
"
                    ;;
            esac
        done
    fi
    DUMP_TOTAL=$((DUMP_XBE + DUMP_ISO_EUR + DUMP_ISO_USA + DUMP_ISO_OTHER))
}

predict_region() {
    if [ -n "$REGION" ]; then
        PRED="forced by --region $REGION"
    elif [ "$DUMP_XBE" -ge 1 ]; then
        PRED="auto: extracted default.xbe present (the game detects the region from its SHA-1)"
    elif [ "$DUMP_ISO_EUR" -ge 1 ] && [ "$DUMP_ISO_USA" -ge 1 ]; then
        PRED="EUR default (both EUR and USA dumps present; use --region usa to run the USA dump)"
    elif [ "$DUMP_ISO_EUR" -ge 1 ] && [ "$DUMP_ISO_OTHER" -eq 0 ]; then
        PRED="EUR (EUR-named dump only)"
    elif [ "$DUMP_ISO_USA" -ge 1 ] && [ "$DUMP_ISO_EUR" -eq 0 ] && [ "$DUMP_ISO_OTHER" -eq 0 ]; then
        PRED="USA auto-detect (USA-named dump only)"
    elif [ "$DUMP_TOTAL" -ge 1 ]; then
        PRED="auto (the game detects the region from the XBE SHA-1)"
    else
        PRED="none (no assets/default.xbe or assets/*.iso found)"
    fi
}

free_kb_game_dir() {
    df -Pk "$GAME_DIR" 2>/dev/null | awk 'NR==2 {print $4}' || true
}

preflight() {
    scan_dumps
    predict_region
    if [ "$DUMP_TOTAL" -eq 0 ]; then
        warn "no game dump found in '$GAME_DIR/assets' (expected your own legally obtained default.xbe or *.iso). The game will show a missing-game dialog until you add one."
    else
        info "dumps in assets/:"
        printf '%s' "$DUMP_TEXT"
        info "predicted region: $PRED"
        if [ "$REGION" = "usa" ] && [ "$DUMP_XBE" -eq 0 ] && [ "$DUMP_ISO_USA" -eq 0 ] && [ "$DUMP_ISO_OTHER" -eq 0 ] && [ "$DUMP_ISO_EUR" -ge 1 ]; then
            warn "--region usa was requested but assets/ only has EUR-named disc images; the game will reject --region usa unless a USA dump is present."
        fi
        if [ "$REGION" = "eur" ] && [ "$DUMP_XBE" -eq 0 ] && [ "$DUMP_ISO_EUR" -eq 0 ] && [ "$DUMP_ISO_OTHER" -eq 0 ] && [ "$DUMP_ISO_USA" -ge 1 ]; then
            warn "--region eur was requested but assets/ only has USA-named disc images; the game will reject --region eur unless a EUR dump is present."
        fi
    fi
    if [ ! -f "$GAME_DIR/Warriors.dll" ]; then
        pf_free=$(free_kb_game_dir)
        case "$pf_free" in
            ''|*[!0-9]*) pf_free=0 ;;
        esac
        if [ "$pf_free" -lt 2097152 ]; then
            warn "less than 2 GB free on the game folder's filesystem (${pf_free} KB reported); the first-run local build needs about 1 GB plus the cached game code."
        fi
        if [ "$SETUP_ONLY" != 1 ]; then
            info "First launch: Warriors.exe compiles Warriors.dll locally from your own dump and shows a progress window ('The game is ready' -> press Enter or click Start). Allow about 1-3 minutes on a desktop (up to 5-15 minutes on a Steam Deck); later launches reuse the DLL, and switching dumps reuses the cached region DLL."
        fi
    fi
}

# ---------------------------------------------------------------------------
# Prefix preparation
# ---------------------------------------------------------------------------

print_d3dcompiler_help() {
    pdh_pfx=$1
    pdh_wine=${WINE_FOR_PREFIX:-wine}
    {
        printf '%s: Native d3dcompiler_47.dll is required: Wine/Proton'\''s builtin HLSL compiler rejects the game'\''s shaders (E5000 on 1.#INF), so movies and 3D fail to render without it.\n' "$PROG"
        printf 'Install it once into %s with one of:\n' "$pdh_pfx"
        printf '  1) winetricks (needs network):\n'
        printf '       WINE=%s WINEPREFIX=%s winetricks -q d3dcompiler_47\n' "$(shquote "$pdh_wine")" "$(shquote "$pdh_pfx")"
        printf '  2) copy a native 64-bit d3dcompiler_47.dll (e.g. fxc2 from winetricks) to:\n'
        printf '       %s/d3dcompiler_47.dll\n' "$(shquote "$pdh_pfx/drive_c/windows/system32")"
        printf '     or pass --d3dcompiler47 /path/to/d3dcompiler_47.dll to this script.\n'
        printf '  3) Steam / Steam Deck: install Protontricks, select this game'\''s prefix, and install the d3dcompiler_47 component (winetricks verb).\n'
    } >&2
}

provision_plain_wine() {
    ppw_ok=1
    ppw_s32="$PFX/drive_c/windows/system32"
    mkdir -p "$ppw_s32" || return 1
    ppw_vk=""
    ppw_dx=""
    if ppw_vk=$(find_vkd3d_src); then
        for ppw_f in d3d12.dll d3d12core.dll; do
            if [ -f "$ppw_s32/$ppw_f" ] && cmp -s "$ppw_vk/$ppw_f" "$ppw_s32/$ppw_f"; then
                continue
            fi
            if cp -f "$ppw_vk/$ppw_f" "$ppw_s32/$ppw_f"; then
                info "Provisioned vkd3d-proton $ppw_f -> $ppw_s32/$ppw_f"
            else
                warn "could not copy $ppw_vk/$ppw_f to $ppw_s32/$ppw_f"
                ppw_ok=0
            fi
        done
    elif [ -f "$PREFIX_BASE/.warriors-wine-provisioned" ] && [ -f "$ppw_s32/d3d12.dll" ] && [ -f "$ppw_s32/d3d12core.dll" ]; then
        info "vkd3d-proton drop-ins not present; reusing the previously provisioned copy in $ppw_s32"
    else
        ppw_ok=0
        warn "vkd3d-proton drop-ins not found. Put d3d12.dll and d3d12core.dll in '$GAME_DIR/linux/vkd3d-proton/x64/' or set WARRIORS_VKD3D_PROTON_DIR to an extracted vkd3d-proton release (for example vkd3d-proton-3.2 from https://github.com/HansKristian-Work/vkd3d-proton/releases)."
    fi
    if ppw_dx=$(find_dxvk_src); then
        if [ -f "$ppw_s32/dxgi.dll" ] && cmp -s "$ppw_dx/dxgi.dll" "$ppw_s32/dxgi.dll"; then
            :
        elif cp -f "$ppw_dx/dxgi.dll" "$ppw_s32/dxgi.dll"; then
            info "Provisioned DXVK dxgi.dll -> $ppw_s32/dxgi.dll"
        else
            warn "could not copy $ppw_dx/dxgi.dll to $ppw_s32/dxgi.dll"
            ppw_ok=0
        fi
    elif [ -f "$PREFIX_BASE/.warriors-wine-provisioned" ] && [ -f "$ppw_s32/dxgi.dll" ]; then
        info "DXVK dxgi.dll drop-in not present; reusing the previously provisioned copy in $ppw_s32"
    else
        ppw_ok=0
        warn "DXVK dxgi.dll drop-in not found. Put dxgi.dll in '$GAME_DIR/linux/dxvk/x64/' or set WARRIORS_DXVK_DIR to an extracted DXVK 2.1+ release (for example dxvk-3.2.1 from https://github.com/doitsujin/dxvk/releases; only x64/dxgi.dll is needed)."
    fi
    if [ "$ppw_ok" = 1 ]; then
        printf 'vkd3d-proton=%s\ndxvk=%s\n' "${ppw_vk:-provisioned}" "${ppw_dx:-provisioned}" > "$PREFIX_BASE/.warriors-wine-provisioned"
        return 0
    fi
    warn "plain Wine needs both vkd3d-proton (d3d12.dll + d3d12core.dll) and DXVK dxgi.dll copied into the prefix; without them the game crashes when it creates its swapchain (Wine's builtin dxgi.dll lacks vkd3d-proton's swapchain interface). See linux/README.md."
    return 1
}

ensure_d3dcompiler47() {
    ed_pfx=$1
    ed_s32="$ed_pfx/drive_c/windows/system32"
    ed_dst="$ed_s32/d3dcompiler_47.dll"
    if native_d3dcompiler_present "$ed_pfx"; then
        return 0
    fi
    if [ -n "$D3DCOMPILER47_ARG" ]; then
        if [ ! -f "$D3DCOMPILER47_ARG" ]; then
            warn "--d3dcompiler47 file not found: $D3DCOMPILER47_ARG"
        else
            ed_sz=$(file_size "$D3DCOMPILER47_ARG")
            if [ "$ed_sz" -le 1048576 ]; then
                warn "$D3DCOMPILER47_ARG is only $ed_sz bytes; a native 64-bit d3dcompiler_47.dll is usually several MB. Copying it anyway."
            fi
            if mkdir -p "$ed_s32" && cp -f "$D3DCOMPILER47_ARG" "$ed_dst"; then
                if native_d3dcompiler_present "$ed_pfx"; then
                    info "Installed native d3dcompiler_47.dll from $D3DCOMPILER47_ARG into $ed_s32"
                    return 0
                fi
                warn "$D3DCOMPILER47_ARG looks like Wine's builtin d3dcompiler_47.dll (Wine/vkd3d-shader markers), not the native compiler; it will not compile the game's shaders. Remove it or supply a native 64-bit d3dcompiler_47.dll (for example the fxc2 DLL that winetricks installs)."
            else
                warn "could not copy $D3DCOMPILER47_ARG to $ed_dst"
            fi
        fi
    fi
    if command -v winetricks >/dev/null 2>&1 && [ -n "$WINE_FOR_PREFIX" ] && { [ -x "$WINE_FOR_PREFIX" ] || [ -f "$WINE_FOR_PREFIX" ]; }; then
        info "Installing native d3dcompiler_47.dll with winetricks (one-time, needs network access)..."
        if WINE="$WINE_FOR_PREFIX" WINEPREFIX="$ed_pfx" WINEARCH=win64 WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES="mscoree,mshtml=${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}" winetricks -q d3dcompiler_47; then
            if native_d3dcompiler_present "$ed_pfx"; then
                info "winetricks installed native d3dcompiler_47.dll into $ed_s32"
                return 0
            fi
            warn "winetricks finished but $ed_dst is still missing or smaller than 1 MB."
        else
            warn "winetricks d3dcompiler_47 failed (see the output above)."
        fi
    fi
    warn "native d3dcompiler_47.dll is not installed in $ed_pfx."
    print_d3dcompiler_help "$ed_pfx"
    return 1
}

prepare_prefix() {
    PFX=$(pfx_for_runtime "$RT")
    SETUP_OK=1
    WINE_FOR_PREFIX=""
    case "$RT" in
        umu)
            if [ -n "$PROTON_DIR" ] && [ -f "$PROTON_DIR/files/bin/wine" ]; then
                WINE_FOR_PREFIX="$PROTON_DIR/files/bin/wine"
            fi
            ;;
        proton)
            if [ -f "$PROTON_DIR/files/bin/wine" ]; then
                WINE_FOR_PREFIX="$PROTON_DIR/files/bin/wine"
            else
                warn "Proton's wine binary was not found at '$PROTON_DIR/files/bin/wine'; prefix preparation (winetricks) may be skipped."
            fi
            ;;
        wine)
            WINE_FOR_PREFIX=$WINE_BIN
            ;;
    esac

    if [ "$RT" = "proton" ]; then
        mkdir -p "$PREFIX_BASE/compatdata" || die "cannot create prefix directory: $PREFIX_BASE/compatdata"
    else
        mkdir -p "$PREFIX_BASE" || die "cannot create prefix directory: $PREFIX_BASE"
        if [ "$RT" = "umu" ]; then
            mkdir -p "$PFX" || die "cannot create prefix directory: $PFX"
        fi
    fi

    # Fresh prefix: initialize it with wineboot so system32 and the registry
    # exist before drop-ins / winetricks are installed.
    if [ ! -d "$PFX/drive_c" ]; then
        if [ -n "$WINE_FOR_PREFIX" ] && { [ -x "$WINE_FOR_PREFIX" ] || [ -f "$WINE_FOR_PREFIX" ]; }; then
            info "Initializing the Wine prefix at $PFX (one-time; this can take a moment)..."
            if ! WINEPREFIX="$PFX" WINEARCH=win64 WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES="mscoree,mshtml=${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}" "$WINE_FOR_PREFIX" wineboot -i >/dev/null 2>&1; then
                warn "wineboot reported an error for $PFX; Wine may still finish initializing the prefix on launch."
            fi
        else
            warn "no usable wine binary for $RT; skipping explicit wineboot. The runtime will create $PFX on first launch."
        fi
    fi

    if [ "$RT" = "wine" ]; then
        if ! provision_plain_wine; then
            SETUP_OK=0
        fi
    fi

    if [ -n "$WINE_FOR_PREFIX" ] && { [ -x "$WINE_FOR_PREFIX" ] || [ -f "$WINE_FOR_PREFIX" ]; }; then
        if ! ensure_d3dcompiler47 "$PFX"; then
            SETUP_OK=0
        fi
    elif [ -n "$D3DCOMPILER47_ARG" ] && [ -f "$D3DCOMPILER47_ARG" ]; then
        # No wine binary to initialize the prefix, but a DLL was supplied:
        # copy it into the expected prefix layout anyway.
        mkdir -p "$PFX/drive_c/windows/system32" || true
        if cp -f "$D3DCOMPILER47_ARG" "$PFX/drive_c/windows/system32/d3dcompiler_47.dll"; then
            info "Installed native d3dcompiler_47.dll from $D3DCOMPILER47_ARG into $PFX/drive_c/windows/system32"
        else
            SETUP_OK=0
        fi
    else
        SETUP_OK=0
        warn "native d3dcompiler_47.dll is not installed in $PFX (no Proton/wine binary resolved for prefix preparation)."
        print_d3dcompiler_help "$PFX"
    fi

    check_audio || true
    check_vulkan || true
}

# ---------------------------------------------------------------------------
# Dry run
# ---------------------------------------------------------------------------

print_plan() {
    PP_PFX=$(pfx_for_runtime "$RT")
    PP_OV=$(for_runtime_overrides "$RT")
    PP_WDBG=$(wine_debug_value)
    if [ -n "$PP_OV" ]; then
        PP_OV_ENV="WINEDLLOVERRIDES=$(shquote "$PP_OV") "
    else
        PP_OV_ENV=""
    fi
    if [ -n "$REGION" ]; then
        set -- --region "$REGION" "$@"
    fi
    set -- "$GAME_DIR/Warriors.exe" "$@"
    PP_CARGS=$(qjoin "$@")

    printf 'runtime: %s\n' "$RT"
    case "$RT" in
        umu) printf 'umu-run: %s\n' "$UMU_BIN" ;;
        wine) printf 'wine: %s\n' "$WINE_BIN" ;;
    esac
    if [ -n "$PROTON_DIR" ]; then
        printf 'proton: %s (%s)\n' "$PROTON_DIR" "$PROTON_ORIGIN"
        printf 'steam_root: %s\n' "$STEAM_ROOT"
    else
        printf 'proton: (none; umu-run uses its own default Proton)\n'
    fi
    printf 'game_dir: %s\n' "$GAME_DIR"
    printf 'prefix: %s\n' "$PREFIX_BASE"
    printf 'wineprefix: %s\n' "$PP_PFX"
    printf 'region: %s\n' "${REGION:-auto}"
    printf 'game_args: %s\n' "$(qjoin "$@")"
    printf 'overrides: %s\n' "${PP_OV:-none}"
    printf 'winedebug: %s\n' "$PP_WDBG"
    if native_d3dcompiler_present "$PP_PFX"; then
        printf 'native_d3dcompiler47: present\n'
    elif [ -n "$D3DCOMPILER47_ARG" ] && [ -f "$D3DCOMPILER47_ARG" ]; then
        printf 'native_d3dcompiler47: missing (will copy %s)\n' "$D3DCOMPILER47_ARG"
    elif command -v winetricks >/dev/null 2>&1 && [ -n "$WINE_FOR_PREFIX_CHECK" ]; then
        printf 'native_d3dcompiler47: missing (will run winetricks -q d3dcompiler_47)\n'
    elif command -v winetricks >/dev/null 2>&1; then
        printf 'native_d3dcompiler47: missing (will run winetricks -q d3dcompiler_47 if a Proton/wine binary is available)\n'
    else
        printf 'native_d3dcompiler47: missing (winetricks not found; pass --d3dcompiler47 PATH or install it manually)\n'
    fi
    if [ "$RT" = "wine" ]; then
        if pp_vk=$(find_vkd3d_src); then printf 'vkd3d_proton_dropin: %s\n' "$pp_vk"; else printf 'vkd3d_proton_dropin: (none; expecting previously provisioned prefix)\n'; fi
        if pp_dx=$(find_dxvk_src); then printf 'dxvk_dropin: %s\n' "$pp_dx"; else printf 'dxvk_dropin: (none; expecting previously provisioned prefix)\n'; fi
    fi
    if [ "$DEBUG" = 1 ]; then printf 'debug: 1\n'; else printf 'debug: 0\n'; fi

    case "$RT" in
        umu)
            if [ -n "$PROTON_DIR" ]; then
                printf "command: cd %s && env WINEPREFIX=%s PROTONPATH=%s GAMEID=%s %sWINEDEBUG=%s %s %s\n" \
                    "$(shquote "$GAME_DIR")" "$(shquote "$PP_PFX")" "$(shquote "$PROTON_DIR")" "$(shquote "$GAMEID")" \
                    "$PP_OV_ENV" "$(shquote "$PP_WDBG")" "$(shquote "$UMU_BIN")" "$PP_CARGS"
            else
                printf "command: cd %s && env WINEPREFIX=%s GAMEID=%s %sWINEDEBUG=%s %s %s\n" \
                    "$(shquote "$GAME_DIR")" "$(shquote "$PP_PFX")" "$(shquote "$GAMEID")" \
                    "$PP_OV_ENV" "$(shquote "$PP_WDBG")" "$(shquote "$UMU_BIN")" "$PP_CARGS"
            fi
            ;;
        proton)
            if [ "$DEBUG" = 1 ]; then
                printf "command: cd %s && env STEAM_COMPAT_CLIENT_INSTALL_PATH=%s STEAM_COMPAT_DATA_PATH=%s PROTON_LOG=1 %sWINEDEBUG=%s %s waitforexitandrun %s\n" \
                    "$(shquote "$GAME_DIR")" "$(shquote "$STEAM_ROOT")" "$(shquote "$PREFIX_BASE/compatdata")" \
                    "$PP_OV_ENV" "$(shquote "$PP_WDBG")" "$(shquote "$PROTON_DIR/proton")" "$PP_CARGS"
            else
                printf "command: cd %s && env STEAM_COMPAT_CLIENT_INSTALL_PATH=%s STEAM_COMPAT_DATA_PATH=%s %sWINEDEBUG=%s %s waitforexitandrun %s\n" \
                    "$(shquote "$GAME_DIR")" "$(shquote "$STEAM_ROOT")" "$(shquote "$PREFIX_BASE/compatdata")" \
                    "$PP_OV_ENV" "$(shquote "$PP_WDBG")" "$(shquote "$PROTON_DIR/proton")" "$PP_CARGS"
            fi
            ;;
        wine)
            printf "command: cd %s && env WINEPREFIX=%s WINEARCH=%s %sWINEDEBUG=%s %s %s\n" \
                "$(shquote "$GAME_DIR")" "$(shquote "$PP_PFX")" "'win64'" "$PP_OV_ENV" "$(shquote "$PP_WDBG")" \
                "$(shquote "$WINE_BIN")" "$PP_CARGS"
            ;;
    esac
}

# ---------------------------------------------------------------------------
# Doctor (read-only)
# ---------------------------------------------------------------------------

doctor() {
    printf '== System ==\n'
    doc_distro="unknown"
    if [ -r /etc/os-release ]; then
        doc_distro=$(sed -n 's/^PRETTY_NAME=//p' /etc/os-release | head -n 1 | tr -d '"')
    fi
    printf 'distro: %s\n' "${doc_distro:-unknown}"
    printf 'kernel: %s\n' "$(uname -srm 2>/dev/null || printf 'unknown')"
    printf 'session: %s (WAYLAND_DISPLAY=%s, DISPLAY=%s)\n' "${XDG_SESSION_TYPE:-unknown}" "${WAYLAND_DISPLAY:-}" "${DISPLAY:-}"

    printf '\n== Vulkan ==\n'
    if command -v vulkaninfo >/dev/null 2>&1; then
        doc_vk=$(vulkan_summary)
        printf '%s\n' "$doc_vk" | sed -n '1,60p'
        if printf '%s\n' "$doc_vk" | grep -qiE 'llvmpipe|lavapipe'; then
            printf 'WARNING: software Vulkan (llvmpipe/lavapipe) detected; rendering will be very slow.\n'
        elif [ -z "$doc_vk" ] || printf '%s\n' "$doc_vk" | grep -qi 'Cannot create Vulkan instance'; then
            printf 'WARNING: vulkaninfo did not report a working Vulkan device.\n'
        fi
    else
        printf 'vulkaninfo: not found (install vulkan-tools to inspect the driver)\n'
        doc_icd=0
        for doc_dir in /usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d; do
            if [ -d "$doc_dir" ]; then
                for doc_f in "$doc_dir"/*.json; do
                    if [ -f "$doc_f" ]; then doc_icd=1; fi
                done
            fi
        done
        if [ "$doc_icd" = 1 ]; then
            printf 'Vulkan ICD files: present\n'
        else
            printf 'WARNING: no Vulkan ICD files found; install Vulkan 1.3 GPU drivers.\n'
        fi
    fi

    printf '\n== Audio ==\n'
    if audio_server_available; then
        printf 'audio server: available\n'
    else
        printf 'audio server: NOT detected\n'
        printf 'WARNING: without PipeWire/PulseAudio, Wine XAudio2 may fail or crash and the game will be silent.\n'
    fi
    if command -v pactl >/dev/null 2>&1; then
        doc_pactl=$(pactl info 2>/dev/null | sed -n 's/^\(Server Name\|Server Version\|Default Sink\): /  \1: /p' || true)
        if [ -n "$doc_pactl" ]; then printf '%s\n' "$doc_pactl"; fi
    fi

    printf '\n== Runtimes ==\n'
    printf 'umu-run: %s\n' "$(command -v umu-run 2>/dev/null || printf 'not found')"
    printf 'winetricks: %s\n' "$(command -v winetricks 2>/dev/null || printf 'not found')"
    doc_wine=$(command -v wine 2>/dev/null || true)
    if [ -n "$doc_wine" ]; then
        if command -v timeout >/dev/null 2>&1; then
            doc_wv=$(timeout 10 "$doc_wine" --version 2>/dev/null | head -n 1 || true)
        else
            doc_wv=$("$doc_wine" --version 2>/dev/null | head -n 1 || true)
        fi
        printf 'wine: %s (%s)\n' "$doc_wine" "${doc_wv:-version unknown}"
    else
        printf 'wine: not found\n'
    fi
    doc_cands=$(sorted_proton_candidates || true)
    if [ -n "$doc_cands" ]; then
        printf 'proton candidates (best first):\n'
        printf '%s\n' "$doc_cands" | while IFS=$TAB read -r doc_rank doc_root doc_dir; do
            : "$doc_rank"
            printf '  - %s (steam root: %s)\n' "$doc_dir" "$doc_root"
        done
    else
        printf 'proton candidates: none found\n'
    fi
    if [ -n "$RT" ]; then
        printf 'selected runtime: %s (requested: %s)\n' "$RT" "$RUNTIME_ARG"
        if [ -n "$PROTON_DIR" ]; then printf 'selected proton: %s (%s)\n' "$PROTON_DIR" "$PROTON_ORIGIN"; fi
    else
        printf 'selected runtime: none (requested: %s)\n' "$RUNTIME_ARG"
        if [ -n "$RT_ERR" ]; then printf 'reason: %s\n' "$RT_ERR"; fi
    fi

    printf '\n== Prefix ==\n'
    printf 'prefix base: %s (exists: %s)\n' "$PREFIX_BASE" "$(if [ -d "$PREFIX_BASE" ]; then printf yes; else printf no; fi)"
    if [ -n "$RT" ]; then
        doc_pfx=$(pfx_for_runtime "$RT")
        printf 'wineprefix (%s): %s (exists: %s)\n' "$RT" "$doc_pfx" "$(if [ -d "$doc_pfx/drive_c" ]; then printf yes; else printf no; fi)"
        doc_dc="$doc_pfx/drive_c/windows/system32/d3dcompiler_47.dll"
        if native_d3dcompiler_present "$doc_pfx"; then
            printf 'native d3dcompiler_47.dll: present (%s bytes)\n' "$(file_size "$doc_dc")"
        elif d3dcompiler_is_builtin "$doc_pfx"; then
            printf 'native d3dcompiler_47.dll: missing (prefix has Wine builtin d3dcompiler_47.dll, %s bytes; setup/first launch will try winetricks or --d3dcompiler47)\n' "$(file_size "$doc_dc")"
        elif [ -f "$doc_dc" ]; then
            printf 'native d3dcompiler_47.dll: present but too small (%s bytes; probably not the native compiler)\n' "$(file_size "$doc_dc")"
        else
            printf 'native d3dcompiler_47.dll: missing (setup/first launch will try winetricks or --d3dcompiler47)\n'
        fi
        doc_s32="$doc_pfx/drive_c/windows/system32"
        if [ -f "$doc_s32/d3d12core.dll" ]; then
            printf 'plain-wine vkd3d-proton in prefix: d3d12core.dll present\n'
        else
            printf 'plain-wine vkd3d-proton in prefix: not present\n'
        fi
        if [ -f "$doc_s32/dxgi.dll" ]; then
            printf 'plain-wine DXVK dxgi.dll in prefix: present\n'
        else
            printf 'plain-wine DXVK dxgi.dll in prefix: not present\n'
        fi
        if [ -f "$PREFIX_BASE/.warriors-wine-provisioned" ]; then
            printf 'wine provisioning marker: present\n'
        else
            printf 'wine provisioning marker: absent\n'
        fi
    fi
    if doc_vkdrop=$(find_vkd3d_src); then printf 'vkd3d-proton drop-in: %s\n' "$doc_vkdrop"; else printf 'vkd3d-proton drop-in: not found (expected linux/vkd3d-proton/x64/d3d12.dll + d3d12core.dll or WARRIORS_VKD3D_PROTON_DIR)\n'; fi
    if doc_dxdrop=$(find_dxvk_src); then printf 'DXVK dxgi drop-in: %s\n' "$doc_dxdrop"; else printf 'DXVK dxgi drop-in: not found (expected linux/dxvk/x64/dxgi.dll or WARRIORS_DXVK_DIR)\n'; fi

    printf '\n== Game ==\n'
    printf 'game dir: %s%s\n' "$GAME_DIR" "$(if [ "$GAME_DIR_EXISTS" = 1 ]; then printf ''; else printf ' (NOT FOUND)'; fi)"
    printf 'Warriors.exe: %s\n' "$(if [ -f "$GAME_DIR/Warriors.exe" ]; then printf 'present (%s bytes)' "$(file_size "$GAME_DIR/Warriors.exe")"; else printf 'MISSING'; fi)"
    printf 'compiler/: %s\n' "$(if [ -d "$GAME_DIR/compiler" ]; then printf present; else printf MISSING; fi)"
    printf 'fsr/: %s\n' "$(if [ -d "$GAME_DIR/fsr" ]; then printf present; else printf MISSING; fi)"
    printf 'writable: %s\n' "$(if [ -d "$GAME_DIR" ] && [ -w "$GAME_DIR" ]; then printf yes; else printf no; fi)"
    printf 'Warriors.dll: %s\n' "$(if [ -f "$GAME_DIR/Warriors.dll" ]; then printf 'present (%s bytes; later launches reuse it)' "$(file_size "$GAME_DIR/Warriors.dll")"; else printf 'absent (first launch builds it locally from your dump)'; fi)"
    scan_dumps
    predict_region
    if [ "$DUMP_TOTAL" -gt 0 ]; then
        printf 'dumps in assets/:\n'
        printf '%s' "$DUMP_TEXT"
    else
        printf 'dumps in assets/: none (put your own default.xbe or *.iso in assets/)\n'
    fi
    printf 'predicted region: %s\n' "$PRED"
    doc_free=$(free_kb_game_dir)
    case "$doc_free" in ''|*[!0-9]*) doc_free=0 ;; esac
    printf 'free space on game filesystem: %s KB\n' "$doc_free"

    printf '\n== Hints ==\n'
    printf '%s\n' '- Native d3dcompiler_47.dll is required in the prefix for shaders (E5000 on 1.#INF otherwise). Steam Deck: Protontricks -> d3dcompiler_47; desktop: let the wrapper run winetricks or pass --d3dcompiler47 PATH.'
    printf '%s\n' '- Plain Wine also needs vkd3d-proton (d3d12.dll + d3d12core.dll) and DXVK dxgi.dll; Proton and umu bundle them.'
    printf '%s\n' '- No PulseAudio/PipeWire server? Start one; headless containers can use a PulseAudio null sink.'
    printf '%s\n' '- Proton/umu, Steam Deck/gamescope, real-GPU performance and audio by ear are not verified by this report; see linux/README.md for tested vs untested.'
    return 0
}

# ---------------------------------------------------------------------------
# Launch
# ---------------------------------------------------------------------------

launch() {
    LAUNCH_PFX=$(pfx_for_runtime "$RT")
    LAUNCH_OV=$(for_runtime_overrides "$RT")
    LAUNCH_WDBG=$(wine_debug_value)

    if [ "$RT" = "proton" ]; then
        mkdir -p "$PREFIX_BASE/compatdata" || die "cannot create prefix directory: $PREFIX_BASE/compatdata"
    fi

    cd "$GAME_DIR" || die "cannot enter game directory: $GAME_DIR"
    if [ -n "$REGION" ]; then
        set -- --region "$REGION" "$@"
    fi
    set -- "$GAME_DIR/Warriors.exe" "$@"

    info "launching via $RT (prefix: $LAUNCH_PFX)"
    case "$RT" in
        umu)
            if [ -n "$PROTON_DIR" ]; then
                WINEPREFIX="$LAUNCH_PFX" PROTONPATH="$PROTON_DIR" GAMEID="$GAMEID" \
                    WINEDLLOVERRIDES="$LAUNCH_OV" WINEDEBUG="$LAUNCH_WDBG" \
                    "$UMU_BIN" "$@"
            else
                WINEPREFIX="$LAUNCH_PFX" GAMEID="$GAMEID" \
                    WINEDLLOVERRIDES="$LAUNCH_OV" WINEDEBUG="$LAUNCH_WDBG" \
                    "$UMU_BIN" "$@"
            fi
            ;;
        proton)
            if [ "$DEBUG" = 1 ]; then
                STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM_ROOT" STEAM_COMPAT_DATA_PATH="$PREFIX_BASE/compatdata" \
                    PROTON_LOG="${PROTON_LOG:-1}" WINEDLLOVERRIDES="$LAUNCH_OV" WINEDEBUG="$LAUNCH_WDBG" \
                    "$PROTON_DIR/proton" waitforexitandrun "$@"
            else
                STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM_ROOT" STEAM_COMPAT_DATA_PATH="$PREFIX_BASE/compatdata" \
                    WINEDLLOVERRIDES="$LAUNCH_OV" WINEDEBUG="$LAUNCH_WDBG" \
                    "$PROTON_DIR/proton" waitforexitandrun "$@"
            fi
            ;;
        wine)
            WINEPREFIX="$LAUNCH_PFX" WINEARCH=win64 \
                WINEDLLOVERRIDES="$LAUNCH_OV" WINEDEBUG="$LAUNCH_WDBG" \
                "$WINE_BIN" "$@"
            ;;
    esac
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

if [ "$DOCTOR" != 1 ]; then
    check_dropin_env
fi

resolve_runtime

if [ "$DOCTOR" = 1 ]; then
    # Provide the wine binary that would be used for setup hints.
    WINE_FOR_PREFIX=""
    if [ -n "$RT" ]; then
        case "$RT" in
            wine) WINE_FOR_PREFIX=$WINE_BIN ;;
            proton|umu) if [ -n "$PROTON_DIR" ] && [ -f "$PROTON_DIR/files/bin/wine" ]; then WINE_FOR_PREFIX="$PROTON_DIR/files/bin/wine"; fi ;;
        esac
    fi
    WINE_FOR_PREFIX_CHECK=$WINE_FOR_PREFIX
    doctor
    exit 0
fi

if [ -z "$RT" ]; then
    die "${RT_ERR:-could not resolve a Wine/Proton runtime}"
fi

if [ "$RT" = "wine" ] && ! wine_pieces_available; then
    die "plain Wine needs both vkd3d-proton (d3d12.dll + d3d12core.dll) and DXVK's dxgi.dll, and the drop-ins are missing. Put them in '$GAME_DIR/linux/vkd3d-proton/x64/' and '$GAME_DIR/linux/dxvk/x64/' (extracted from vkd3d-proton 3.2 and DXVK 2.1+; only DXVK's x64/dxgi.dll is needed), or set WARRIORS_VKD3D_PROTON_DIR and WARRIORS_DXVK_DIR. Without them plain Wine crashes at swapchain creation (Wine's builtin dxgi.dll is not enough). Alternatively use umu-launcher or Steam Proton, which bundle both, or pass --region/--runtime to pick another runtime. See linux/README.md."
fi

# The wine binary that would be used for prefix setup (for dry-run hints).
WINE_FOR_PREFIX=""
case "$RT" in
    wine) WINE_FOR_PREFIX=$WINE_BIN ;;
    proton|umu) if [ -n "$PROTON_DIR" ] && [ -f "$PROTON_DIR/files/bin/wine" ]; then WINE_FOR_PREFIX="$PROTON_DIR/files/bin/wine"; fi ;;
esac
WINE_FOR_PREFIX_CHECK=$WINE_FOR_PREFIX

if [ "$DRY_RUN" = 1 ]; then
    print_plan "$@"
    exit 0
fi

preflight

prepare_prefix

if [ "$SETUP_ONLY" = 1 ]; then
    if [ "$SETUP_OK" = 1 ]; then
        info "prefix setup complete ($RT): $PFX"
        info "run 'bash linux/run-warriors.sh' (or with --region eur|usa) to start the game."
        exit 0
    fi
    printf '%s: error: prefix setup incomplete for %s (%s); see the warnings above.\n' "$PROG" "$RT" "$PFX" >&2
    exit 1
fi

if [ "$SETUP_OK" != 1 ]; then
    warn "continuing without a fully prepared prefix; if the game shows shader compile errors (E5000) or crashes at swapchain creation, fix the warnings above and relaunch."
fi

launch "$@"
