#!/usr/bin/env bash
# WWHD setup for Linux: builds WWHD for the Switch 2 from your own copy of the game
# and lays out a ready-to-copy SD card folder under build/sd/switch/wwhd/.
set -euo pipefail

# ---------------------------------------------------------------------------------------------------------------
# CLI flags & defaults

GAME_DIR=""
IMAGE=""
WUA=""
DEPS_DIR=""
FRESH=0
HD=""
NO_HD=0
HD_ONLY=0
REBUILD_HD=0

usage() {
    cat <<'HELP'
Usage: ./setup.sh [options]

Options:
  -GameDir <path>     an extracted game (code/, content/, meta/)
  -Image <path>       a disc image (.wux or .wud): <image>.key next to it
  -Wua <path>         a Cemu archive (.wua)
  -DepsDir <path>     local folder containing pre-downloaded dependency archives
  -Fresh              translate the game code again even if it is up to date
  -Hd 2d              make the HD textures without asking (step 7)
  -NoHd               no HD textures, and no question about them
  -HdOnly             only step 7 (the rest done before): HD textures for an existing build
  -RebuildHd          HD textures made again from the start
  -h, -Help           show this help message
HELP
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -GameDir)     GAME_DIR="${2:-}"; shift 2 ;;
        -Image)       IMAGE="${2:-}"; shift 2 ;;
        -Wua)         WUA="${2:-}"; shift 2 ;;
        -DepsDir)     DEPS_DIR="${2:-}"; shift 2 ;;
        -Fresh)       FRESH=1; shift ;;
        -Hd)          HD="${2:-}"; shift 2 ;;
        -NoHd)        NO_HD=1; shift ;;
        -HdOnly)      HD_ONLY=1; shift ;;
        -RebuildHd)   REBUILD_HD=1; shift ;;
        -h|-Help)     usage; exit 0 ;;
        *)            echo "Unknown option: $1" >&2; usage; exit 1 ;;
    esac
done

# ---------------------------------------------------------------------------------------------------------------
# Constants & paths

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ -f "$SCRIPT_DIR/tools/switch/build.sh" ]]; then
    ROOT="$SCRIPT_DIR"
elif [[ -f "$SCRIPT_DIR/../../tools/switch/build.sh" ]]; then
    ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
else
    echo "SETUP ERROR: Could not locate repo root (missing tools/switch/build.sh)." >&2
    exit 1
fi

BUILD="$ROOT/build"
TOTAL=7

GH_HOST="github.com"
DEPS_RELEASE="https://${GH_HOST}/Nazh-AU/WWHD/releases/download/build-tools-1"
DRAKO3D_NAME="drako3d-switch2-prebuilt.zip"
DRAKO3D_SHA256="202cc902a6f26fcb457bafce1670ca23d9a1cef04f16e54a214fcecc62f14239"
DRAKO3D_FILES=(
    "libounce/lib/libdrako3d.a"
    "libounce/include/drako3d.h"
    "portlibs/switch2/lib/libuam2rt.a"
)
UAM2_LINUX_NAME="uam2-linux-x86_64.zip"
UAM2_REPO="https://${GH_HOST}/ouncebrew/uam2.git"

DKP_PACKAGES=(devkitA64 switch-dev switch-cmake switch-lz4 switch-zlib deko3d uam)
DKP_CHECK=(devkitA64 libnx switch-tools switch-cmake switch-lz4 switch-zlib deko3d uam)
OUNCE_PACKAGES=(libounce ouncevk libkaihen)
OUNCE_HOST="pkg.ouncebrew.org"
OUNCE_SERVER="https://${OUNCE_HOST}"
OUNCE_KEY="DFEAE7FA965D1E6C0D41D4D75DB9FDBFA4A4DE29"

REALESRGAN_URL="https://${GH_HOST}/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-ubuntu.zip"
REALESRGAN_SHA256="e5aa6eb131234b87c0c51f82b89390f5e3e642b7b70f2b9bbe95b6a285a40c96"
TEXCONV_URL="https://${GH_HOST}/microsoft/DirectXTex/releases/download/may2026/texconv.exe"
TEXCONV_SHA256="dcfdec10244e02cf5037fba089c55fb7e1326b1c8181742d77d15fa5cb5eef06"

