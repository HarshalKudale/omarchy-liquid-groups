import QtQuick
import Quickshell
import Quickshell.Hyprland

// A group in small, drawn as it is laid out, with the icon of each app in its
// pane.
Item {
  id: root

  required property var card
  required property size room
  property color ink: "#ffffff"
  property bool lit: false
  readonly property real ratio: Math.min(room.width / card.w, room.height / card.h)

  // The apps in it, the one in front first.
  readonly property string names: {
    var out = []
    var panes = card.panes.slice().sort(function(a, b) { return (b.address === card.active) - (a.address === card.active) })
    for (var i = 0; i < panes.length; i++) {
      var entry = root.entry(panes[i].address), name = entry && entry.name ? entry.name : root.app(panes[i].address)
      if (name && out.indexOf(name) === -1) out.push(name)
    }
    return out.join(", ")
  }

  width: Math.round(card.w * ratio)
  height: Math.round(card.h * ratio)

  function app(address) {
    var all = Hyprland.toplevels.values
    for (var i = 0; i < all.length; i++)
      if ("0x" + all[i].address === address && all[i].wayland) return all[i].wayland.appId
    return ""
  }
  function entry(address) {
    var id = root.app(address)
    return id ? DesktopEntries.heuristicLookup(id) : null
  }

  Repeater {
    model: root.card.panes

    Rectangle {
      id: pane
      required property var modelData
      readonly property var entry: root.entry(modelData.address)
      x: Math.round(modelData.x * root.ratio)
      y: Math.round(modelData.y * root.ratio)
      width: Math.round((modelData.x + modelData.w) * root.ratio) - x
      height: Math.round((modelData.y + modelData.h) * root.ratio) - y
      radius: 3
      color: Qt.alpha(root.ink, root.lit ? 0.24 : 0.12)
      border.width: 1
      border.color: Qt.alpha(root.ink, root.lit ? 0.8 : 0.45)

      Image {
        anchors.centerIn: parent
        width: Math.min(18, pane.width - 4, pane.height - 4)
        height: width
        sourceSize: Qt.size(36, 36)
        source: Quickshell.iconPath(pane.entry && pane.entry.icon ? pane.entry.icon : "application-x-executable", "application-x-executable")
      }
    }
  }
}
