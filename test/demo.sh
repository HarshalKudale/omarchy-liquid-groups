#!/bin/bash
# A session to play with, fullscreen on workspace 9 of the second monitor if
# there is one (or LIQUID_MONITOR), with Omarchy's shell and the plugin
# installed in a home of its own. Your own session and home stay as they are.
# Close that window to end it.
cd "$(dirname "$(readlink -f "$0")")/.."
export LIQUID_DEMO=1 LIQUID_LOG=$PWD/build/nested-demo.log HEADLESS=
LIVE=(env "HYPRLAND_INSTANCE_SIGNATURE=$HYPRLAND_INSTANCE_SIGNATURE" "XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR" hyprctl)
SHOW=${LIQUID_MONITOR:-$(hyprctl monitors -j | jq -r 'sort_by(.id)|(map(select(.focused|not))+.)[0].name')}
hyprctl eval 'hl.window_rule({ name = "liquid-nested", match = { class = "aquamarine", workspace = "name:9" }, no_initial_focus = true })' >/dev/null
. test/isolated.sh
. test/lib.sh
PID=$(H instances -j | jq --arg s "$SIG" '.[]|select(.instance==$s)|.pid')
for _ in $(seq 50); do
  ADDR=$("${LIVE[@]}" clients -j | jq -r --argjson p "$PID" '.[]|select(.pid==$p)|.address')
  [[ -n $ADDR ]] && break
  sleep 0.1
done
"${LIVE[@]}" dispatch "hl.dsp.window.move({ workspace = \"9\", follow = false, window = \"address:$ADDR\" })" >/dev/null
"${LIVE[@]}" dispatch "hl.dsp.workspace.move({ workspace = \"9\", monitor = \"$SHOW\" })" >/dev/null
"${LIVE[@]}" dispatch 'hl.dsp.focus({ workspace = "9" })' >/dev/null
"${LIVE[@]}" dispatch "hl.dsp.window.fullscreen({ mode = \"fullscreen\", action = \"set\", window = \"address:$ADDR\" })" >/dev/null
for _ in $(seq 100); do omarchy-shell shell ping >/dev/null 2>&1 && break; sleep 0.1; done
omarchy-plugin-add "$T/repo" --yes --enable >/dev/null 2>&1
for _ in $(seq 600); do [[ $(H liquid 2>/dev/null) == *build* ]] && break; sleep 0.1; done
H dismissnotify >/dev/null
put() { E "hl.dispatch(hl.dsp.window.resize({x=$4,y=$5,relative=false,window=\"class:$1\"})) hl.dispatch(hl.dsp.window.move({x=$2,y=$3,relative=false,window=\"class:$1\"}))" >/dev/null; }
win "foot -a foot" 0.4; win "foot -a btop btop" 0.4; win "foot -a nvim nvim" 0.6
put foot 80 140 820 560; put btop 1180 180 560 420; put nvim 1240 700 480 280
# Tidies up once that window is closed.
(while kill -0 "$PID" 2>/dev/null; do sleep 5; done; rm -rf "$T" "$LIQUID_RUN") >/dev/null 2>&1 &
echo "$SIG $PID"