# ---------------------------------------------------------------------------------------------------------------
# Helpers

say()  { printf '%s\n' "$*"; }
step() { printf '\n\033[36m[%d/%d] %s\033[0m\n' "$1" "$TOTAL" "$2"; }
ok()   { printf '  \033[32mOK: %s\033[0m\n' "$1"; }
note() { printf '  %s\n' "$1"; }
warn() { printf '  \033[33mWARNING: %s\033[0m\n' "$1"; }
die()  { printf '\n\033[31msetup stopped: %s\033[0m\n' "$1" >&2; exit 1; }

clean_path() {
    local p="${1:-}"
    p="${p#"${p%%[![:space:]]*}"}"
    p="${p%"${p##*[![:space:]]}"}"
    p="${p#\"}"; p="${p%\"}"
    p="${p#\'}"; p="${p%\'}"
    printf '%s' "$p"
}

ask_yes_no() {
    local reply
    read -r -p "  $1 [Y/n] " reply || reply=""
    [[ -z "$reply" || "$reply" =~ ^[Yy] ]]
}

ask_no_yes() {
    local reply
    read -r -p "  $1 [y/N] " reply || reply=""
    [[ "$reply" =~ ^[Yy] ]]
}

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print tolower($1)}'
    else
        shasum -a 256 "$1" | awk '{print tolower($1)}'
    fi
}

get_pinned() {
    local url="$1" dest="$2" expected="$3"
    if [[ -f "$dest" && "$(sha256_of "$dest")" == "$expected" ]]; then
        return 0
    fi
    curl -fsSL -o "${dest}.part" "$url" || { rm -f "${dest}.part"; return 1; }
    if [[ "$(sha256_of "${dest}.part")" != "$expected" ]]; then
        rm -f "${dest}.part"
        echo "checksum mismatch for $url" >&2
        return 1
    fi
    mv -f "${dest}.part" "$dest"
}

dkp_exec() {
    if [[ "${EUID:-$(id -u)}" -eq 0 || ( -w "$DKP" && ( ! -d "$DKP/libounce" || -w "$DKP/libounce" ) ) ]]; then
        "$@"
    else
        sudo "$@"
    fi
}

find_devkitpro() {
    local candidates=()
    [[ -n "${DEVKITPRO:-}" ]] && candidates+=("$DEVKITPRO")
    candidates+=("/opt/devkitpro" "$HOME/devkitpro")
    local dir
    for dir in "${candidates[@]}"; do
        if [[ -d "$dir" ]] && { command -v dkp-pacman >/dev/null 2>&1 || [[ -x "$dir/pacman/bin/pacman" ]]; }; then
            printf '%s' "$dir"
            return 0
        fi
    done
    return 1
}

find_dkp_pacman() {
    if command -v dkp-pacman >/dev/null 2>&1; then
        command -v dkp-pacman
    elif [[ -x "$DKP/pacman/bin/pacman" ]]; then
        printf '%s' "$DKP/pacman/bin/pacman"
    else
        return 1
    fi
}

find_python() {
    local py
    for py in python3.16 python3.15 python3.14 python3.13 python3.12 python3.11 python3.10 python3; do
        if command -v "$py" >/dev/null 2>&1; then
            if "$py" -c 'import sys, venv; sys.exit(0 if sys.version_info >= (3, 10) else 1)' 2>/dev/null; then
                command -v "$py"
                return 0
            fi
        fi
    done
    return 1
}

pip_install() {
    local py="$1"; shift
    if "$py" -m pip install --user --disable-pip-version-check "$@" >/dev/null 2>&1; then
        return 0
    fi
    "$py" -m pip install --user --break-system-packages --disable-pip-version-check "$@"
}

valid_game_folder() {
    local d="${1:-}"
    [[ -n "$d" && -f "$d/code/cking.rpx" && -d "$d/content" && -f "$d/meta/meta.xml" ]]
}

