#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
GAME_DIR="$ROOT_DIR/build_macos/game"
MAP="${1:-sp_a1_intro5}"
MSAA="${2:-}"

pkill -9 portal2_osx 2>/dev/null || true
sleep 0.5
rm -rf "$GAME_DIR/portal2/console.log" "$ROOT_DIR/build_macos/p2run.log"

cd "$GAME_DIR"
COMMON_ARGS=(+sv_cheats 1 +cl_showfps 2 +mat_vsync 0 +fps_max 0)
if [ -n "$MSAA" ]; then
  COMMON_ARGS+=(-mat_antialias "$MSAA" +mat_antialias "$MSAA")
fi
if [ "$MAP" = "menu" ]; then
  EXTRA_ARGS=("${COMMON_ARGS[@]}")
  echo "Starting Portal 2 Full-Res (2560x1600) Main Menu${MSAA:+ (MSAA: ${MSAA}x)}"
else
  EXTRA_ARGS=("${COMMON_ARGS[@]}" +map "$MAP")
  echo "Starting Portal 2 Full-Res (2560x1600) on map: $MAP${MSAA:+ (MSAA: ${MSAA}x)}"
fi
echo "FPS counter enabled (cl_showfps 2, vsync off, uncapped)"
PORTAL2_NO_ALERTS=1 ./portal2_osx \
  -game portal2 \
  -fullscreen -w 2560 -h 1600 \
  -novid -condebug -glmdisablemtgl \
  "${EXTRA_ARGS[@]}" > "$ROOT_DIR/build_macos/p2run.log" 2>&1
EXIT_CODE=$?
echo "Portal 2 exited with code $EXIT_CODE"
if [ "$EXIT_CODE" -ne 0 ]; then
  echo "--- Last 20 lines of build_macos/p2run.log ---"
  tail -n 20 "$ROOT_DIR/build_macos/p2run.log"
fi
