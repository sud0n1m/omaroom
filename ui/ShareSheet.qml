import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom

FocusScope {
    id: sheet
    required property var controller
    objectName: "shareSheet"
    visible: controller.shareSheetOpen
    ListModel { id: audioRows }
    function syncApps() {
        if (!sheet.visible) return
        const apps = controller.shareAudioApps
        for (let i = audioRows.count - 1; i >= 0; --i) {
            if (!apps.some(a => a.key === audioRows.get(i).key)) audioRows.remove(i)
        }
        for (let i = 0; i < apps.length; ++i) {
            const a = apps[i]
            let found = -1
            for (let j = 0; j < audioRows.count; ++j) if (audioRows.get(j).key === a.key) { found = j; break }
            if (found < 0) audioRows.append(a)
            else for (const role of ["name", "media", "level", "selected", "gone"]) audioRows.setProperty(found, role, a[role])
        }
    }
    Connections { target: sheet.controller; function onShareSoundChanged() { sheet.syncApps() } }
    onVisibleChanged: if (visible) { syncApps(); forceActiveFocus() }
    function stepFocus(forward) {
        let controls = [pictureRows.itemAt(0), pictureRows.itemAt(1)]
        for (let i = 0; i < soundRows.count; ++i) controls.push(soundRows.itemAt(i))
        controls.push(gainSlider)
        if (stopButton.visible) controls.push(stopButton)
        controls.push(confirmButton)
        controls = controls.filter(item => item && item.visible && item.enabled)
        if (!controls.length) return
        let current = sheet.Window.window.activeFocusItem
        while (current && controls.indexOf(current) < 0) current = current.parent
        const index = controls.indexOf(current)
        const next = index < 0 ? (forward ? 0 : controls.length - 1) : (index + (forward ? 1 : -1) + controls.length) % controls.length
        controls[next].forceActiveFocus(Qt.TabFocusReason)
    }
    Keys.onTabPressed: stepFocus(true)
    Keys.onBacktabPressed: stepFocus(false)
    Keys.onEscapePressed: controller.closeShareSheet()
    function confirmFromKeyboard() { if (controller.sharing || controller.shareCanStart) controller.confirmShare() }
    Keys.onReturnPressed: confirmFromKeyboard()
    Keys.onEnterPressed: confirmFromKeyboard()
    Keys.onPressed: event => {
        if (event.key === Qt.Key_0) { controller.chooseSharePicture(false); event.accepted = true }
        if (event.key === Qt.Key_1) { controller.chooseSharePicture(true); event.accepted = true }
    }
    Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.94 }
    MouseArea { anchors.fill: parent; onClicked: sheet.forceActiveFocus() }
    component SheetButton: Button {
        id: button
        implicitHeight: 38
        padding: 12
        background: Rectangle {
            color: button.down ? Theme.pressedFill : button.hovered || button.visualFocus ? Theme.hoverFill : Theme.controlFill
            border.color: button.visualFocus ? Theme.accent : Theme.cardBorder
        }
        Keys.onReturnPressed: clicked()
        Keys.onTabPressed: sheet.stepFocus(true)
        Keys.onBacktabPressed: sheet.stepFocus(false)
    }
    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: Math.min(parent.width - 32, 1060)
        height: Math.min(parent.height - 32, 570)
        color: Theme.card
        border.color: Theme.accent
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 20
            spacing: 16
            RowLayout {
                Layout.fillWidth: true
                Label { text: controller.shareSoundError ? "Sound error" : controller.sharing ? "Sharing" : "Picture & sound"; color: controller.shareSoundError ? Theme.red : Theme.foreground; font.pixelSize: Theme.title; font.bold: true }
                Label {
                    Layout.fillWidth: true
                    text: controller.shareSoundThroughMic ? "Sound changes go out as you make them. Mute silences music too." : "Experimental share-audio channel · check sender status."
                    color: Theme.muted; wrapMode: Text.Wrap
                }
                Label { text: "Esc close"; color: Theme.muted; font.pixelSize: Theme.caption }
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.cardBorder }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                GridLayout {
                    width: parent.width
                    columns: sheet.width < 690 ? 1 : 2
                    columnSpacing: 24
                    rowSpacing: 18
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredWidth: 520
                        spacing: 16
                        Label { text: "PICTURE · WHAT PEOPLE SEE"; color: Theme.accent; font.pixelSize: Theme.caption; font.bold: true }
                        RowLayout {
                            Layout.fillWidth: true
                            Repeater {
                                id: pictureRows
                                model: [{picture: false, name: "No picture", detail: controller.shareSoundThroughMic ? "Through your mic · 0" : "Share audio only · 0"},
                                        {picture: true, name: "Screen or window…", detail: "Choose with system picker · 1"}]
                                delegate: SheetButton {
                                    required property var modelData
                                    objectName: modelData.picture ? "sharePictureScreen" : "sharePictureNone"
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    Layout.minimumWidth: 0
                                    Layout.preferredHeight: 125
                                    checkable: true
                                    checked: controller.sharePicture === modelData.picture
                                    contentItem: Column {
                                        spacing: 14
                                        Label { text: modelData.picture ? "▣" : "♪"; color: modelData.picture ? Theme.accent : Theme.magenta; font.pixelSize: 28 }
                                        Label { text: modelData.name; color: parent.parent.checked ? Theme.accent : Theme.foreground; font.bold: true }
                                        Label { text: modelData.detail; color: Theme.muted; font.pixelSize: Theme.caption; width: parent.width; wrapMode: Text.Wrap }
                                    }
                                    background: Rectangle { color: parent.checked ? Theme.selection : Theme.controlFill; border.color: parent.checked || parent.visualFocus ? Theme.accent : Theme.cardBorder }
                                    onClicked: controller.chooseSharePicture(modelData.picture)
                                }
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: controller.sharing
                            text: "No picture stops the screen share. Music continues through your mic."
                            color: Theme.yellow; wrapMode: Text.Wrap; font.pixelSize: Theme.caption
                        }
                        Item { Layout.preferredHeight: 24 }
                        Label {
                            Layout.fillWidth: true
                            text: controller.shareSoundThroughMic ? "Music goes out through your mic: Mute silences it too. Your real microphone and ticked apps are mixed into mono. Use headphones with echo cancellation off." : "Experimental SDK share-audio channel. Unsupported on Linux 7.1.5; sender failures appear in red."
                            color: Theme.muted; wrapMode: Text.Wrap
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredWidth: 360
                        spacing: 10
                        Label { text: "SOUND · WHAT PEOPLE HEAR"; color: Theme.magenta; font.pixelSize: Theme.caption; font.bold: true }
                        Label { visible: controller.shareAudioApps.length === 0; text: "Nothing is playing. Start an app and it appears here."; wrapMode: Text.Wrap; Layout.fillWidth: true; color: Theme.muted }
                        Repeater {
                            id: soundRows
                            model: audioRows
                            delegate: CheckBox {
                                id: appRow
                                required property var model
                                readonly property var modelData: model
                                objectName: "shareSound_" + modelData.name
                                Layout.fillWidth: true
                                implicitHeight: 70
                                checked: modelData.selected
                                text: modelData.name
                                onClicked: controller.toggleShareSound(modelData.key)
                                // Return confirms the sheet. Some platform themes (gtk3, which
                                // Omarchy sets) make Return press a focused check box, which
                                // would toggle this app instead of starting the share.
                                Keys.onReturnPressed: sheet.confirmFromKeyboard()
                                Keys.onEnterPressed: sheet.confirmFromKeyboard()
                                Keys.onTabPressed: sheet.stepFocus(true)
                                Keys.onBacktabPressed: sheet.stepFocus(false)
                                Keys.onDownPressed: nextItemInFocusChain(true).forceActiveFocus()
                                Keys.onUpPressed: nextItemInFocusChain(false).forceActiveFocus()
                                indicator: Rectangle {
                                    x: 10; y: 26; width: 14; height: 14
                                    color: appRow.checked ? Theme.magenta : Theme.controlFill
                                    border.color: appRow.visualFocus ? Theme.accent : Theme.magenta
                                    Label { anchors.centerIn: parent; text: "✓"; visible: appRow.checked; color: Theme.background; font.pixelSize: 12 }
                                }
                                background: Rectangle { color: appRow.checked ? Theme.selection : Theme.transparent; border.color: appRow.checked ? Theme.magenta : appRow.visualFocus ? Theme.accent : Theme.transparent }
                                contentItem: Column {
                                    leftPadding: 36; rightPadding: 10; topPadding: 7; spacing: 5
                                    Label { text: appRow.modelData.name; color: appRow.modelData.gone ? Theme.yellow : Theme.foreground; font.bold: true }
                                    Label { text: appRow.modelData.media || (appRow.modelData.level > 0 ? "Playing" : "Silent"); width: parent.width - 46; elide: Text.ElideRight; color: Theme.muted; font.pixelSize: Theme.caption }
                                    AudioLevelMeter { width: parent.width - 46; height: 4; level: appRow.modelData.level; meterColor: Theme.magenta }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Send level"; color: Theme.magenta; font.pixelSize: Theme.caption }
                            Slider {
                                id: gainSlider
                                Keys.onTabPressed: sheet.stepFocus(true)
                                Keys.onBacktabPressed: sheet.stepFocus(false)
                                objectName: "shareSoundGain"
                                Layout.fillWidth: true
                                from: -60; to: 12; stepSize: 1
                                value: controller.shareSoundGain
                                onMoved: controller.setShareSoundGain(value)
                            }
                            Label { text: controller.shareSoundGain.toFixed(0) + " dB"; color: Theme.magenta; font.pixelSize: Theme.caption }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: controller.shareSoundThroughMic ? "OUT MONO" : "OUT  L"; color: Theme.magenta; font.pixelSize: Theme.caption }
                            AudioLevelMeter { Layout.fillWidth: true; height: 4; level: controller.shareSoundLeft; meterColor: Theme.magenta }
                        }
                        RowLayout {
                            visible: !controller.shareSoundThroughMic
                            Layout.fillWidth: true
                            Label { text: "     R"; color: Theme.magenta; font.pixelSize: Theme.caption }
                            AudioLevelMeter { Layout.fillWidth: true; height: 4; level: controller.shareSoundRight; meterColor: Theme.magenta }
                        }
                        Label { Layout.fillWidth: true; visible: controller.shareSoundNote.length > 0; text: controller.shareSoundNote; color: controller.shareSoundError ? Theme.red : Theme.yellow; wrapMode: Text.Wrap }
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.cardBorder }
            Label { Layout.fillWidth: true; visible: controller.shareNote.length > 0; text: controller.shareNote; color: Theme.yellow; wrapMode: Text.Wrap; font.pixelSize: Theme.caption }
            RowLayout {
                Layout.fillWidth: true
                spacing: 16
                SheetButton {
                    id: stopButton
                    objectName: "stopSharing"
                    visible: controller.sharing || controller.shareSoundSelected
                    text: "■ Stop picture / music"
                    palette.buttonText: Theme.red
                    onClicked: { controller.cancelShare(); controller.closeShareSheet() }
                }
                Label {
                    Layout.fillWidth: true
                    text: (controller.shareSoundError ? "SOUND FAILED  " : controller.shareSoundSelected && controller.micMuted ? "MUTED  " : (controller.sharing || controller.shareSoundSelected) ? "LIVE NOW  " : "PICTURE  ") + controller.shareSummary
                    color: controller.shareSoundError ? Theme.red : controller.shareSoundSelected && !controller.shareSoundReady ? Theme.yellow : controller.sharing || controller.shareSoundSelected ? Theme.green : Theme.foreground
                    wrapMode: Text.Wrap
                }
                SheetButton {
                    id: confirmButton
                    objectName: "confirmShare"
                    text: controller.sharing || !controller.sharePicture ? "Done  ↵" : "Share picture  ↵"
                    enabled: controller.sharing || controller.shareCanStart
                    palette.buttonText: Theme.background
                    background: Rectangle { color: parent.enabled ? Theme.accent : Theme.muted; border.color: parent.visualFocus ? Theme.foreground : Theme.accent }
                    onClicked: controller.confirmShare()
                }
            }
        }
    }
}