build_native_uam2() {
    local uam2_dest="$1"
    local work="$BUILD/uam2-src"
    local missing_tools=()
    local tool
    for tool in git ninja rustc cargo bindgen cbindgen glslangValidator pkg-config; do
        command -v "$tool" >/dev/null 2>&1 || missing_tools+=("$tool")
    done
    if [[ "${#missing_tools[@]}" -gt 0 ]]; then
        die "No prebuilt Linux uam2 found, and building uam2 from source requires: ${missing_tools[*]}. Install them (plus libdrm-dev) or set WWHD_UAM2=/path/to/uam2."
    fi

    local meson_bin="meson"
    if ! command -v meson >/dev/null 2>&1 || ! meson --version | awk -F. '{exit ($1 > 1 || ($1 == 1 && $2 >= 8)) ? 0 : 1}'; then
        note "setting up temporary Meson >= 1.8 venv (avoids Meson 1.7 bindgen subproject bug)"
        "$PY" -m venv "$BUILD/meson-venv"
        "$BUILD/meson-venv/bin/pip" install --quiet --upgrade meson ninja
        meson_bin="$BUILD/meson-venv/bin/meson"
    fi

    if [[ ! -d "$work/.git" ]]; then
        note "cloning ouncebrew/uam2 (first-time native shader compiler build)"
        rm -rf "$work"
        git clone --recursive "$UAM2_REPO" "$work"
    fi

    note "compiling native Linux uam2 (this only runs once)"
    "$meson_bin" setup "$work/build" "$work" --wipe -Dbuildtype=debugoptimized
    ninja -C "$work/build"

    local built_bin=""
    if [[ -x "$work/build/source/uam2" ]]; then
        built_bin="$work/build/source/uam2"
    elif [[ -x "$work/build/uam2" ]]; then
        built_bin="$work/build/uam2"
    else
        die "uam2 compiled, but binary was not found in $work/build"
    fi

    dkp_exec mkdir -p "$(dirname "$uam2_dest")"
    dkp_exec install -m 0755 "$built_bin" "$uam2_dest"
}

# ---------------------------------------------------------------------------------------------------------------
# Initialization & game input resolution

mkdir -p "$BUILD"
exec > >(tee "$BUILD/setup.log") 2>&1

say ""
say "WWHD setup (Switch 2)"
say "  folder: $ROOT"

HOST_MISSING=()
for cmd in cmake make unzip curl rsync; do
    command -v "$cmd" >/dev/null 2>&1 || HOST_MISSING+=("$cmd")
done
[[ "${#HOST_MISSING[@]}" -eq 0 ]] || die "missing required host tools: ${HOST_MISSING[*]}"

SOURCE_COUNT=0
[[ -n "$GAME_DIR" ]] && ((SOURCE_COUNT++)) || true
[[ -n "$IMAGE" ]]    && ((SOURCE_COUNT++)) || true
[[ -n "$WUA" ]]      && ((SOURCE_COUNT++)) || true
[[ "$SOURCE_COUNT" -le 1 ]] || die "specify only one of --game-dir, --image, or --wua"

if [[ "$SOURCE_COUNT" -eq 0 ]]; then
    if valid_game_folder "$ROOT/game"; then
        GAME_DIR="$ROOT/game"
        say "  game: $GAME_DIR (found in the WWHD folder)"
    else
        say ""
        say "  Where is your game? Enter the path to one of these:"
        say "    - an extracted game folder (containing code, content, and meta)"
        say "    - a disc image (.wux or .wud) with <image>.key next to it"
        say "    - a Cemu archive (.wua)"
        read -r -p "  Game: " p || p=""
        p="$(clean_path "$p")"
        [[ -n "$p" ]] || die "no game given"
        if [[ -d "$p" ]]; then
            GAME_DIR="$p"
        elif [[ "$p" =~ \.wua$ ]]; then
            WUA="$p"
        elif [[ "$p" =~ \.(wux|wud)$ ]]; then
            IMAGE="$p"
        else
            die "not a game folder, .wux, .wud, or .wua: $p"
        fi
    fi
