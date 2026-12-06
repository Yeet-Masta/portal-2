#!/usr/bin/env bash
# Link a retail Portal 2 install (Steam) into build_linux/game so our
# 64-bit build can run with the real game content.
#
#   ./build_support/link_retail_linux.sh
#   ./build_support/link_retail_linux.sh --retail "/mnt/games/SteamLibrary/steamapps/common/Portal 2"
#
# Directories become symlinks (equivalent to Windows junctions). Files inside
# portal2/ become hard links (same filesystem) or are copied. The retail bin/
# folders are NEVER linked: they hold the 32-bit retail binaries and would
# replace ours. cfg/ is copied (the game writes config.cfg there) and SAVE/ is
# skipped, so nothing is written into the Steam install.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RETAIL="$HOME/.steam/debian-installation/steamapps/common/Portal 2"
GAME="$SCRIPT_DIR/../build_linux/game"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --retail|-r)
            RETAIL="$2"
            shift 2
            ;;
        --game|-g)
            GAME="$2"
            shift 2
            ;;
        -h|--help)
            echo "Usage: $0 [--retail <path>] [--game <path>]"
            exit 0
            ;;
        *)
            echo "Error: Unknown argument '$1'" >&2
            exit 1
            ;;
    esac
done

# Resolve target game path
mkdir -p "$GAME"
GAME="$(cd "$GAME" && pwd)"

if [[ ! -f "$RETAIL/portal2/pak01_dir.vpk" ]]; then
    echo "Error: No Portal 2 install at '$RETAIL'. Pass --retail \"<path to .../steamapps/common/Portal 2>\"." >&2
    exit 1
fi

if [[ ! -f "$GAME/portal2_linux" ]]; then
    echo "Error: '$GAME/portal2_linux' not found. Build first: python3 build.py all" >&2
    exit 1
fi

SKIP=("bin" "portal2" "sdk_tools" "_CommonRedist")
COPY_DIRS=("cfg")
SKIP_IN_GAME=("bin" "SAVE" "console.log")

contains() {
    local needle="$1"; shift
    for item in "$@"; do
        [[ "$item" == "$needle" ]] && return 0
    done
    return 1
}

link_dir() {
    local src="$1"
    local dst="$2"
    [[ -e "$dst" || -L "$dst" ]] && return 0
    ln -s "$src" "$dst"
    echo "  symlink   $dst"
}

# Top-level content folders: portal2_dlc1, portal2_dlc2, update, platform, ...
shopt -s nullglob
for d in "$RETAIL"/*; do
    [[ -d "$d" ]] || continue
    name="$(basename "$d")"
    if contains "$name" "${SKIP[@]}"; then continue; fi
    link_dir "$d" "$GAME/$name"
done

# portal2/ itself is ours (it holds our portal2/bin); link its contents in.
GP="$GAME/portal2"
mkdir -p "$GP"

for e in "$RETAIL/portal2"/*; do
    name="$(basename "$e")"
    if contains "$name" "${SKIP_IN_GAME[@]}"; then continue; fi
    dst="$GP/$name"
    [[ -e "$dst" || -L "$dst" ]] && continue

    if [[ -d "$e" ]]; then
        if contains "$name" "${COPY_DIRS[@]}"; then
            cp -r "$e" "$dst"
            echo "  copied    $dst"
        else
            link_dir "$e" "$dst"
        fi
    else
        if ln "$e" "$dst" 2>/dev/null; then
            echo "  hardlink  $dst"
        else
            cp "$e" "$dst"
            echo "  copied    $dst"
        fi
    fi
done
# The retail bin/ is never linked (32-bit binaries), but it also holds the
# hardware config data the material system reads as ../bin/dxsupport*.cfg
# (per-GPU defaults, including the default resolution). Without it the first
# fullscreen launch falls back to 640x480. Copy just those data files.
for f in "$RETAIL"/bin/dxsupport*.cfg; do
    dst="$GAME/bin/$(basename "$f")"
    [[ -e "$dst" ]] && continue
    cp "$f" "$dst"
    echo "  copied    $dst"
done
shopt -u nullglob

echo ""
echo "Done. Run:"
echo "  cd \"$GAME\""
echo "  ./portal2_linux -game portal2 -novid -windowed -w 1280 -h 720 -condebug +map sp_a1_intro1"
