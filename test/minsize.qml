// A window that refuses to be smaller than MIN_H, the way browsers do.
import QtQuick
import Quickshell

ShellRoot {
  FloatingWindow {
    title: "stiff"
    color: "#334455"
    implicitWidth: 500
    implicitHeight: 600
    minimumSize: Qt.size(300, Number(Quickshell.env("MIN_H") || 500))
  }
}