fi

[[ -n "$GAME_DIR" ]] && GAME_DIR="$(cd "$(clean_path "$GAME_DIR")" && pwd)"
[[ -n "$IMAGE" ]]    && IMAGE="$(cd "$(dirname "$(clean_path "$IMAGE")")" && pwd)/$(basename "$(clean_path "$IMAGE")")"
[[ -n "$WUA" ]]      && WUA="$(cd "$(dirname "$(clean_path "$WUA")")" && pwd)/$(basename "$(clean_path "$WUA")")"

# ---------------------------------------------------------------------------------------------------------------
step 1 "devkitPro and Python"

DKP="$(find_devkitpro)" || die "devkitPro not found. Install devkitpro-pacman first, then re-run setup.sh."
export DEVKITPRO="$DKP"
export PATH="$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:$PATH"
ok "devkitPro in $DKP"

PY="$(find_python)" || die "Python 3.10 or newer (with venv) is required."
ok "Python: $PY"

declare -A MODS=( [PIL]=pillow )
[[ -n "$IMAGE" ]] && MODS[Crypto]=pycryptodome
MISSING_PY=()
for mod in "${!MODS[@]}"; do
    "$PY" -c "import importlib.util, sys; sys.exit(0 if importlib.util.find_spec('$mod') else 1)" 2>/dev/null \
        || MISSING_PY+=("${MODS[$mod]}")
done
if [[ "${#MISSING_PY[@]}" -gt 0 ]]; then
    note "installing Python packages: ${MISSING_PY[*]}"
    if ! pip_install "$PY" "${MISSING_PY[@]}"; then
        if [[ " ${MISSING_PY[*]} " == *" pycryptodome "* ]]; then
            die "pycryptodome could not be installed (required to decrypt .wux/.wud disc images)"
        fi
        warn "pillow could not be installed: step 7 (HD textures) will retry if selected"
    fi
fi
ok "Python packages"

# ---------------------------------------------------------------------------------------------------------------
step 2 "the Switch toolchain and the Switch 2 SDK (devkitPro packages)"

if [[ "$HD_ONLY" -eq 1 ]]; then
    note "skipped (--hd-only)"
else
    DKP_PACMAN="$(find_dkp_pacman)" || die "dkp-pacman not found"
    WANT=("${DKP_PACKAGES[@]}" "${OUNCE_PACKAGES[@]}")
    if sudo "$DKP_PACMAN" -Q "${DKP_CHECK[@]}" "${OUNCE_PACKAGES[@]}" >/dev/null 2>&1; then
        ok "all installed"
    else
        if [[ -f "$DKP/pacman/etc/pacman.conf" ]]; then
            PACMAN_CONF="$DKP/pacman/etc/pacman.conf"
            PACMAN_KEY="$DKP/pacman/bin/pacman-key"
            GPG_ARGS=(--gpgdir "$DKP/pacman/etc/pacman.d/gnupg")
        else
            PACMAN_CONF="/etc/pacman.conf"
            PACMAN_KEY="pacman-key"
            GPG_ARGS=()
        fi

        if ! grep -q '^\[ounce\]' "$PACMAN_CONF" 2>/dev/null; then
            note "adding the ouncebrew package repository ($OUNCE_SERVER)"
            TMP_KEY="$(mktemp)"
            curl -fsSL -o "$TMP_KEY" "$OUNCE_SERVER/ounce.gpg" || { rm -f "$TMP_KEY"; die "failed to download ounce.gpg"; }
            sudo "$PACMAN_KEY" "${GPG_ARGS[@]}" --add "$TMP_KEY"
            sudo "$PACMAN_KEY" "${GPG_ARGS[@]}" --lsign-key "$OUNCE_KEY"
            rm -f "$TMP_KEY"
            printf '\n[ounce]\nServer = %s\n' "$OUNCE_SERVER" | sudo tee -a "$PACMAN_CONF" >/dev/null
        fi

        note "updating devkitPro and installing packages"
        sudo "$DKP_PACMAN" -Syu --noconfirm >/dev/null || true
        sudo "$DKP_PACMAN" -Syu --needed --noconfirm "${WANT[@]}" \
            || die "pacman failed to install packages. Run 'sudo $DKP_PACMAN -Syu' and try again."
        ok "installed"
    fi
    [[ -f "$DKP/libounce/switch2_rules" ]] || die "libounce did not install properly (missing $DKP/libounce/switch2_rules)"
