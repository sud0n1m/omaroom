import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom

// Docked self view: shown when the local tile is not on screen, so the user can
// see that the camera is live. Collapsed it is a chip with a thumbnail and rate.
Item {
    id: selfView
    property bool collapsed: false
    property bool slotMode: false
    property bool exposed: true
    property string name: ""
    signal toggleRequested()
    signal cameraSettingsRequested()

    readonly property string cameraState: meetingController.selfVideoState
    readonly property bool cameraOn: cameraState !== "Off"
    readonly property color lampColor: cameraState === "Live" ? Theme.green : cameraState === "Stalled" ? Theme.red : Theme.yellow
    readonly property string rateText: cameraState === "Starting" ? "starting" : meetingController.selfVideoFps + " fps"
    readonly property string cameraName: {
        const cameras = meetingController.cameras
        for (let i = 0; i < cameras.length; ++i) if (cameras[i].selected) return cameras[i].name
        return ""
    }
    readonly property string detail: {
        const size = meetingController.selfVideoSize
        const parts = []
        if (cameraName.length > 0) parts.push(cameraName)
        if (cameraOn && size.height > 0) parts.push(size.height + "p")
        return parts.join(" · ")
    }

    readonly property real collapsedWidth: chip.implicitWidth
    readonly property real collapsedHeight: chip.implicitHeight
    implicitWidth: collapsed ? chip.implicitWidth : 304
    implicitHeight: collapsed ? chip.implicitHeight : Math.round(width * 9 / 16) + footer.height + 2

    Rectangle {
        id: panel
        objectName: "selfViewPanel"
        anchors.fill: parent
        visible: !selfView.collapsed
        clip: selfView.slotMode
        radius: Theme.radius
        color: Theme.tile
        border.width: 1
        border.color: selfView.cameraState === "Stalled" ? Theme.red : Theme.cardBorder

        Item {
            id: picture
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 1
            height: selfView.slotMode ? Math.max(0, parent.height - footer.height - 2) : Math.round(width * 9 / 16)
            clip: true

            I420Video {
                objectName: "selfViewVideo"
                anchors.fill: parent
                demandEnabled: panel.visible && selfView.exposed && selfView.cameraOn
                controller: meetingController
                userId: 0
                streamKind: 2
                visible: selfView.cameraOn
            }
            Rectangle {
                anchors.fill: parent
                visible: selfView.cameraState === "Stalled"
                color: Theme.alpha(Theme.tile, 0.6)
            }
            Column {
                anchors.centerIn: parent
                spacing: 4
                visible: selfView.cameraState !== "Live" && selfView.cameraState !== "Slow"
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !selfView.cameraOn
                    text: selfView.name ? selfView.name.charAt(0).toUpperCase() : "?"
                    color: Theme.accent
                    font.pixelSize: Theme.display
                    font.weight: Font.DemiBold
                }
                Label {
                    objectName: "selfViewMessage"
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: selfView.cameraState === "Starting" ? "Starting camera…" :
                          selfView.cameraState === "Stalled" ? "No frames from the camera" : "Camera off"
                    color: selfView.cameraOn ? Theme.foreground : Theme.darkForeground
                    font.pixelSize: Theme.caption
                    font.weight: selfView.cameraState === "Stalled" ? Font.DemiBold : Font.Normal
                }
            }
            Rectangle {
                objectName: "selfViewRate"
                visible: selfView.cameraOn
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                width: rateRow.implicitWidth + 14
                height: rateRow.implicitHeight + 6
                radius: Theme.radius
                color: Theme.alpha(Theme.background, 0.85)
                Row {
                    id: rateRow
                    anchors.centerIn: parent
                    spacing: 6
                    Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 6; height: 6; color: selfView.lampColor }
                    Label { text: selfView.rateText; color: selfView.lampColor; font.pixelSize: Theme.caption; font.weight: Font.Bold }
                }
            }
        }

        Rectangle {
            id: footer
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 1
            height: 30
            color: Theme.background
            Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.alpha(Theme.cardBorder, 0.5) }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 8
                Label { text: "You"; color: Theme.brightForeground; font.pixelSize: Theme.caption; font.weight: Font.Bold }
                Label {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: selfView.detail
                    elide: Text.ElideRight
                    color: Theme.lightForeground
                    opacity: 0.7
                    font.pixelSize: Theme.caption
                }
                Label {
                    objectName: "selfViewAction"
                    text: !selfView.cameraOn ? "Start video  V" : selfView.cameraState === "Stalled" ? "Camera  ," : "Hide  Y"
                    color: selfView.cameraOn && selfView.cameraState !== "Stalled" ? Theme.foreground : Theme.accent
                    font.pixelSize: Theme.caption
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -6
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (!selfView.cameraOn) meetingController.toggleVideo()
                            else if (selfView.cameraState === "Stalled") selfView.cameraSettingsRequested()
                            else selfView.toggleRequested()
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        id: chip
        objectName: "selfViewChip"
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: selfView.collapsed
        implicitWidth: chipRow.implicitWidth + 16
        implicitHeight: 36
        width: implicitWidth
        height: implicitHeight
        radius: Theme.radius
        color: Theme.background
        border.color: selfView.cameraState === "Stalled" ? Theme.red : Theme.cardBorder
        RowLayout {
            id: chipRow
            anchors.centerIn: parent
            spacing: 8
            Rectangle {
                Layout.preferredWidth: 44
                Layout.preferredHeight: 25
                color: Theme.tile
                border.color: selfView.cameraOn ? selfView.lampColor : Theme.cardBorder
                visible: selfView.cameraOn
                I420Video {
                    anchors.fill: parent
                    anchors.margins: 1
                    // A thumbnail keeps the self stream subscribed, so the rate stays honest.
                    demandEnabled: chip.visible && selfView.exposed && selfView.cameraOn
                    controller: meetingController
                    userId: 0
                    streamKind: 2
                }
            }
            Rectangle { visible: !selfView.cameraOn; width: 6; height: 6; color: Theme.darkForeground }
            Label { text: "You"; color: Theme.brightForeground; font.pixelSize: Theme.caption; font.weight: Font.Bold }
            Label {
                text: selfView.cameraOn ? selfView.rateText : "camera off"
                color: selfView.cameraOn ? selfView.lampColor : Theme.darkForeground
                font.pixelSize: Theme.caption
            }
            Label { text: "Y"; color: Theme.foreground; font.pixelSize: Theme.caption }
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: selfView.toggleRequested()
        }
    }
}
