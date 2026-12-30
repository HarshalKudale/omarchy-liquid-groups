#!/bin/bash
# Installs, toggles and removes it the way anyone would, with Omarchy's own
# commands and shell, in a session cut off from the real one.
#   LIQUID_BUILDER=<distrobox> test/install.sh
cd "$(dirname "$(readlink -f "$0")")/.."
export LIQUID_LOG=$PWD/build/nested-install.log
. test/isolated.sh
. test/lib.sh
trap 'H dispatch "hl.dsp.exit()" >/dev/null; sleep 0.5; [[ -n ${KEEP:-} ]] || rm -rf "$T" "$LIQUID_RUN"' EXIT

ok() { # name, command, seconds to wait for it
  local i
  for ((i = 0; i < ${3:-3} * 10; i++)); do
    if eval "$2" >/dev/null 2>&1; then echo "ok   install: $1"; return; fi
    sleep 0.1
  done
  echo "FAIL install: $1"; FAILED=1
}
IN="[[ -n \$(H liquid | jq -r '.build // empty') ]]"
KEYS="H binds -j | jq -e 'any(.[]; .description==\"Minimize window or group\")'"
STOCK="H binds -j | jq -e 'any(.[]; .description==\"Minimize window to the dock\") and all(.[]; .description!=\"Minimize window or group\")'"
MINE="H binds -j | jq -e '[.[]|select(.modmask==72 and .key==\"M\")|.description]==[\"Mine\"]'"
CLEAN="[[ -z \$(H configerrors | tr -d '[:space:]') ]]"
LG=$C/omarchy/plugins/liquid-groups/bin/liquid-groups
S=$ST/liquid-groups

ok "Omarchy's shell is up" "omarchy-shell shell ping" 15
[[ -z ${FAILED:-} ]] || { tail -5 "$HOME/shell.log"; exit 1; }
ok "omarchy plugin add" "omarchy-plugin-add '$T/repo' --yes --enable" 1
ok "it builds itself and loads" "$IN" 90
ok "the trial leaves nothing behind" "[[ \$(ls '$LIQUID_RUN/hypr') == '$SIG' ]]"
ok "its keys are set" "$KEYS"
ok "a key of one's own stays" "$MINE"
ok "no config errors" "$CLEAN"
ok "no file of Hyprland's changed" "[[ \$(cat $C/hypr/hyprland.lua) == '-- mine' ]]"
ok "it is on the bar" "jq -e '[.bar|..|strings]|index(\"liquid-groups\")' $C/omarchy/shell.json"
H reload >/dev/null; sleep 0.5
ok "a config reload keeps it" "$IN && $KEYS && $MINE"

win "foot -a one" 0; win "foot -a two" 0
ok "two windows" "H clients -j | jq -e 'length==2'"
E 'for _, w in ipairs(hl.get_windows()) do hl.dispatch(hl.dsp.window.move({ workspace = "2", window = "address:" .. w.address })) end' >/dev/null
E 'hl.dispatch(hl.dsp.focus({workspace="2"})) hl.dispatch(hl.dsp.window.resize({x=500,y=400,relative=false,window="class:one"})) hl.dispatch(hl.dsp.window.resize({x=500,y=400,relative=false,window="class:two"}))' >/dev/null
sleep 0.4
E 'local m = hl.get_active_monitor(); hl.dispatch(hl.dsp.window.move({x=m.x+100,y=m.y+200,relative=false,window="class:one"})) hl.dispatch(hl.dsp.window.move({x=m.x+800,y=m.y+200,relative=false,window="class:two"})) hl.dispatch(hl.dsp.focus({window="class:two"}))' >/dev/null
sleep 0.4
E 'hl.plugin.liquid.merge("l")' >/dev/null
ok "they group" "H liquid | jq -e '.groups[0].windows|length==2'"
"$LG" off >/dev/null
ok "off takes it out" "! $IN"
ok "with the windows left alone" "H clients -j | jq -e 'length==2 and all(.[]; .floating)'"
ok "and Omarchy's keys back" "$STOCK && $MINE"
H reload >/dev/null; sleep 0.5
ok "a reload leaves it off" "! $IN && $STOCK"
"$LG" on >/dev/null
ok "on brings it back, without building" "$IN && $KEYS"

# The compositor's end as the marker left by a dead session tells it.
"$LG" off >/dev/null; rm "$S/off"; echo another-session >"$S/loading"
ok "after a crash it stays off" "[[ \$('$LG' start | jq -r .state) == crashed ]] && ! $IN"
ok "also the next time" "[[ \$('$LG' start | jq -r .state) == crashed ]]" 1
ok "until turned on" "[[ \$('$LG' on | tail -1 | jq -r .state) == on ]] && $IN"

# An update that would bring Hyprland down, and one that does not compile.
SRC=$C/omarchy/plugins/liquid-groups/src/main.cpp; cp "$SRC" "$T/good.cpp"
BEFORE=$(H liquid | jq -r .build)
sed -i 's/^    PHANDLE = handle;/    PHANDLE = handle; __builtin_trap();/' "$SRC"
ok "a build that crashes is caught in its trial" "[[ \$('$LG' start | tail -1 | jq -r .state) == failed ]]" 1
ok "and never reaches the session" "H version && [[ \$(H liquid | jq -r .build) == $BEFORE ]]"
echo 'nonsense' >>"$SRC"
ok "one that does not compile neither" "[[ \$('$LG' start | tail -1 | jq -r .state) == failed ]] && [[ \$(H liquid | jq -r .build) == $BEFORE ]]" 1
cp "$T/good.cpp" "$SRC"

# A new version, as omarchy plugin update brings it.
echo '// newer' >>"$T/repo/src/main.cpp"
git -C "$T/repo" -c user.name=t -c user.email=t@t commit -qam newer
ok "omarchy plugin update" "omarchy-plugin-update liquid-groups --yes" 1
ok "builds and swaps in the new one" "$IN && [[ \$(H liquid | jq -r .build) != $BEFORE ]]" 30
sleep 4
ok "which stays, with its keys" "$IN && $KEYS && $CLEAN"

ok "omarchy plugin remove" "omarchy-plugin-remove liquid-groups --yes" 1
ok "takes it out of Hyprland" "! $IN" 8
ok "and leaves things as they were" "$STOCK && $MINE && $CLEAN && H version"
ok "with the windows" "H clients -j | jq -e 'length==2'"
grep -iE "liquid" "$HOME/shell.log" | grep -iE "warn|error" | sort | uniq -c | head
exit ${FAILED:-0}