fi

# ---------------------------------------------------------------------------------------------------------------
step 3 "Switch 2 graphics: drako3d, libuam2rt, and uam2"

if [[ "$HD_ONLY" -eq 1 ]]; then
    note "skipped (--hd-only)"
else
    have_drako() {
        local f
        for f in "${DRAKO3D_FILES[@]}"; do [[ -f "$DKP/$f" ]] || return 1; done
        return 0
    }

    if have_drako; then
        ok "$DRAKO3D_NAME (already installed)"
    else
        if [[ -n "$DEPS_DIR" ]]; then
            ZIP="$(clean_path "$DEPS_DIR")/$DRAKO3D_NAME"
        else
            ZIP="$BUILD/$DRAKO3D_NAME"
            note "downloading $DRAKO3D_NAME"
            get_pinned "$DEPS_RELEASE/$DRAKO3D_NAME" "$ZIP" "$DRAKO3D_SHA256" \
                || die "failed to download or verify $DRAKO3D_NAME"
        fi
        [[ -f "$ZIP" ]] || die "not found: $ZIP"
        [[ "$(sha256_of "$ZIP")" == "$DRAKO3D_SHA256" ]] || die "checksum mismatch for $ZIP"

        TMP="$BUILD/deps-drako3d"
        rm -rf "$TMP" && mkdir -p "$TMP"
        unzip -q "$ZIP" -d "$TMP"
        dkp_exec rsync -rlD --no-owner --no-group --no-times "$TMP/devkitPro/" "$DKP/" \
            || die "failed to copy $DRAKO3D_NAME into $DKP"
        rm -rf "$TMP"
        have_drako || die "$DRAKO3D_NAME did not install expected files"
        ok "$DRAKO3D_NAME installed into $DKP"
    fi

    UAM2_BIN="$DKP/tools/bin/uam2"
    if [[ -n "${WWHD_UAM2:-}" ]]; then
        [[ -x "$WWHD_UAM2" ]] || die "WWHD_UAM2=$WWHD_UAM2 is not executable"
        dkp_exec mkdir -p "$(dirname "$UAM2_BIN")"
        dkp_exec install -m 0755 "$WWHD_UAM2" "$UAM2_BIN"
        ok "uam2 (installed from WWHD_UAM2=$WWHD_UAM2)"
    elif [[ -x "$UAM2_BIN" ]]; then
        ok "uam2 (already installed)"
    else
        ZIP="$BUILD/$UAM2_LINUX_NAME"
        if curl -fsSL -o "$ZIP" "$DEPS_RELEASE/$UAM2_LINUX_NAME" 2>/dev/null && unzip -tq "$ZIP" >/dev/null 2>&1; then
            TMP="$BUILD/deps-uam2"
            rm -rf "$TMP" && mkdir -p "$TMP"
            unzip -q "$ZIP" -d "$TMP"
            FOUND_UAM2="$(find "$TMP" -name 'uam2' -type f | head -n 1)"
            [[ -n "$FOUND_UAM2" ]] || die "$UAM2_LINUX_NAME did not contain a uam2 binary"
            dkp_exec mkdir -p "$(dirname "$UAM2_BIN")"
            dkp_exec install -m 0755 "$FOUND_UAM2" "$UAM2_BIN"
            rm -rf "$TMP" "$ZIP"
            ok "$UAM2_LINUX_NAME installed into $DKP"
        else
            rm -f "$ZIP"
            build_native_uam2 "$UAM2_BIN"
            ok "uam2 built natively and installed into $DKP"
        fi
    fi
