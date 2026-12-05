import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom

// One audio/camera device: 3 px accent rail and filled square radio when
// selected, tags, a detail line, the local meter on the selected mic and Test
// on the selected speaker. Shared by the Mute popover, join card and Audio pane.
Rectangle {
    id: row
    required property var device
    property bool selected: false
    property bool focusRing: false
    property string keyLabel: ""
    property string detail: device.detail || ""
    property bool showMeter: false
    property real level: 0
    property real peak: 0
    property bool clipping: false
    property color meterColor: Theme.green
    property bool showTest: false
    property bool testing: false
    property bool expander: false
    signal picked()
    signal testRequested()

    objectName: "deviceRow"
    implicitHeight: Math.max(40, content.implicitHeight + 16)
    implicitWidth: 320
    radius: 0
    color: row.selected ? Theme.selection : hover.containsMouse ? Theme.hoverFill : Theme.transparent
    border.width: row.focusRing ? 1 : 0
    border.color: Theme.accent
    opacity: row.device.present === false ? 0.65 : 1
    Accessible.role: Accessible.RadioButton
    Accessible.name: (row.device.displayName || "") + (row.selected ? ", selected" : "")

    Rectangle {
        objectName: "deviceRail"
        x: 0; width: 3; height: parent.height
        color: row.selected ? Theme.accent : Theme.transparent
    }
    MouseArea {
        id: hover
        anchors.fill: parent
        hoverEnabled: true
        onClicked: row.picked()
    }

    component Tag: Rectangle {
        property alias text: tagLabel.text
        property color tone: Theme.muted
        implicitWidth: tagLabel.implicitWidth + 10
        implicitHeight: tagLabel.implicitHeight + 4
        color: Theme.transparent
        border.color: tone
        radius: 0
        Label {
            id: tagLabel
            anchors.centerIn: parent
            color: parent.tone
            font.pixelSize: Theme.caption - 1
            font.letterSpacing: 1
        }
    }

    RowLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 14
        anchors.rightMargin: 12
        spacing: 10
        Rectangle {
            objectName: "deviceRadio"
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 3
            visible: !row.expander
            width: 12; height: 12; radius: 0
            color: Theme.transparent
            border.color: row.selected ? Theme.accent : Theme.muted
            Rectangle {
                anchors.centerIn: parent
                width: 6; height: 6; radius: 0
                color: Theme.accent
                visible: row.selected
            }
        }
        Label {
            visible: row.expander
            text: "+"
            color: Theme.muted
            font.pixelSize: Theme.body
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Label {
                    objectName: "deviceName"
                    Layout.fillWidth: true
                    Layout.maximumWidth: Math.ceil(implicitWidth) + 1
                    text: row.device.displayName || ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: row.expander ? Theme.lightForeground : row.selected ? Theme.brightForeground : Theme.foreground
                    font.pixelSize: Theme.body
                    font.weight: row.selected ? Font.DemiBold : Font.Normal
                }
                Tag { objectName: "systemDefaultTag"; visible: !!row.device.systemDefault; text: "SYSTEM DEFAULT" }
                Tag { objectName: "preferredTag"; visible: !!row.device.preferred && !row.selected; text: "PREFERRED"; tone: Theme.yellow }
            }
            Label {
                objectName: "deviceDetail"
                Layout.fillWidth: true
                visible: text.length > 0
                text: row.detail
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.muted
                font.pixelSize: Theme.caption
            }
            AudioLevelMeter {
                objectName: "deviceMeter"
                visible: row.showMeter
                Layout.fillWidth: true
                Layout.topMargin: 2
                implicitHeight: 3
                level: row.level
                peak: row.peak
                clipping: row.clipping
                meterColor: row.meterColor
            }
        }
        Button {
            id: testButton
            objectName: "speakerTestButton"
            visible: row.showTest
            text: row.testing ? "■ Stop   T" : "▶ Test   T"
            focusPolicy: Qt.NoFocus
            hoverEnabled: true
            padding: 4
            leftPadding: 8
            rightPadding: 8
            font.pixelSize: Theme.caption
            ToolTip.visible: hovered
            ToolTip.delay: 500
            ToolTip.text: "Plays a 2 s chime on this output through PipeWire. It checks the device, not Zoom's audio path."
            contentItem: Label { text: testButton.text; color: Theme.foreground; font: testButton.font }
            background: Rectangle {
                radius: 0
                color: testButton.down ? Theme.pressedFill : testButton.hovered ? Theme.hoverFill : Theme.controlFill
                border.color: testButton.hovered ? Theme.hoverBorder : Theme.cardBorder
            }
            onClicked: row.testRequested()
        }
        Label {
            objectName: "deviceKey"
            text: row.keyLabel
            color: Theme.muted
            font.pixelSize: Theme.caption
            Layout.minimumWidth: 10
            horizontalAlignment: Text.AlignRight
        }
    }
}
