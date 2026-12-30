import QtQuick
import QtQuick.Layouts
import qs.Commons
import qs.Commons as Commons
import qs.Ui as Ui

// What the icon opens: the switch, how things stand, and the groups.
Column {
  id: root

  property var service: null
  required property var strings
  readonly property string phase: service ? service.phase : "starting"
  readonly property bool on: phase === "on"
  readonly property var groups: service && on ? service.groups : []
  readonly property color ink: Commons.Color.popups.text

  signal done()

  spacing: Style.space(10)

  component Words: Text {
    textFormat: Text.PlainText
    color: root.ink
    font.family: Style.font.family
    font.pixelSize: Style.font.body
  }

  Ui.Toggle {
    width: parent.width
    label: root.strings.t("toggle")
    description: root.on ? "" : root.strings.t(root.phase)
    checked: !!root.service && root.service.wanted
    enabled: !!root.service && !root.service.busy
    onClicked: root.service.setOn(!root.service.wanted)
  }

  // Compilers in containers: which one?
  Flow {
    width: parent.width
    visible: root.phase === "builder"
    spacing: Style.space(6)
    Repeater {
      model: root.service && root.phase === "builder" ? root.service.boxes.concat(["host"]) : []
      Ui.Button {
        required property string modelData
        bordered: true
        text: modelData === "host" ? root.strings.t("builder.host") : modelData
        onClicked: root.service.useBuilder(modelData)
      }
    }
  }

  Words {
    width: parent.width
    visible: root.phase === "failed" && text !== ""
    text: root.service ? root.service.detail : ""
    wrapMode: Text.Wrap
    font.pixelSize: Style.font.caption
    opacity: 0.7
  }
  Ui.Button {
    visible: root.phase === "failed"
    bordered: true
    text: root.strings.t("retry")
    onClicked: root.service.setOn(true)
  }

  Words {
    width: parent.width
    visible: root.on && root.groups.length === 0
    text: root.strings.t("empty")
    wrapMode: Text.Wrap
    opacity: 0.7
  }

  Column {
    width: parent.width
    visible: root.groups.length > 0
    spacing: Style.space(4)

    Repeater {
      model: root.groups

      Ui.CursorSurface {
        id: row
        required property var modelData
        width: parent.width
        height: Style.space(56)
        foreground: root.ink
        hasCursor: over.hovered

        HoverHandler { id: over }
        MouseArea {
          anchors.fill: parent
          cursorShape: Qt.PointingHandCursor
          onClicked: { root.service.act("show", row.modelData.id); root.done() }
        }

        RowLayout {
          anchors.fill: parent
          anchors.margins: Style.space(8)
          spacing: Style.space(10)

          Item {
            Layout.preferredWidth: Style.space(72)
            Layout.fillHeight: true
            Card {
              id: card
              anchors.centerIn: parent
              card: row.modelData
              room: Qt.size(parent.width, parent.height)
              ink: root.ink
              lit: over.hovered
              opacity: row.modelData.minimized ? 0.6 : 1
            }
          }

          Column {
            Layout.fillWidth: true
            spacing: Style.space(2)
            Words { width: parent.width; text: card.names; elide: Text.ElideRight }
            Words {
              width: parent.width
              elide: Text.ElideRight
              font.pixelSize: Style.font.caption
              opacity: 0.6
              text: root.strings.t("line")
                .arg(row.modelData.minimized ? root.strings.t("minimized") : root.strings.t("workspace").arg(Commons.I18n.formatNumber(row.modelData.workspace)))
                .arg(root.strings.tn("windows", row.modelData.panes.length).arg(Commons.I18n.formatNumber(row.modelData.panes.length)))
            }
          }

          Ui.PanelActionButton {
            iconText: row.modelData.minimized ? "󰖯" : "󰖰"
            tooltipText: root.strings.t(row.modelData.minimized ? "restore" : "minimize")
            foreground: root.ink
            onClicked: root.service.act(row.modelData.minimized ? "restore" : "minimize", row.modelData.id)
          }
          Ui.PanelActionButton {
            iconText: "󰕐"
            tooltipText: root.strings.t("ungroup")
            foreground: root.ink
            onClicked: root.service.act("ungroup", row.modelData.id)
          }
          Ui.PanelActionButton {
            iconText: "󰅖"
            tooltipText: root.strings.t("close")
            foreground: root.ink
            hoverColor: Commons.Color.urgent
            onClicked: root.service.act("close", row.modelData.id)
          }
        }
      }
    }
  }

  Ui.Toggle {
    width: parent.width
    visible: root.on
    label: root.strings.t("frames")
    checked: !!root.service && root.service.frames
    onClicked: root.service.setFrames(!root.service.frames)
  }
}
