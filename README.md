# Liquid Groups

An [Omarchy](https://omarchy.org) plugin that lets floating windows fuse into
groups. Hold `Super + Shift`, drag one window up to another and a neck of glass
grows between them;
let go and they are one: a group that moves, maximizes and minimizes as a
single window, under one titlebar.

It adds to floating rather than being a layout of its own, so it works on every
workspace. Floating windows group above a tiling or scrolling layout too. Tiled
windows stay with the layout; float one (`Super + T`) to group it.

## Install

    omarchy plugin add https://github.com/HarshalKudale/omarchy-liquid-groups.git

It asks to be enabled and where on the bar to go. The first time it compiles its
compositor part, which takes some seconds, and again after a Hyprland update. No
config file of Hyprland's is touched.

If you have distroboxes it asks in which one to compile, or whether to use the
system's own compiler (`base-devel`, which Omarchy comes with).

    omarchy plugin update liquid-groups
    omarchy plugin remove liquid-groups

## Use

The droplet on the bar opens the switch and the list of groups: click one to go
to it or bring it back, or minimize, split or close it there. A right click on
the droplet turns groups on and off. Off takes the plugin out of Hyprland
altogether: groups become single windows where they stand.

| | |
|---|---|
| `Super + Shift` + drag a floating window to another | Join them |
| `Super + Shift` + drag a window in a group | Pull it out |
| `Super` + drag, or drag the titlebar | Move the group |
| Drag the gap between two windows | Resize them |
| `Super + Alt + arrows` | Join in that direction |
| `Super + Alt + G` | Take the window out |
| `Super + J` | Turn the split |
| `Super + W` | Close one window; the × of the titlebar closes them all |
| `Super + M`, `Super + Alt + M` | Minimize, restore the last group |

Where a window lands is up to the pointer, not to the size of the window. A
bright line shows the edge it will go to:

- at a column (or a row, from the side): along that one;
- at the gap between two: along those two;
- at either end of the group: along all of it.

A group never moves to make room. What you add takes the space there is next to
it; where there is hardly any, it gets a quarter of the screen from the group.

A window that leaves keeps its size, and so do the ones that stay: the group gets
smaller by it. Where it shared a column, its room goes back to that column.

A line in the accent color, and the long dot in the titlebar, mark the window with the
focus. Move the pointer to another, or use `Super + arrows`.

Tiled windows keep what Omarchy has on these keys, and keys you have changed
yourself stay yours.

## Safety

The compositor part runs inside Hyprland, where a bug can end the session. So:

- it only loads into the exact Hyprland it was compiled for;
- a new build first runs in a separate, hidden Hyprland, and is dropped if that
  one does not survive it;
- if Hyprland ends within half a minute of loading it, it stays off at the next
  login until you turn it on again.

To turn it off from a console: `~/.config/omarchy/plugins/liquid-groups/bin/liquid-groups off`

## Limits

- A group floats; it cannot take a tile of a tiling or scrolling layout.
- Turning it off, or updating it, splits the groups there are.
- At most 16 windows to a group.

## Work on it

    ./build.sh && ./build.sh testkit    # LIQUID_BUILDER=<distrobox> for one
    test/run.sh                         # drags and actions in nested sessions
    test/install.sh                     # add, toggle, crash, remove, for real
    test/demo.sh                        # a session to play with

`src/` is the compositor part, `hypr/liquid.lua` its keys and colors,
`bin/liquid-groups` builds and loads it, and the QML is the service and the bar.
