# Source to get a session cut off from the real one, with a home, Omarchy's shell
# and a clone of this repository ($T/repo) of its own. Leaves SIG, and an
# environment in which every command means that session.
REAL_HOME=$HOME REAL_RUN=$XDG_RUNTIME_DIR
T=$(mktemp -d "${TMPDIR:-/tmp}/liquid-install.XXXX")
export LIQUID_HOME=$T/home LIQUID_RUN=$(mktemp -d "$XDG_RUNTIME_DIR/lgXXXX")
C=$LIQUID_HOME/.config ST=$LIQUID_HOME/.local/state/omarchy
mkdir -p "$C"/{hypr,omarchy} "$ST"/{workspace-layouts,liquid-groups} "$T/bin" "$T/repo"
cp -rL ~/.local/state/omarchy/current "$ST/"
cp /usr/share/omarchy/config/omarchy/shell.json "$C/omarchy/"
echo 'o.workspace_mode({ default = "floating" })' >"$ST/workspace-layouts/default.lua"
echo '-- mine' >"$C/hypr/hyprland.lua"
# Containers belong to the real home.
printf '#!/bin/bash\nHOME=%q XDG_RUNTIME_DIR=%q exec /usr/bin/distrobox "$@"\n' "$REAL_HOME" "$REAL_RUN" >"$T/bin/distrobox"
chmod +x "$T/bin/distrobox"; export PATH=$T/bin:$PATH

[[ -n ${LIQUID_BUILDER:-} ]] && echo "$LIQUID_BUILDER" >"$ST/liquid-groups/builder"
unset LIQUID_BUILDER
# What a clone of the published repository holds.
git ls-files -co --exclude-standard | tar -cT - | tar -xC "$T/repo"
git -C "$T/repo" init -q && git -C "$T/repo" add -A && git -C "$T/repo" -c user.name=t -c user.email=t@t commit -qm test

SIG=$(test/start.sh ${HEADLESS-headless}) || { rm -rf "$T" "$LIQUID_RUN"; echo "no session"; exit 1; }
export HOME=$LIQUID_HOME XDG_RUNTIME_DIR=$LIQUID_RUN HYPRLAND_INSTANCE_SIGNATURE=$SIG
unset XDG_STATE_HOME XDG_CONFIG_HOME XDG_CACHE_HOME XDG_DATA_HOME
for _ in $(seq 50); do [[ -n $(ls "$LIQUID_RUN"/wayland-* 2>/dev/null) ]] && break; sleep 0.1; done
export WAYLAND_DISPLAY=$(basename "$(ls "$LIQUID_RUN"/wayland-*[0-9] | head -1)")
