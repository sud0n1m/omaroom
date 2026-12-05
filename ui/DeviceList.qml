import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom

// MICROPHONE and SPEAKER radio lists with one key grammar: 1-9 pick in list
// order (mics first), Up/Down + Return use the focus, Tab switches sections
// (or leaves, on the join card), + expands collapsed rows. Choosing keeps the
// list open. Never draws an empty box: S3 states replace empty sections.
FocusScope {
    id: list
    required property var controller
    property bool tabSwitchesSections: true
    property int maxSpeakers: 0          // 0: no limit (HDMI outputs still collapse)
    property bool hdmiExpanded: false
    property bool moreExpanded: false
    property int focusIndex: -1
    property string testNote: ""
    property bool testNoteError: false
    property int testSeconds: 0
    signal tabOut(bool backwards)

    objectName: "deviceList"
    implicitHeight: column.implicitHeight
    implicitWidth: 360
    readonly property string status: controller.audioDeviceStatus
    readonly property var entries: build(controller.microphones, controller.speakers, controller.selectedSpeaker,
                                         hdmiExpanded, moreExpanded, maxSpeakers)
    readonly property var focusables: entries.map((e, i) => (e.kind === "device" && e.device.present !== false) || e.kind === "expand" ? i : -1)
                                             .filter(i => i >= 0)
    readonly property int micEntries: entries.filter(e => e.section === 0).length

    function build(mics, speakers, selectedSpeaker, hdmiOpen, moreOpen, limit) {
        let out = [], n = 0
        for (const d of mics)
            out.push({kind: "device", section: 0, device: d, number: d.present === false ? 0 : ++n})
        const hdmi = speakers.filter(d => d.group === "hdmi" && d.id !== selectedSpeaker)
        const collapseHdmi = !hdmiOpen && hdmi.length >= 2
        let shown = speakers.filter(d => !(collapseHdmi && d.group === "hdmi" && d.id !== selectedSpeaker))
        let hiddenCount = collapseHdmi ? hdmi.length : 0
        if (limit > 0 && !moreOpen && shown.length > limit) {
            const keep = shown.slice(0, limit)
            const chosen = shown.find(d => d.id === selectedSpeaker)
            if (chosen && keep.indexOf(chosen) < 0) keep[limit - 1] = chosen
            hiddenCount += shown.length - keep.length
            shown = keep
        }
        for (const d of shown)
            out.push({kind: "device", section: 1, device: d, number: d.present === false ? 0 : ++n})
        if (hiddenCount > 0) {
            out.push({kind: "expand", section: 1, number: 0, hdmi: collapseHdmi && (limit === 0 || moreOpen),
                      device: {displayName: limit > 0 && !moreOpen ? hiddenCount + " more" : hiddenCount + " HDMI / DisplayPort outputs",
                               detail: limit > 0 && !moreOpen ? "" : "+ to expand", present: true}})
        }
        return out
    }
    function sectionRange(section) {
        const numbers = entries.filter(e => e.section === section && e.number > 0 && e.number <= 9).map(e => e.number)
        return numbers.length ? numbers[0] + (numbers.length > 1 ? "–" + numbers[numbers.length - 1] : "") : ""
    }
    function isSelected(e) {
        return e.kind === "device" && e.device.present !== false &&
               e.device.id === (e.section === 0 ? controller.selectedMicrophone : controller.selectedSpeaker)
    }
    function activate(index) {
        const e = entries[index]
        if (!e) return
        focusIndex = index
        if (e.kind === "expand") {
            if (maxSpeakers > 0 && !moreExpanded) moreExpanded = true
            else hdmiExpanded = true
            return
        }
        if (e.device.present === false) return
        testNote = ""
        if (e.section === 0) controller.selectMicrophone(e.device.id)
        else controller.selectSpeaker(e.device.id)
    }
    function pickNumber(number) {
        const index = entries.findIndex(e => e.number === number)
        if (index >= 0) activate(index)
        return index >= 0
    }
    function move(delta) {
        if (!focusables.length) return
        const at = focusables.indexOf(focusIndex)
        const next = at < 0 ? (delta > 0 ? 0 : focusables.length - 1) : Math.max(0, Math.min(focusables.length - 1, at + delta))
        focusIndex = focusables[next]
    }
    function switchSection() {
        const current = entries[focusIndex] ? entries[focusIndex].section : 1
        const target = focusables.find(i => entries[i].section !== current)
        if (target !== undefined) focusIndex = target
    }
    function focusSelected() {
        const index = entries.findIndex(e => isSelected(e))
        focusIndex = index >= 0 ? index : (focusables.length ? focusables[0] : -1)
    }
    onActiveFocusChanged: if (activeFocus && focusables.indexOf(focusIndex) < 0) focusSelected()
    Keys.onPressed: event => {
        if (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) return
        if (event.key >= Qt.Key_1 && event.key <= Qt.Key_9) { event.accepted = pickNumber(event.key - Qt.Key_0); return }
        switch (event.key) {
        case Qt.Key_Up: move(-1); break
        case Qt.Key_Down: move(1); break
        case Qt.Key_Return: case Qt.Key_Enter: activate(focusIndex); break
        case Qt.Key_Plus: case Qt.Key_Equal: {
            const expand = entries.findIndex(e => e.kind === "expand")
            if (expand < 0) return
            activate(expand); break
        }
        case Qt.Key_Tab: if (tabSwitchesSections) switchSection(); else tabOut(false); break
        case Qt.Key_Backtab: if (tabSwitchesSections) switchSection(); else tabOut(true); break
        default: return
        }
        event.accepted = true
    }

    Connections {
        target: list.controller
        function onSpeakerTestChanged() {
            if (list.controller.speakerTestActive) { list.testSeconds = 0; list.testNote = ""; return }
            list.testNoteError = list.controller.speakerTestError.length > 0
            if (list.testNoteError) { list.testNote = "Speaker test failed: " + list.controller.speakerTestError; return }
            // Offer the next output after a test, so a silent device is one key away.
            const next = list.entries.find(e => e.section === 1 && e.number > 0 && e.number <= 9 && !list.isSelected(e))
            list.testNote = next ? "Didn't hear it? Press " + next.number + " to try " + next.device.displayName + ", then T again." : ""
        }
    }
    Timer {
        interval: 1000; repeat: true
        running: list.controller.speakerTestActive && list.visible
        onTriggered: list.testSeconds = Math.min(2, list.testSeconds + 1)
    }

    component SectionHeader: RowLayout {
        property alias text: title.text
        property alias range: rangeLabel.text
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 12
        Layout.topMargin: 10
        Layout.bottomMargin: 4
        Label { id: title; color: Theme.muted; font.pixelSize: Theme.caption; font.weight: Font.Bold; font.letterSpacing: 1.1 }
        Item { Layout.fillWidth: true }
        Label { id: rangeLabel; color: Theme.muted; font.pixelSize: Theme.caption }
    }
    component Notice: Rectangle {
        property alias text: noticeLabel.text
        property color tone: Theme.yellow
        Layout.fillWidth: true
        Layout.leftMargin: 14
        Layout.rightMargin: 12
        Layout.topMargin: 4
        Layout.bottomMargin: 4
        implicitHeight: noticeLabel.implicitHeight + 16
        radius: 0
        color: Theme.transparent
        border.color: tone
        Label {
            id: noticeLabel
            anchors.left: parent.left; anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: 10
            wrapMode: Text.Wrap
            color: parent.tone
            font.pixelSize: Theme.bodySmall
        }
    }

    ColumnLayout {
        id: column
        width: list.width
        spacing: 2

        SectionHeader { text: "MICROPHONE"; range: list.status === "ready" ? list.sectionRange(0) : "" }
        // S3: never an empty box.
        ColumnLayout {
            objectName: "audioStarting"
            visible: list.status === "starting" || list.status === "unavailable"
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 12
            spacing: 6
            Label {
                text: list.status === "unavailable" ? "Zoom audio is unavailable" : "Zoom audio is starting…"
                color: list.status === "unavailable" ? Theme.red : Theme.foreground
                font.pixelSize: Theme.body
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.muted
                font.pixelSize: Theme.caption
                text: list.status === "unavailable" ? "Device lists come from the Zoom SDK, which did not start." :
                      "Lists come from the SDK once audio settings are ready (≈1 s after launch)." +
                      (list.controller.preferredMicrophoneName.length ? " Your last choice, " + list.controller.preferredMicrophoneName + ", is applied as soon as it appears." : "")
            }
            Rectangle {
                visible: list.status === "starting"
                Layout.fillWidth: true
                Layout.bottomMargin: 6
                height: 3; radius: 0; color: Theme.controlFill
                clip: true
                Rectangle {
                    width: parent.width * 0.3; height: parent.height; radius: 0; color: Theme.accent
                    SequentialAnimation on x {
                        running: list.status === "starting" && list.visible
                        loops: Animation.Infinite
                        NumberAnimation { from: -width; to: list.width; duration: 1200 }
                    }
                }
            }
        }
        ColumnLayout {
            objectName: "noMicrophones"
            visible: list.status === "noMicrophones"
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 12
            spacing: 6
            Label { text: "Zoom sees no microphones"; color: Theme.red; font.pixelSize: Theme.body }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.muted
                font.pixelSize: Theme.caption
                text: "This is Zoom's side; PipeWire may still have inputs. Reconnect audio usually repopulates the list."
            }
            Button {
                objectName: "deviceReconnectAudio"
                visible: list.controller.inMeeting
                text: "Reconnect audio"
                onClicked: list.controller.reconnectAudio()
            }
        }
        Notice {
            objectName: "microphoneMismatch"
            visible: list.status === "ready" && list.controller.microphoneMismatch.length > 0
            text: {
                const system = list.entries.find(e => e.section === 0 && e.device.systemDefault && e.number > 0 && e.number <= 9)
                return list.controller.microphoneMismatch + (system ? " Press " + system.number + "." : "")
            }
        }
        Repeater {
            model: list.entries.filter(e => e.section === 0)
            DeviceRow {
                required property var modelData
                required property int index
                readonly property int entryIndex: index
                Layout.fillWidth: true
                device: modelData.device
                selected: list.isSelected(modelData)
                focusRing: list.activeFocus && list.focusIndex === entryIndex
                keyLabel: modelData.number > 0 && modelData.number <= 9 ? String(modelData.number) : ""
                showMeter: selected
                level: list.controller.selfAudioLevel
                peak: list.controller.selfAudioPeak
                clipping: list.controller.selfAudioClipping
                detail: selected && list.controller.inMeeting && list.controller.micMuted
                        ? "muted in meeting · local meter" : (modelData.device.detail || "")
                onPicked: list.activate(entryIndex)
            }
        }

        SectionHeader { text: "SPEAKER"; range: list.status === "ready" || list.status === "noMicrophones" ? list.sectionRange(1) : "" }
        Label {
            visible: list.status === "starting" || list.status === "unavailable"
            Layout.leftMargin: 14
            text: list.controller.preferredSpeakerName.length ? list.controller.preferredSpeakerName + " · last used" : "Waiting for Zoom audio…"
            color: Theme.muted
            font.pixelSize: Theme.bodySmall
        }
        Repeater {
            model: list.entries.filter(e => e.section === 1)
            DeviceRow {
                required property var modelData
                required property int index
                readonly property int entryIndex: list.micEntries + index
                Layout.fillWidth: true
                device: modelData.device
                expander: modelData.kind === "expand"
                selected: list.isSelected(modelData)
                focusRing: list.activeFocus && list.focusIndex === entryIndex
                keyLabel: expander ? "+" : modelData.number > 0 && modelData.number <= 9 ? String(modelData.number) : ""
                showTest: selected
                testing: selected && list.controller.speakerTestActive
                detail: testing ? "playing local chime · 0:0" + list.testSeconds + " of 0:02" : (modelData.device.detail || "")
                onPicked: list.activate(entryIndex)
                onTestRequested: list.controller.testSpeaker()
            }
        }
        Notice {
            objectName: "speakerTestNote"
            visible: list.testNote.length > 0
            text: list.testNote
            tone: list.testNoteError ? Theme.red : Theme.lightForeground
        }
        Label {
            objectName: "hiddenSpeakers"
            visible: list.controller.hiddenSpeakers.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 12
            Layout.topMargin: 4
            text: "Speakers: " + list.controller.hiddenSpeakers.length + " virtual sink" +
                  (list.controller.hiddenSpeakers.length === 1 ? "" : "s") + " hidden (" + list.controller.hiddenSpeakers.join(", ") + ")"
            elide: Text.ElideRight
            color: Theme.muted
            font.pixelSize: Theme.caption
        }
    }
}