fi

# ---------------------------------------------------------------------------------------------------------------
step 4 "your game, and translating its code to C"

if [[ -n "$IMAGE" || -n "$WUA" ]]; then
    DST="$BUILD/sd-game"
    PART="${DST}.partial"
    if valid_game_folder "$DST"; then
        ok "already extracted: $DST"
    else
        rm -rf "$PART"
        if [[ -n "$IMAGE" ]]; then
            KEY="${IMAGE%.*}.key"
            [[ -f "$KEY" ]] || die "disc key not found: place it next to the image as $KEY"
            "$PY" -E -P "$ROOT/tools/wudextract.py" "$IMAGE" extract "$PART" || die "extracting disc image failed"
        else
            "$PY" -E -P "$ROOT/tools/wuaextract.py" "$WUA" extract "$PART" || die "extracting .wua failed"
        fi
        valid_game_folder "$PART" || die "extracted files are incomplete (missing code/cking.rpx, content, or meta/meta.xml)"
        rm -rf "$DST" && mv "$PART" "$DST"
    fi
    GAME_DIR="$DST"
fi

valid_game_folder "$GAME_DIR" || die "$GAME_DIR is not a valid extracted game folder"
note "$GAME_DIR"

"$PY" -E -P - "$ROOT" "$GAME_DIR" <<'PYEOF'
import os, sys
sys.dont_write_bytecode = True
root, game = sys.argv[1], sys.argv[2]
sys.path[:0] = [os.path.join(root, "tools", "installer"), os.path.join(root, "tools", "switch")]
import setup, game_files
try:
    build = setup.check_game_version(game)
except setup.SetupError as e:
    sys.exit("  " + str(e))
print(f"  OK: The Wind Waker HD ({build.name}), version 0")
problems = game_files.check(game, build.name)
if problems and any(problems):
    print(f"  WARNING: game files missing or damaged: {sum(len(p) for p in problems)}")
    for line in game_files.report(problems):
        print("    " + line)
PYEOF

if [[ "$HD_ONLY" -eq 1 ]]; then
    note "skipped (--hd-only)"
else
    GEN="$BUILD/gen"
    TABLE="$GEN/table.c"
    STAMP="$GEN/setup-game.txt"
    RPX="$GAME_DIR/code/cking.rpx"
    RPX_HASH="$(sha256_of "$RPX")"
    REDO=0
    [[ "$FRESH" -eq 1 || ! -f "$TABLE" ]] && REDO=1
    if [[ "$REDO" -eq 0 ]]; then
        NEWER="$(find "$ROOT/tools/recomp" -type f -newer "$TABLE" -print -quit 2>/dev/null || true)"
        if [[ -n "$NEWER" ]]; then
            REDO=1; note "translator changed ($(basename "$NEWER")): translating again"
        elif [[ -f "$STAMP" && "$(tr -d '[:space:]' < "$STAMP")" != "$RPX_HASH" ]]; then
            REDO=1; note "game binary changed: translating again"
        fi
    fi
    if [[ "$REDO" -eq 1 ]]; then
        note "translating cking.rpx to C (a minute or two)"
        rm -rf "$GEN"
        "$PY" -E -P "$ROOT/tools/recomp/recomp.py" "$RPX" "$GEN" || die "translating game code failed"
        printf '%s' "$RPX_HASH" > "$STAMP"
        ok "build/gen"
    else
        ok "build/gen is up to date"
    fi
fi

# ---------------------------------------------------------------------------------------------------------------
step 5 "building wwhd.nro"

NRO="$BUILD/switch2-dk/wwhd.nro"
if [[ "$HD_ONLY" -eq 1 ]]; then
    note "skipped (--hd-only)"
else
    export WWHD_PYTHON="$PY"
    ( cd "$ROOT" && bash tools/switch/build.sh --switch2 ) || die "CMake build failed"
    [[ -f "$NRO" ]] || die "build completed without producing $NRO"
    ok "$NRO"
fi

