import QtQuick
import Quickshell
import Quickshell.Wayland

// The wallpaper, for sessions without Omarchy's shell.
ShellRoot {
  Variants {
    model: Quickshell.screens
    PanelWindow {
      required property var modelData
      screen: modelData
      anchors { top: true; bottom: true; left: true; right: true }
      exclusionMode: ExclusionMode.Ignore
      WlrLayershell.layer: WlrLayer.Background
      WlrLayershell.namespace: "omarchy-background"
      Image {
        anchors.fill: parent
        fillMode: Image.PreserveAspectCrop
        source: "file://" + Quickshell.env("LIQUID_WALLPAPER")
      }
    }
  }
}
