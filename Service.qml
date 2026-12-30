import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Io

// Puts the compositor part in and out of Hyprland and knows the groups. There is
// one of these for all bars.
Item {
  id: root
  visible: false

  readonly property string dir: decodeURIComponent(String(Qt.resolvedUrl(".")).replace(/^file:\/\//, "")).replace(/\/$/, "")
  readonly property string script: dir + "/bin/liquid-groups"
  readonly property string stateDir: (Quickshell.env("XDG_STATE_HOME") || Quickshell.env("HOME") + "/.local/state") + "/omarchy/liquid-groups"

  // starting, stopping, building, testing; on, off, builder, restart, crashed, failed
  property string phase: "starting"
  property string detail: ""
  property var boxes: []
  readonly property bool busy: control.running
  readonly property bool on: phase === "on"
  // What the switch shows: where things are heading.
  readonly property bool wanted: ["starting", "building", "testing", "on", "builder"].indexOf(phase) !== -1
  property bool frames: true

  // { id, minimized, workspace, active, w, h, panes: [{ address, x, y, w, h }] }
  property var groups: []

  function run(args, now) {
    if (control.running) return
    root.phase = now
    root.detail = ""
    control.command = ["bash", root.script].concat(args)
    control.running = true
  }
  function setOn(on) { run([on ? "on" : "off"], on ? "starting" : "stopping") }
  function useBuilder(name) { run(["builder", name, "start"], "starting") }
  function setFrames(on) {
    root.frames = on
    Quickshell.execDetached(["bash", root.script, "frames", on ? "on" : "off"])
  }

  // Actions on a group, by its number.
  function act(name, id) {
    if (["show", "minimize", "restore", "ungroup", "close"].indexOf(name) === -1) return
    Hyprland.dispatch("function() if o.liquid then o.liquid." + name + "(" + Math.floor(Number(id)) + ") end end")
  }

  function parse(text) {
    var all
    try { all = JSON.parse(text).groups } catch (e) { all = [] }
    var out = all.map(function(g) {
      var top = Math.min.apply(null, g.windows.map(function(w) { return w.pane[1] }))
      return {
        id: g.id, minimized: g.minimized > 0, workspace: g.workspace, active: g.active, w: g.box[2], h: g.box[1] + g.box[3] - top,
        panes: g.windows.map(function(w) {
          return { address: w.address, x: w.pane[0] - g.box[0], y: w.pane[1] - top, w: w.pane[2], h: w.pane[3] }
        })
      }
    })
    if (JSON.stringify(out) !== JSON.stringify(root.groups)) root.groups = out
  }
  function refresh() { soon.restart() }

  Process {
    id: control
    stdout: SplitParser {
      onRead: function(line) {
        try {
          var said = JSON.parse(line)
          root.phase = said.state
          root.detail = said.detail
          root.boxes = said.boxes
        } catch (e) { console.warn("liquid-groups: " + line) }
      }
    }
    onExited: {
      if (["starting", "stopping", "building", "testing"].indexOf(root.phase) !== -1) root.phase = "failed"
      root.refresh()
    }
  }

  Process {
    id: reader
    command: ["hyprctl", "liquid"]
    stdout: StdioCollector { onStreamFinished: root.parse(text) }
  }
  Timer {
    id: soon
    interval: 40
    onTriggered: { if (reader.running) restart(); else reader.running = true }
  }

  FileView {
    path: root.stateDir + "/frames-off"
    printErrors: false
    onLoaded: root.frames = false
  }

  Component.onCompleted: run(["start"], "starting")

  // A reload of the config drops the keys and colors.
  Connections {
    target: Hyprland
    function onRawEvent(event) {
      var name = String(event.name)
      if (name === "liquidgroups") root.refresh()
      else if (name === "configreloaded" && root.on) Quickshell.execDetached(["bash", root.script, "apply"])
    }
  }

  // Gone for good, and not just a restart of the shell? Then out of Hyprland too.
  // By then the plugin's files may be gone, so this stands by itself.
  Component.onDestruction: Quickshell.execDetached(["bash", "-c", '
    sleep 3
    [[ -e $1/manifest.json ]] && jq -e "[.. | strings] | index(\\"liquid-groups\\")" "$HOME/.config/omarchy/shell.json" >/dev/null && exit
    build=$(hyprctl liquid | jq -r ".build // empty")
    [[ -n $build ]] && hyprctl plugin unload "${XDG_CACHE_HOME:-$HOME/.cache}/liquid-groups/$build/liquid.so"', "leave", root.dir])
}
