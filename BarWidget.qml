import QtQuick
import Quickshell.Hyprland
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// The icon on the bar, with the switch and the list of groups under it.
BarWidget {
  id: root
  moduleName: "liquid-groups"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  readonly property var service: bar && bar.shell && typeof bar.shell.serviceFor === "function" ? bar.shell.serviceFor("liquid-groups") : null
  readonly property string phase: service ? service.phase : "starting"
  readonly property var groups: service && service.on ? service.groups : []
  readonly property bool trouble: ["failed", "restart", "crashed", "builder"].indexOf(phase) !== -1

  property bool popupOpen: false
  function close() { popupOpen = false }

  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.service && root.service.wanted ? "󰖌" : "󰖍"
    labelText: root.groups.length > 0 ? Commons.I18n.formatNumber(root.groups.length) : ""
    active: root.trouble
    opacity: root.phase === "off" ? 0.5 : 1
    tooltipText: strings.t(root.phase === "on" ? "tooltip.on" : root.trouble ? root.phase : "tooltip.off")
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton && root.service) root.service.setOn(!root.service.wanted)
      else root.popupOpen = !root.popupOpen
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(400))
    contentHeight: popup.fittedContentHeight(panel.implicitHeight, Style.space(560))

    Flickable {
      anchors.fill: parent
      contentHeight: panel.implicitHeight
      interactive: contentHeight > height
      clip: true
      GroupsPanel { id: panel; width: parent.width; service: root.service; strings: strings; onDone: root.close() }
    }
  }
}