# ---------------------------------------------------------------------------------------------------------------
step 6 "laying out the SD card folder"

WWHD_SD="$BUILD/sd/switch/wwhd"
if [[ "$HD_ONLY" -eq 1 ]]; then
    note "skipped (--hd-only)"
else
    mkdir -p "$WWHD_SD/game"
    install -m 0644 "$NRO" "$WWHD_SD/wwhd.nro"
    for part in code content meta; do
        rsync -a "$GAME_DIR/$part/" "$WWHD_SD/game/$part/"
    done
    ok "$WWHD_SD"
fi

# ---------------------------------------------------------------------------------------------------------------
step 7 "HD textures (optional)"

HD_OUT="$WWHD_SD/hd2d/2x"
HD_WORK="$BUILD/hd"
HD_TOOLS="$BUILD/hdtools"
HD_MADE=0

make_hd_textures() {
    local avail_kb
    avail_kb="$(df -Pk "$BUILD" | awk 'NR==2 {print $4}')"
    if [[ "${avail_kb:-0}" -lt $((3 * 1024 * 1024)) ]]; then
        warn "HD textures skipped: ~3 GB free space required ($((avail_kb / 1024)) MB available)"
        return 1
    fi

    if ! "$PY" -c "import importlib.util, sys; sys.exit(0 if all(importlib.util.find_spec(m) for m in ('numpy','PIL')) else 1)" 2>/dev/null; then
        note "installing Python packages: numpy, pillow"
        pip_install "$PY" numpy pillow || { warn "HD textures skipped: could not install numpy/pillow"; return 1; }
    fi

    local re_dir="$HD_TOOLS/realesrgan"
    if [[ ! -x "$re_dir/realesrgan-ncnn-vulkan" ]]; then
        mkdir -p "$re_dir"
        note "downloading Real-ESRGAN (Linux Vulkan release v0.2.5.0)"
        local zip="$HD_TOOLS/realesrgan-linux.zip"
        get_pinned "$REALESRGAN_URL" "$zip" "$REALESRGAN_SHA256" \
            || { warn "HD textures skipped: Real-ESRGAN download failed"; return 1; }
        unzip -q -o "$zip" -d "$re_dir" && rm -f "$zip"
        chmod +x "$re_dir/realesrgan-ncnn-vulkan" 2>/dev/null || true
    fi
    [[ -x "$re_dir/realesrgan-ncnn-vulkan" ]] || { warn "HD textures skipped: realesrgan-ncnn-vulkan missing"; return 1; }

    local tc_dir="$HD_TOOLS/texconv"
    if [[ ! -x "$tc_dir/texconv" ]]; then
        if ! command -v wine >/dev/null 2>&1; then
            warn "HD textures skipped: DirectXTex texconv requires Wine on Linux (install wine and run ./setup.sh --hd-only)"
            return 1
        fi
        mkdir -p "$tc_dir"
        if [[ ! -f "$tc_dir/texconv.exe" ]]; then
            note "downloading DirectXTex texconv (run via Wine)"
            get_pinned "$TEXCONV_URL" "$tc_dir/texconv.exe" "$TEXCONV_SHA256" \
                || { warn "HD textures skipped: texconv download failed"; return 1; }
        fi
        printf '#!/usr/bin/env bash\nexport WINEDEBUG=-all\nexec wine "%s/texconv.exe" "$@"\n' "$tc_dir" > "$tc_dir/texconv"
        chmod +x "$tc_dir/texconv"
    fi

    local texdump="$HD_TOOLS/texdump/texdump"
    local src="$ROOT/tools/hdpack/wwhd/texdump.cpp"
    if [[ ! -x "$texdump" || "$src" -nt "$texdump" ]]; then
        note "compiling texdump"
        mkdir -p "$(dirname "$texdump")"
        local c="runtime/third_party/cemu"
        ( cd "$ROOT" && g++ -O2 -w -std=c++20 -DFMT_HEADER_ONLY -include "$c/cemu_shim.h" -I"$c" -I"$c/Cafe" \
            -Iruntime/src -Iruntime/third_party/fmt/include tools/hdpack/wwhd/texdump.cpp \
            "$c/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.cpp" "$c/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib_Coord.cpp" \
            -o "$texdump" ) || { warn "HD textures skipped: texdump compilation failed"; return 1; }
    fi

    note "testing Vulkan GPU devices..."
    local trial_json
    trial_json="$("$PY" -E -P "$ROOT/tools/hdpack/hdpack.py" trial --tools "$HD_TOOLS" --work "$HD_WORK" 2>/dev/null \
        | grep '^{' | tail -n 1 || true)"
    [[ -n "$trial_json" ]] || { warn "HD textures skipped: Vulkan trial produced no output"; return 1; }

    local trial_ok gpu device seconds est
    trial_ok="$(printf '%s' "$trial_json" | "$PY" -c "import json,sys; print(json.load(sys.stdin).get('ok', False))")"
    if [[ "$trial_ok" != "True" ]]; then
        warn "HD textures skipped: no working Vulkan GPU found (check mesa-vulkan-drivers / GPU drivers)"
        return 1
    fi

    gpu="$(printf '%s' "$trial_json" | "$PY" -c "import json,sys; print(json.load(sys.stdin).get('gpu',''))")"
    device="$(printf '%s' "$trial_json" | "$PY" -c "import json,sys; print(json.load(sys.stdin).get('device',''))")"
    seconds="$(printf '%s' "$trial_json" | "$PY" -c "import json,sys; print(json.load(sys.stdin).get('seconds',''))")"
    est="$(printf '%s' "$trial_json" | "$PY" -c "import json,sys; print(json.load(sys.stdin).get('estimate_min',''))")"
    ok "using $device (trial run ${seconds}s, estimated ~${est} min)"

    local proceed=0
    [[ -n "$HD" ]] && proceed=1
    [[ "$proceed" -eq 0 ]] && ask_yes_no "Generate 2x HD 2D textures now?" && proceed=1
    [[ "$proceed" -eq 1 ]] || { note "skipped. Run './setup.sh --hd-only' later to generate them."; return 1; }

    local hd_args=(build --game "$GAME_DIR/content" --tools "$HD_TOOLS" --work "$HD_WORK" --out "$HD_OUT")
    [[ -n "$gpu" ]] && hd_args+=(--gpu "$gpu")
    [[ "$REBUILD_HD" -eq 1 ]] && hd_args+=(--rebuild)

    "$PY" -E -P "$ROOT/tools/hdpack/hdpack.py" "${hd_args[@]}" \
        || { warn "HD textures interrupted. Re-run './setup.sh --hd-only' to resume."; return 1; }
    ok "$HD_OUT"

    local work_kb
    work_kb="$(du -sk "$HD_WORK" 2>/dev/null | awk '{print $1}')"
    if [[ -n "${work_kb:-}" && -z "$HD" ]] && ask_no_yes "Delete temporary HD work folder $HD_WORK ($((work_kb / 1024)) MB)?"; then
        rm -rf "$HD_WORK"
        ok "work folder deleted"
    fi
    return 0
}

if [[ "$NO_HD" -eq 1 ]]; then
    note "skipped (--no-hd)"
elif [[ -f "$HD_OUT/pack.json" && -z "$HD" && "$REBUILD_HD" -eq 0 ]]; then
    ok "already generated: $HD_OUT"
    HD_MADE=1
else
    make_hd_textures && HD_MADE=1 || true
fi

# ---------------------------------------------------------------------------------------------------------------
say ""
printf '\033[32mDone.\033[0m\n'
say "  Copy the contents of $BUILD/sd to the root of your Switch 2 SD card:"
say "    sdmc:/switch/wwhd/wwhd.nro"
say "    sdmc:/switch/wwhd/game/"
[[ "$HD_MADE" -eq 1 ]] && say "    sdmc:/switch/wwhd/hd2d/2x/"
say "  Launch hbmenu via full-RAM title takeover (hold override key while launching a game) and select Wind Waker HD."
