#!/bin/bash
# Starts a nested session and prints its instance signature.
#   test/start.sh [headless]    headless: also gives it an output of its own
# With LIQUID_HOME it is cut off from the real one: a home, a runtime folder and
# buses of its own, and Omarchy's own shell in it.
set -euo pipefail
export LIQUID_ROOT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
export LIQUID_WALLPAPER=${LIQUID_WALLPAPER:-$(readlink -f ~/.local/state/omarchy/current/background)}
LOG=${LIQUID_LOG:-$LIQUID_ROOT/build/nested.log}
export HYPRLAND_NO_SD_VARS=1 HYPRLAND_NO_SD_NOTIFY=1 HYPRLAND_NO_SD_TARGET=1
# Out of sight and out of reach of the real pointer, and at one size: tiled, the
# sessions would resize each other, which moves the test output. A reload drops the
# rule, so it is set each time.
hyprctl eval 'hl.window_rule({ name = "liquid-nested", match = { class = "aquamarine" }, workspace = "special:liquid-tests silent", no_initial_focus = true, float = true, size = "1100 700" })' >/dev/null
run=(setsid)
if [[ -n ${LIQUID_HOME:-} ]]; then
  export WAYLAND_DISPLAY=$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY HOME=$LIQUID_HOME XDG_RUNTIME_DIR=$LIQUID_RUN
  export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$LIQUID_RUN/none
  unset XDG_STATE_HOME XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME OMARCHY_SESSION_ID DISPLAY
  run+=(dbus-run-session --)
else
  export XDG_STATE_HOME=$(mktemp -d "${TMPDIR:-/tmp}/liquid-state.XXXX")
  mkdir -p "$XDG_STATE_HOME/omarchy/workspace-layouts"
  echo 'o.workspace_mode({ default = "floating" })' >"$XDG_STATE_HOME/omarchy/workspace-layouts/default.lua"
  export LIQUID_SHELL=$XDG_STATE_HOME/shell
  mkdir -p "$LIQUID_SHELL"
  cp "$LIQUID_ROOT/test/wallpaper.qml" "$LIQUID_SHELL/shell.qml"
fi
before=$(hyprctl instances -j 2>/dev/null | jq -c 'map(.instance)' 2>/dev/null || true)
before=${before:-[]}
env -u HYPRLAND_INSTANCE_SIGNATURE "${run[@]}" Hyprland --config "$LIQUID_ROOT/test/nested.lua" >"$LOG" 2>&1 &
pid=$!
for _ in $(seq 100); do
  sleep 0.1
  sig=$(hyprctl instances -j | jq -r --argjson pid "$pid" --argjson old "$before" --arg own "${LIQUID_HOME:-}" \
    '[.[]? | select(if $own == "" then .pid == $pid else (.instance | IN($old[]) | not) end) | .instance][0] // empty' 2>/dev/null || true)
  [[ -n $sig ]] && hyprctl -i "$sig" version >/dev/null 2>&1 && break
done
[[ -n ${sig:-} ]] || { echo "nested Hyprland did not start, see $LOG" >&2; exit 1; }
if [[ ${1:-} == headless ]]; then
  hyprctl -i "$sig" output create headless TEST >/dev/null
fi
echo "$sig"
