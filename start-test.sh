#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
GAME_DIR="$ROOT_DIR/build_macos/game"

MAPS=(
  "menu|Main Menu"
  "sp_a1_intro1|Ch.1 - Wake up in Relaxation Vault (Container Ride)"
  "sp_a1_intro2|Ch.1 - Portal Carousel (first chamber: cube & floor button)"
  "sp_a1_intro3|Ch.1 - First Portal Gun (blue)"
  "sp_a1_intro4|Ch.1 - Smooth Jazz (cube & button)"
  "sp_a1_intro5|Ch.1 - Cube Momentum (on-demand droppers)"
  "sp_a1_intro6|Ch.1 - Future Starter (momentum fling)"
  "sp_a1_intro7|Ch.1 - Secret Panel (escape behind the wall with Wheatley)"
  "sp_a1_wakeup|Ch.1 - Wheatley Off the Rail & GLaDOS Wakeup"
  "sp_a2_intro|Ch.1 - Incinerator (Dual Portal Gun)"
  "sp_a2_laser_intro|Ch.2 - First Laser (Thermal Discouragement Beam)"
  "sp_a2_catapult_intro|Ch.2 - Aerial Faith Plate (catapult intro)"
  "sp_a2_trust_fling|Ch.2 - Trust Fling"
  "sp_a2_bridge_intro|Ch.3 - Hard Light Bridge Intro"
  "sp_a2_turret_intro|Ch.3 - Turret Intro"
  "sp_a2_bts1|Ch.5 - The Escape (Turret Factory)"
  "sp_a3_00|Ch.6 - The Fall (Old Aperture)"
  "sp_a3_jump_intro|Ch.6 - Repulsion Gel (Blue Gel)"
  "sp_a3_speed_ramp|Ch.7 - Propulsion Gel (Orange Gel)"
  "sp_a4_intro|Ch.8 - Wheatley's Test Chambers"
  "sp_a4_finale1|Ch.9 - The Part Where He Kills You"
  "sp_a4_finale4|Ch.9 - Final Boss (Wheatley)"
)

FULLRES=0
MAP=""

if [ $# -ge 1 ]; then
  MAP="$1"
  if [ "${2:-}" = "--fullres" ]; then
    FULLRES=1
  fi
else
  echo "============================================================"
  echo "  Portal 2 (macOS ARM64) - Select a Level"
  echo "============================================================"
  for i in "${!MAPS[@]}"; do
    IFS='|' read -r code label <<< "${MAPS[$i]}"
    printf "  %2d) %-58s [%s]\n" "$((i+1))" "$label" "$code"
  done
  echo "============================================================"
  read -r -p "Pick a number (1-${#MAPS[@]}) or type a map name [default: 1 = Main Menu]: " CHOICE
  CHOICE="${CHOICE:-1}"
  if [[ "$CHOICE" =~ ^[0-9]+$ ]] && [ "$CHOICE" -ge 1 ] && [ "$CHOICE" -le "${#MAPS[@]}" ]; then
    IFS='|' read -r MAP _ <<< "${MAPS[$((CHOICE-1))]}"
  else
    MAP="$CHOICE"
  fi
  read -r -p "Full-res 2560x1600 fullscreen? (y/N): " FR
  if [[ "$FR" =~ ^[Yy]$ ]]; then
    FULLRES=1
  fi
fi

pkill -9 portal2_osx 2>/dev/null || true
sleep 0.5
rm -rf "$GAME_DIR/portal2/screenshots" "$GAME_DIR/portal2/console.log" "$ROOT_DIR/build_macos/p2run.log"

cd "$GAME_DIR"
if [ "$FULLRES" -eq 1 ]; then
  VIDEO_ARGS=(-fullscreen -w 2560 -h 1600)
  COMMON_ARGS=(+sv_cheats 1 +cl_showfps 2 +mat_vsync 0 +fps_max 0)
else
  VIDEO_ARGS=(-windowed -w 1280 -h 720)
  COMMON_ARGS=(+sv_cheats 1 +cl_showfps 2)
fi

if [ "$MAP" = "menu" ]; then
  EXTRA_ARGS=("${COMMON_ARGS[@]}")
  echo "Starting Portal 2 Main Menu"
else
  EXTRA_ARGS=("${COMMON_ARGS[@]}" +map "$MAP")
  echo "Starting Portal 2 on map: $MAP"
  echo "Controls: WASD/Space/E/ESC | P=teleport | V=noclip | G=portalgun"
fi
echo "Full logs: build_macos/p2run.log & build_macos/game/portal2/console.log"
PORTAL2_NO_ALERTS=1 ./portal2_osx \
  -game portal2 \
  "${VIDEO_ARGS[@]}" \
  -novid -condebug -glmdisablemtgl \
  "${EXTRA_ARGS[@]}" > "$ROOT_DIR/build_macos/p2run.log" 2>&1
EXIT_CODE=$?
echo "Portal 2 exited with code $EXIT_CODE"
if [ "$EXIT_CODE" -ne 0 ]; then
  echo "--- Last 20 lines of build_macos/p2run.log ---"
  tail -n 20 "$ROOT_DIR/build_macos/p2run.log"
fi
