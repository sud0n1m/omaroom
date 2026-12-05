import QtQuick
import QtQuick.Controls
import Omaroom

Button {
    id: control
    required property string glyph
    property string label: text
    property string hint: ""
    property int presentation: 0
    readonly property var measuredWidths: [Math.max(86, fullMetrics.width + 16, glyphMetrics.width + 16),
        Math.max(implicitHeight + 16, hintMetrics.width + 16, glyphMetrics.width + 16),
        Math.max(86, fullMetrics.width + 16, glyphMetrics.width + 16),
        Math.max(labelMetrics.width + 16, glyphMetrics.width + 16), glyphMetrics.width + 16]
    TextMetrics { id: fullMetrics; font.family: Theme.fontFamily; font.pixelSize: Theme.bodySmall; text: control.text }
    TextMetrics { id: labelMetrics; font: fullMetrics.font; text: control.label }
    TextMetrics { id: hintMetrics; font: fullMetrics.font; text: control.hint }
    // Icon slot height comes from the theme font, not the glyph, so a glyph
    // drawn from a fallback font (emoji) cannot push its label off the row.
    FontMetrics { id: glyphFont; font.family: Theme.fontFamily; font.pixelSize: Theme.heading; font.weight: Font.Medium }
    TextMetrics { id: glyphMetrics; font.family: Theme.fontFamily; font.pixelSize: Theme.heading; font.weight: Font.Medium; text: control.glyph }
    Accessible.name: label
    property int badgeCount: 0
    property bool active: false
    property bool danger: false
    // Its joined secondary segment's popover is open: selection fill + accent ring.
    property bool open: false
    property color glyphColor: !enabled ? Theme.muted :
                               danger ? Theme.red : active ? Theme.accent : Theme.foreground
    property color labelColor: enabled ? Theme.lightForeground : Theme.muted
    implicitWidth: measuredWidths[presentation]
    implicitHeight: 58
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    contentItem: Column {
        spacing: 4
        anchors.centerIn: parent
        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            height: Math.ceil(glyphFont.height)
            verticalAlignment: Text.AlignVCenter
            text: control.glyph
            color: control.glyphColor
            font.pixelSize: Theme.heading
            font.weight: Font.Medium
        }
        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            text: control.presentation === 1 ? control.hint : control.presentation === 3 ? control.label : control.text
            visible: control.presentation !== 4
            color: control.danger ? Theme.red : control.labelColor
            font.pixelSize: Theme.bodySmall
        }
    }

    Rectangle {
        objectName: "unreadBadge"
        anchors.top: parent.top
        anchors.right: parent.right
        width: Math.max(20, badgeLabel.implicitWidth + 10)
        height: 20
        radius: Theme.radius
        visible: control.badgeCount > 0
        color: Theme.accent
        Label {
            id: badgeLabel
            anchors.centerIn: parent
            text: control.badgeCount > 99 ? "99+" : control.badgeCount
            color: Theme.background
            font.pixelSize: Theme.caption
            font.weight: Font.Bold
        }
    }

    background: Rectangle {
        radius: Theme.radius
        color: control.down ? Theme.pressedFill : control.open ? Theme.selection :
               control.hovered || control.visualFocus ? Theme.hoverFill : Theme.transparent
        border.width: control.visualFocus || control.hovered || control.open ? 1 : 0
        border.color: control.visualFocus || control.open ? Theme.accent : Theme.hoverBorder
    }
}
