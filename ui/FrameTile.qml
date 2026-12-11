import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom

Rectangle {
    id: tile
    objectName: participant.self ? "selfTile" : "participantTile"
    required property var participant
    property int streamKind: 0
    property bool compact: false
    property bool exposed: true
    readonly property bool selfShare: streamKind === 1 && participant.self
    // Hosts/co-hosts normally get video without asking, so they only see this
    // when Zoom refused them (a meeting this account does not own).
    property bool permissionPlaceholder: !meetingController.audioOnly && streamKind === 0 && participant.videoOn && !participant.self &&
                                         meetingController.videoPermissionState !== "Granted" &&
                                         (!meetingController.localIsHost || meetingController.videoPermissionRetry ||
                                          meetingController.videoPermissionState === "Requested")
    radius: Theme.radius
    // Only the permission text can overflow a small tile; clipping every tile
    // splits the scene graph into per-tile batches (one per clip).
    clip: permissionPlaceholder
    color: Theme.stage
    readonly property int talkingBorder: compact ? 2 : 3
    border.width: participant.talking ? talkingBorder : 1
    // A shared screen keeps a fixed inset as wide as the speaking border, so
    // the picture never shrinks or shifts when its sharer starts talking; the
    // thicker border grows into that reserved gap instead.
    readonly property real pictureInset: streamKind === 1 ? talkingBorder : border.width
    border.color: selfShare || participant.talking ? Theme.accent : Theme.cardBorder

    // Remains beneath the video while an initial subscription is recovering.
    Label {
        anchors.centerIn: parent
        visible: tile.streamKind === 0
        text: tile.participant.name ? tile.participant.name.charAt(0).toUpperCase() : "?"
        color: Theme.accent
        font.pixelSize: Math.max(Theme.display, Math.min(parent.width, parent.height) * 0.24)
        font.weight: Font.DemiBold
    }

    I420Video {
        objectName: "tileVideo"
        anchors.fill: parent
        // Keep every picture pixel inside the normal/speaking border.
        anchors.margins: tile.pictureInset
        anchors.bottomMargin: tile.pictureInset + (tile.selfShare ? 32 : 0)
        demandEnabled: tile.exposed && !meetingController.audioOnly
        controller: meetingController
        userId: tile.participant.self && tile.streamKind === 0 ? 0 : tile.participant.id
        streamKind: tile.participant.self && tile.streamKind === 0 ? 2 : tile.streamKind
        visible: !meetingController.audioOnly && (tile.streamKind === 1 || tile.participant.videoOn) && !tile.permissionPlaceholder
    }

    Rectangle {
        anchors.fill: parent
        anchors.margins: tile.border.width
        objectName: "cameraOffPlaceholder"
        visible: meetingController.audioOnly || (tile.streamKind === 0 && !tile.participant.videoOn)
        color: Theme.tile
        Label {
            anchors.centerIn: parent
            text: tile.participant.name ? tile.participant.name.charAt(0).toUpperCase() : "?"
            color: Theme.accent
            font.pixelSize: Math.max(Theme.display, Math.min(parent.width, parent.height) * 0.24)
            font.weight: Font.DemiBold
        }
    }


    Rectangle {
        anchors.fill: parent
        anchors.margins: tile.border.width
        objectName: "permissionPlaceholder"
        visible: tile.permissionPlaceholder
        color: Theme.tile
        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width - 32, 380)
            spacing: compact ? 6 : 12
            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: tile.participant.name
                color: Theme.foreground
                font.pixelSize: compact ? Theme.body : Theme.heading
                font.weight: Font.DemiBold
            }
            BusyIndicator {
                anchors.horizontalCenter: parent.horizontalCenter
                width: compact ? 22 : 34
                height: width
                running: visible
                visible: meetingController.videoPermissionState === "Requested"
            }
            Label {
                width: parent.width
                text: meetingController.videoPermissionState === "NeedsHostPermission" ?
                          "Video needs host permission. The host will see a recording request." :
                      meetingController.videoPermissionState === "Requested" ?
                          "Waiting for the host…" : meetingController.videoPermissionDetail
                color: meetingController.videoPermissionState === "NeedsHostPermission" ||
                       meetingController.videoPermissionState === "Requested" ? Theme.yellow : Theme.lightForeground
                font.pixelSize: compact ? Theme.caption : Theme.body
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
            }
            Button {
                id: permissionButton
                objectName: "permissionButton"
                background: Rectangle {
                    radius: Theme.radius
                    color: permissionButton.down ? Theme.pressedFill : permissionButton.hovered ? Theme.hoverFill : Theme.controlFill
                    border.color: permissionButton.visualFocus ? Theme.accent : Theme.cardBorder
                }
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                anchors.horizontalCenter: parent.horizontalCenter
                visible: !compact && meetingController.videoPermissionRetry
                text: "Request video permission · ↵"
                onClicked: meetingController.requestVideoPermission()
            }
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: compact ? 8 : 12
        height: compact ? 24 : 28
        width: Math.min(tile.width - 2 * (tile.compact ? 8 : 12), Math.ceil(labelRow.implicitWidth) + 16)
        radius: Theme.radius
        color: Theme.alpha(Theme.background, 0.7)
        RowLayout {
            id: labelRow
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 6
            Label {
                visible: !tile.selfShare
                text: tile.participant.muted ? "●" : "◉"
                color: tile.participant.muted ? Theme.red : Theme.green
                font.pixelSize: Theme.caption
            }
            Label {
                objectName: "participantName"
                AudioLevelMeter {
                    objectName: "tileAudioLevel"
                    level: meetingController.audioLevelOf(tile.participant.id, meetingController.audioLevelsRevision)
                    peak: meetingController.audioPeakOf(tile.participant.id, meetingController.audioLevelsRevision)
                    clipping: tile.participant.self && meetingController.selfAudioClipping
                    anchors.left: parent.left
                    anchors.top: parent.bottom
                    anchors.topMargin: 1
                    width: parent.width; height: 3
                    visible: tile.streamKind === 0
                }
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: implicitWidth
                text: tile.selfShare ? "Your screen" : tile.participant.name + (tile.participant.self ? " (you)" : "")
                color: Theme.foreground
                font.pixelSize: tile.compact ? Theme.caption : Theme.body
                elide: Text.ElideRight
            }
            RoleTag {
                role: tile.selfShare ? "" : tile.participant.host ? "Host" : tile.participant.cohost ? "Co-host" : ""
            }
            Label {
                objectName: "raisedHand"
                visible: !tile.selfShare && tile.participant.handRaised
                text: "󰹆 Hand"
                color: Theme.magenta
                font.pixelSize: tile.compact ? Theme.caption : Theme.body
                font.weight: Font.DemiBold
            }
        }
    }
}
