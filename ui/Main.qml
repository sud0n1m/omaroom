import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom
import "GalleryLayout.js" as GalleryLayout

ApplicationWindow {
    id: window
    property var chatLinkOpener: function(url) { Qt.openUrlExternally(url) }
    property var browserOpener: function(url) { Qt.openUrlExternally(url) }
    property Item selectedChatBody: null
    function copyChatSelection() {
        if (!selectedChatBody || selectedChatBody.selectedText.length === 0) return false
        selectedChatBody.copy()
        return true
    }
    function openChatLink(url) {
        if (/^https?:\/\//i.test(url)) chatLinkOpener(url)
    }
    property bool zoomConfirmed: false
    // Dismiss hides the banner, not the receipt's failure evidence.
    property bool zoomReceiptFailed: false
    Connections {
        target: meetingController
        function onAudioTxChanged() {
            if (meetingController.audioTxVerdict === "Sending") {
                window.zoomConfirmed = true
                window.zoomReceiptFailed = false
            } else if (meetingController.audioTxWarning ||
                       ["NotReaching", "NoAudio", "MuteMismatch"].indexOf(meetingController.audioTxVerdict) >= 0) {
                window.zoomConfirmed = false
                window.zoomReceiptFailed = true
            }
        }
        function onMicMutedChanged() { window.zoomConfirmed = false }
        function onAudioDevicesChanged() { window.zoomConfirmed = false }
        function onMeetingStateChanged() {
            if (!meetingController.inMeeting) {
                window.zoomConfirmed = false
                window.zoomReceiptFailed = false
            }
        }
    }
    property bool renderActive: true
    visible: true
    width: 1440
    height: 900
    minimumWidth: Math.max(360, bottomBar.requiredWidths[4] + 16)
    minimumHeight: 480
    title: "Omaroom"
    color: Theme.background
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    palette {
        window: Theme.background
        windowText: Theme.foreground
        base: Theme.stage
        alternateBase: Theme.card
        text: Theme.foreground
        button: Theme.card
        buttonText: Theme.foreground
        brightText: Theme.brightForeground
        highlight: Theme.accent
        highlightedText: Theme.background
        accent: Theme.accent
        link: Theme.accent
        placeholderText: Theme.muted
        light: Theme.hoverFill
        midlight: Theme.hoverBorder
        mid: Theme.cardBorder
        dark: Theme.stage
        shadow: Theme.tile
        toolTipBase: Theme.popupBackground
        toolTipText: Theme.foreground
        disabled.windowText: Theme.muted
        disabled.buttonText: Theme.muted
        disabled.text: Theme.muted
    }

    ShareSheet {
        anchors.fill: parent
        anchors.topMargin: 60
        anchors.bottomMargin: bottomBar.height
        z: 90
        controller: meetingController
    }

    component ActionButton: Button {
        id: action
        implicitHeight: Math.max(36, contentItem.implicitHeight + 16)
        leftPadding: 12
        rightPadding: 12
        hoverEnabled: true
        Keys.onReturnPressed: clicked()
        Keys.onEnterPressed: clicked()
        background: Rectangle {
            radius: Theme.radius
            color: action.down ? Theme.pressedFill : action.hovered || action.visualFocus ? Theme.hoverFill : Theme.controlFill
            border.color: action.visualFocus ? Theme.accent : action.hovered ? Theme.hoverBorder : Theme.cardBorder
        }
    }

    // Right-pane tab: the active tab uses the theme selection color.
    component PaneTab: Button {
        id: paneTab
        flat: true
        hoverEnabled: true
        background: Rectangle {
            radius: Theme.radius
            color: paneTab.checked ? Theme.selection :
                   paneTab.down ? Theme.pressedFill :
                   paneTab.hovered || paneTab.visualFocus ? Theme.hoverFill : Theme.transparent
            border.width: paneTab.visualFocus ? 1 : 0
            border.color: Theme.accent
        }
    }

    // Line inputs share the control fill, with the accent as focus ring.
    component ThemedField: TextField {
        id: field
        color: Theme.foreground
        implicitHeight: 40
        leftPadding: 12
        rightPadding: 12
        placeholderTextColor: Theme.muted
        selectionColor: Theme.selection
        selectedTextColor: Theme.brightForeground
        background: Rectangle {
            radius: Theme.radius
            color: Theme.controlFill
            border.color: field.activeFocus ? Theme.accent : Theme.cardBorder
        }
    }

    // Bottom hairline for full-width panes; Omarchy pane border token.
    component PaneEdge: Rectangle {
        height: 1
        color: Theme.cardBorder
    }

    property bool textInputFocused: activeFocusItem instanceof TextInput ||
                                    activeFocusItem instanceof TextEdit
    property bool meetingKeysEnabled: meetingController.inMeeting && !textInputFocused && !leaveConfirm && !meetingController.shareSheetOpen
    readonly property bool selfSharing: meetingController.inMeeting && meetingController.selfSharing
    readonly property bool fullShareStage: !meetingController.audioOnly && meetingController.meetingVisible &&
        (meetingController.shareUser !== 0 || (selfSharing && meetingController.selfSharePreview === "full"))
    readonly property bool shareFilmstripTop: meetingController.shareFilmstripPosition === "top"
    property bool galleryView: true
    property int galleryPage: 0
    readonly property bool galleryPaged: gallery.visible && gallery.pageCount > 1
    // Self view (Y): docked mirror while the local tile is off screen.
    readonly property bool selfViewHidden: meetingController.selfViewCollapsed
    readonly property bool smallGallerySelf: meetingController.gallerySelfView === "small" &&
        !window.selfSharing && !window.fullShareStage && window.galleryView &&
        meetingController.participants.some(p => !p.self)
    readonly property bool selfTileOnStage: {
        if (window.fullShareStage) {
            const index = meetingController.participants.findIndex(p => p.self)
            const x = index * (220 + filmstrip.spacing)
            return index >= 0 && x + 220 > filmstrip.contentX &&
                   x < filmstrip.contentX + filmstrip.width - (window.rightPanelOpen && window.panelOverStage ? sidePane.width : 0)
        }
        if (window.selfSharing) return true
        if (window.galleryView) return !window.smallGallerySelf
        return window.participantById(meetingController.speakerStageUser).self === true
    }
    readonly property bool selfViewShown: meetingController.inMeeting && meetingController.meetingVisible &&
        !meetingController.audioOnly && !window.selfSharing && !window.selfTileOnStage
    readonly property bool panelOverStage: body.width < 500 + sidePane.preferredWidth
    property bool rightPanelOpen: false
    property bool panelCreated: false
    onRightPanelOpenChanged: {
        if (rightPanelOpen) panelCreated = true
        if (rightPanelOpen && rightPanelTab === 2 && sidePane.item) sidePane.item.focusDevices()
    }
    property int rightPanelTab: 0
    readonly property bool chatPaneVisible: rightPanelOpen && rightPanelTab === 1 && meetingController.inMeeting
    Binding { target: meetingController; property: "chatVisible"; value: window.chatPaneVisible }
    onChatPaneVisibleChanged: {
        if (sidePane.item) sidePane.item.updateChatFocus()
    }
    property bool leaveConfirm: false
    property bool showingEnded: false
    onLeaveConfirmChanged: {
        if (leaveConfirm) stayButton.forceActiveFocus(Qt.TabFocusReason)
        else stage.forceActiveFocus()
    }
    property bool prejoinMicMuted: true
    property bool prejoinVideoOff: true
    property string toastText: ""
    property string lastAiToast: ""
    // Audio devices: the Mute caret popover (A) in a meeting, the join card
    // block (P) before it, and the Audio pane (R) share DeviceList.
    property bool joinDevicesExpanded: false
    readonly property bool deviceListVisible: devicePopover.opened || prejoinScroll.visible ||
        (rightPanelOpen && rightPanelTab === 2)
    function toggleDevices() {
        if (meetingController.deviceNoticeKey === "D") meetingController.dismissDeviceNotice()
        if (meetingController.inMeeting) {
            if (devicePopover.opened) devicePopover.close()
            else if (Date.now() - devicePopover.closedAt > 250) devicePopover.open()
        } else if (prejoinScroll.visible) {
            joinDevicesExpanded = !joinDevicesExpanded
            if (joinDevicesExpanded) joinDeviceList.forceActiveFocus(Qt.TabFocusReason)
            else joinButton.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    function deviceName(rows, id) {
        for (let i = 0; i < rows.length; ++i) if (rows[i].id === id) return rows[i].displayName
        return ""
    }
    onRightPanelTabChanged: if (rightPanelOpen && rightPanelTab === 2 && sidePane.item) sidePane.item.focusDevices()

    function participantById(id) {
        for (let i = 0; i < meetingController.participants.length; ++i) {
            if (meetingController.participants[i].id === id)
                return meetingController.participants[i]
        }
        return meetingController.participants.length ? meetingController.participants[0] : ({
            id: id, name: "Waiting for video", muted: true, videoOn: false,
            talking: false, handRaised: false, self: false
        })
    }

    function togglePanel(tab) {
        bottomBar.closeMore()
        rightPanelOpen = !rightPanelOpen || rightPanelTab !== tab
        rightPanelTab = tab
    }

    function refreshSignedInForm() {
        if (meetingController.authState === "Signed in") {
            if (meetingController.signedInName.length > 0)
                displayName.text = meetingController.signedInName
            meetingController.checkMeetingOwnership(meetingNumber.text)
        }
    }

    function submitPrejoin() {
        if (joinButton.enabled)
            meetingController.join(meetingNumber.text, passcode.text, displayName.text,
                                   prejoinMicMuted, prejoinVideoOff)
    }

    Timer { id: ownershipDebounce; interval: 600; onTriggered: meetingController.checkMeetingOwnership(meetingNumber.text) }

    function normalizeMeetingInput() {
        ownershipDebounce.stop()
        const parsed = meetingController.parseMeetingInput(meetingNumber.text)
        if (!parsed.valid) {
            meetingController.checkMeetingOwnership(meetingNumber.text)
            return
        }
        meetingNumber.text = parsed.meetingId
        if (parsed.passcode.length > 0)
            passcode.text = parsed.passcode
        meetingController.checkMeetingOwnership(meetingNumber.text)
    }

    Shortcut { context: Qt.ApplicationShortcut; sequence: "Alt+P"; enabled: personalMeetingButton.enabled && prejoinScroll.visible && personalMeetingButton.visible; onActivated: personalMeetingButton.clicked() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Alt+N"; enabled: instantMeetingButton.enabled && prejoinScroll.visible && instantMeetingButton.visible; onActivated: instantMeetingButton.clicked() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Alt+M"; enabled: prejoinScroll.visible && meetingFold.visible; onActivated: meetingFold.clicked() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Alt+R"; enabled: prejoinScroll.visible && meetingController.authState === "Signed in"; onActivated: meetingController.refreshMeetings() }
    Timer { interval: 300000; repeat: true; running: prejoinScroll.visible && meetingController.authState === "Signed in"; onTriggered: meetingController.refreshMeetings() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "R"; enabled: meetingController.canRetry && !window.textInputFocused; onActivated: meetingController.retryMeeting() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Alt+I"; enabled: !meetingController.inMeeting && meetingController.authState !== "Waiting for browser"; onActivated: meetingController.signIn() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "M"; enabled: window.meetingKeysEnabled || meetingController.shareSheetOpen; autoRepeat: false; onActivated: meetingController.toggleMic() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "O"; enabled: window.meetingKeysEnabled; autoRepeat: false; onActivated: meetingController.audioOnly = !meetingController.audioOnly }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "V"; enabled: window.meetingKeysEnabled; autoRepeat: false; onActivated: meetingController.toggleVideo() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "H"; enabled: window.meetingKeysEnabled; autoRepeat: false; onActivated: meetingController.toggleHand() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "S"; enabled: window.meetingKeysEnabled || meetingController.shareSheetOpen; autoRepeat: false; onActivated: meetingController.toggleShare() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "L"; enabled: window.meetingKeysEnabled && window.rightPanelOpen && window.rightPanelTab === 0; autoRepeat: false; onActivated: meetingController.copyMeetingLink() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "P"; enabled: window.meetingKeysEnabled; autoRepeat: false; onActivated: window.togglePanel(0) }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "C"; enabled: window.meetingKeysEnabled; autoRepeat: false; onActivated: window.togglePanel(1) }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Y"; enabled: window.meetingKeysEnabled && window.selfViewShown; autoRepeat: false; onActivated: meetingController.selfViewCollapsed = !meetingController.selfViewCollapsed }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "F"; enabled: window.meetingKeysEnabled && window.fullShareStage; autoRepeat: false; onActivated: meetingController.shareFilmstripPosition = window.shareFilmstripTop ? "bottom" : "top" }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "PgDown"; enabled: window.meetingKeysEnabled && window.galleryPaged; onActivated: window.galleryPage = Math.min(gallery.page + 1, gallery.pageCount - 1) }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "PgUp"; enabled: window.meetingKeysEnabled && window.galleryPaged; onActivated: window.galleryPage = Math.max(gallery.page - 1, 0) }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "G"; enabled: window.meetingKeysEnabled && !window.selfSharing && meetingController.shareUser === 0; autoRepeat: false; onActivated: galleryView = !galleryView }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "A"; enabled: window.meetingKeysEnabled && meetingController.aiCompanionStatus !== "Unavailable"; autoRepeat: false; onActivated: meetingController.toggleAiCompanion() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: ","; enabled: !meetingController.shareSheetOpen && !window.textInputFocused && !window.leaveConfirm; autoRepeat: false; onActivated: window.togglePanel(2) }
    // D, T and U are free letters (M is mute, Esc is Leave). No toast uses Esc.
    Shortcut { context: Qt.ApplicationShortcut; sequence: "D"; enabled: !meetingController.shareSheetOpen && !window.textInputFocused && !window.leaveConfirm && (meetingController.inMeeting || prejoinScroll.visible); autoRepeat: false; onActivated: window.toggleDevices() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "T"; enabled: !meetingController.shareSheetOpen && !window.textInputFocused && !window.leaveConfirm && window.deviceListVisible && meetingController.selectedSpeaker.length > 0; autoRepeat: false; onActivated: meetingController.testSpeaker() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "U"; enabled: !meetingController.shareSheetOpen && !window.textInputFocused && !window.leaveConfirm && meetingController.deviceNoticeKey === "U" && meetingController.deviceNoticeAction.length > 0; autoRepeat: false; onActivated: meetingController.acceptDeviceNotice() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "."; enabled: window.meetingKeysEnabled && bottomBar.presentation >= 2; autoRepeat: false; onActivated: bottomBar.toggleMore() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: [StandardKey.Copy]; enabled: !window.textInputFocused && window.selectedChatBody !== null && window.selectedChatBody.selectedText.length > 0; onActivated: window.copyChatSelection() }
    Shortcut { context: Qt.ApplicationShortcut; sequence: "Escape"; enabled: meetingController.linkConnecting || meetingController.inMeeting || window.rightPanelOpen || devicePopover.opened || (window.joinDevicesExpanded && prejoinScroll.visible); autoRepeat: false; onActivated: {
        if (meetingController.shareSheetOpen) { meetingController.closeShareSheet(); return }
        if (meetingController.linkConnecting) { meetingController.cancelLinkJoin(); return }
        if (devicePopover.opened) {
            devicePopover.close()
        } else if (window.joinDevicesExpanded && prejoinScroll.visible && !meetingController.inMeeting) {
            window.toggleDevices()
        } else if (bottomBar.moreOpen) {
            bottomBar.closeMore()
        } else if (meetingController.sharePickerOpen) {
            meetingController.cancelShare()
        } else if (window.rightPanelOpen && !window.leaveConfirm) {
            window.rightPanelOpen = false
            stage.forceActiveFocus()
        } else window.leaveConfirm = !window.leaveConfirm
    } }

    Connections {
        target: meetingController
        function onMeetingStateChanged() {
            if (meetingController.meetingVisible || meetingController.meetingState === "Connecting") {
                window.showingEnded = false
                endedTimer.stop()
            }
            if (meetingController.meetingState === "Meeting ended" ||
                    meetingController.meetingState === "Unable to join") {
                if (sidePane.item) sidePane.item.clearChat()
                window.toastText = ""
                window.lastAiToast = ""
                toastTimer.stop()
                window.leaveConfirm = false
                window.rightPanelOpen = false
                window.showingEnded = meetingController.meetingState === "Meeting ended"
                if (window.showingEnded && !meetingController.canRetry) endedTimer.restart()
            }
            if (!meetingController.inMeeting) { bottomBar.closeMore(); devicePopover.close() }
            // Hidden pre-join inputs can retain active focus after submission.
            if (meetingController.inMeeting && window.activeFocusItem &&
                    !window.activeFocusItem.visible)
                stage.forceActiveFocus()
        }
        function onAiCompanionChanged() {
            if (!meetingController.inMeeting)
                return
            const text = "AI Companion: " + meetingController.aiCompanionLabel +
                         (meetingController.aiCompanionHint.length > 0 ? " — " + meetingController.aiCompanionHint : "")
            if (text === window.lastAiToast)
                return
            window.lastAiToast = text
            window.toastText = text
            toastTimer.restart()
        }
        function onLinkCopied() { window.toastText = "Link copied"; toastTimer.restart() }
        function onAuthChanged() { window.refreshSignedInForm() }
    }
    Timer {
        id: endedTimer
        interval: 900
        onTriggered: {
            window.showingEnded = false
            meetingNumber.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    Timer {
        id: toastTimer
        interval: 3200
        onTriggered: window.toastText = ""
    }

    Component.onCompleted: {
        if (initialMeetingInput.length > 0) {
            meetingNumber.text = initialMeetingInput
            normalizeMeetingInput()
        }
        // Identity may have completed before the QML Connections existed.
        refreshSignedInForm()
        if (autoJoinDemo && initialMeetingInput.length === 0)
            autoJoinTimer.start()
    }
    Timer {
        id: autoJoinTimer
        interval: 250
        repeat: false
        onTriggered: meetingController.join("123456789", "", "Omarchy User", true, false)
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.background

        ColumnLayout {
            visible: window.renderActive
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 60
                color: Theme.card
                PaneEdge { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom }
                RowLayout {
                    id: topRow
                    // Use normal slot widths (52 receipt, 96 meter + 12 gap) to avoid breakpoint feedback.
                    readonly property bool compact: bottomBar.presentation >= 2 || width < micStatusMeasure.width + 52 + 108 + stateMeasure.width + brand.implicitWidth + 140
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: compact ? 6 : 12
                    Rectangle {
                        width: 9; height: 9; radius: Theme.radius
                        color: meetingController.micMuted ? Theme.red : Theme.green
                    }
                    TextMetrics { id: micStatusMeasure; font: micStatus.font; text: meetingController.micMuted ? "MIC MUTED" : "MIC LIVE" }
                    Label {
                        id: micStatus
                        objectName: "micStatus"
                        text: topRow.compact ? (meetingController.micMuted ? "MUTED" : "LIVE") : (meetingController.micMuted ? "MIC MUTED" : "MIC LIVE")
                        color: meetingController.micMuted ? Theme.red : Theme.green
                        font.pixelSize: Theme.bodySmall
                        font.weight: Font.Bold
                        font.letterSpacing: 1.2
                    }
                    AudioLevelMeter {
                        objectName: "selfMicMeter"
                        level: meetingController.selfAudioLevel
                        peak: meetingController.selfAudioPeak
                        clipping: meetingController.selfAudioClipping
                        Layout.minimumWidth: topRow.compact ? 40 : 96
                        Layout.preferredWidth: topRow.compact ? 40 : 96
                        height: 8
                        meterColor: meetingController.micMuted ? Theme.red : Theme.green
                    }
                    RowLayout {
                        id: zoomReceipt
                        objectName: "zoomReceipt"
                        readonly property string status: !meetingController.inMeeting ? "none"
                            : meetingController.micMuted ? "muted"
                            : meetingController.audioTxWarning || window.zoomReceiptFailed ||
                              ["NotReaching", "NoAudio", "MuteMismatch"].indexOf(meetingController.audioTxVerdict) >= 0 ? "fail"
                            : window.zoomConfirmed ? "ok" : "pending"
                        readonly property color tone: status === "fail" ? Theme.red : status === "ok" ? Theme.green : Theme.darkForeground
                        visible: meetingController.inMeeting
                        spacing: 4
                        Layout.minimumWidth: topRow.compact ? 10 : 52
                        Layout.preferredWidth: topRow.compact ? 10 : 52
                        Layout.maximumWidth: topRow.compact ? 10 : 52
                        Accessible.name: status === "ok" ? "Zoom is receiving your microphone"
                            : status === "fail" ? "Zoom isn't getting your microphone"
                            : status === "pending" ? "Waiting for Zoom to receive your microphone" : ""
                        Label {
                            objectName: "zoomReceiptGlyph"
                            opacity: zoomReceipt.status === "muted" ? 0 : 1
                            text: zoomReceipt.status === "ok" ? "✓" : zoomReceipt.status === "fail" ? "✕" : "○"
                            color: zoomReceipt.tone
                            font.pixelSize: Theme.body
                            font.weight: Font.Bold
                        }
                        Label {
                            objectName: "zoomReceiptLabel"
                            visible: !topRow.compact
                            opacity: zoomReceipt.status === "muted" ? 0 : 1
                            text: "ZOOM"
                            color: zoomReceipt.tone
                            font.pixelSize: Theme.bodySmall
                            font.weight: Font.Bold
                            font.letterSpacing: 1.2
                        }
                    }
                    Rectangle { width: 1; height: 22; color: Theme.cardBorder }
                    ActionButton {
                        objectName: "sharingBanner"
                        visible: (meetingController.sharing || meetingController.shareSoundActive) && !meetingController.sharePickerOpen
                        Layout.maximumWidth: Math.max(130, window.width * 0.35)
                        text: (meetingController.shareSoundError ? "■ SOUND ERROR  " : meetingController.sharing ? "■ SHARING  " : "♪ MIC MIX  ") +
                            (meetingController.shareSoundError ? meetingController.shareSoundNote : meetingController.shareChipSummary)
                        readonly property color soundColor: meetingController.shareSoundError ? Theme.red : meetingController.shareSoundActive && !meetingController.shareSoundReady ? Theme.yellow : Theme.green
                        palette.buttonText: soundColor
                        contentItem: RowLayout {
                            Label { Layout.fillWidth: true; text: parent.parent.text; elide: Text.ElideRight; color: parent.parent.soundColor; font.pixelSize: Theme.caption }
                            Column { spacing: 3; AudioLevelMeter { width: 48; height: 4; level: meetingController.shareSoundLeft; meterColor: Theme.magenta } AudioLevelMeter { width: 48; height: 4; level: meetingController.shareSoundRight; meterColor: Theme.magenta } }
                        }
                        onClicked: meetingController.toggleShare()
                    }
                    TextMetrics { id: stateMeasure; font.family: Theme.fontFamily; font.pixelSize: Theme.body; text: meetingController.meetingState }
                    Label {
                        objectName: "stateStatus"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        elide: Text.ElideRight
                        text: topRow.compact ? (meetingController.inMeeting ? "Meeting" : meetingController.meetingState === "Ready to join" ? "Ready" : meetingController.meetingState.replace(" meeting", "")) : meetingController.meetingState
                        color: Theme.lightForeground
                        font.pixelSize: Theme.body
                    }
                    Item { Layout.fillWidth: true }
                    PaneTab {
                        onClicked: window.galleryView = !window.galleryView
                        text: topRow.compact ? "G" : galleryView ? "Gallery  G" : "Speaker  G"
                        visible: meetingController.inMeeting && !window.selfSharing && meetingController.shareUser === 0
                        font.pixelSize: Theme.bodySmall
                    }
                    Label {
                        id: brand
                        visible: !topRow.compact
                        text: "Omaroom"
                        color: Theme.foreground
                        font.pixelSize: Theme.title
                        font.weight: Font.DemiBold
                    }

                }
            }

            Item {
                id: body
                Layout.fillWidth: true
                Layout.fillHeight: true

                Rectangle {
                    id: stage
                    readonly property real contentTop: audioTxBanner.visible ? audioTxBanner.y + audioTxBanner.height + 12 : waitingStrip.visible ? waitingStrip.y + waitingStrip.height + 12 : 18
                    color: Theme.stage
                    objectName: "stage"
                    anchors.fill: parent
                    anchors.rightMargin: window.rightPanelOpen && !window.panelOverStage ? sidePane.width : 0

                    Rectangle {
                        id: audioTxBanner
                        objectName: "audioTxBanner"
                        anchors.top: waitingStrip.visible ? waitingStrip.bottom : parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 18
                        visible: meetingController.audioTxWarning
                        height: txColumn.implicitHeight + 24
                        color: Theme.card
                        border.color: Theme.error
                        radius: 0
                        ColumnLayout {
                            id: txColumn
                            anchors.fill: parent
                            anchors.margins: 12
                            Label {
                                text: "Zoom isn't getting your microphone"
                                color: Theme.error
                                font.bold: true
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 8
                                ActionButton { objectName: "reconnectAudioButton"; text: "Reconnect audio"; onClicked: meetingController.reconnectAudio() }
                                ActionButton { objectName: "chooseTxMicrophoneButton"; text: "Choose microphone · D"; onClicked: if (!devicePopover.opened) window.toggleDevices() }
                                ActionButton { objectName: "dismissAudioTxButton"; text: "Dismiss"; onClicked: meetingController.dismissAudioTx() }
                            }
                        }
                    }

                    Rectangle {
                        id: waitingStrip
                        objectName: "waitingStrip"
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: 18
                        visible: meetingController.inMeeting && meetingController.localIsHost && meetingController.waitingRoom.length > 0
                        height: visible ? waitingColumn.implicitHeight + 20 : 0
                        color: Theme.card
                        border.color: Theme.cardBorder
                        radius: Theme.radius
                        ColumnLayout {
                            id: waitingColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 10
                            spacing: 4
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    text: "Waiting room (" + meetingController.waitingRoom.length + ")"
                                    color: Theme.foreground
                                    font.pixelSize: Theme.body
                                    font.weight: Font.DemiBold
                                }
                                Item { Layout.fillWidth: true }
                                CheckBox {
                                    objectName: "autoAdmitToggle"
                                    text: "Auto-admit · Space"
                                    checked: meetingController.autoAdmit
                                    onToggled: meetingController.autoAdmit = checked
                                }
                                ActionButton {
                                    objectName: "admitAllButton"
                                    text: "Admit all · ↵"
                                    enabled: meetingController.waitingRoom.length > 0
                                    onClicked: meetingController.admitAll()
                                }
                            }
                            ListView {
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(contentHeight, 132)
                                clip: true
                                model: meetingController.waitingRoom
                                delegate: RowLayout {
                                    required property var modelData
                                    width: ListView.view.width
                                    height: 44
                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.name
                                        elide: Text.ElideRight
                                        color: Theme.foreground
                                        font.pixelSize: Theme.body
                                    }
                                    ActionButton {
                                        objectName: "admitButton"
                                        text: "Admit · ↵"
                                        onClicked: meetingController.admit(modelData.id)
                                    }
                                }
                            }
                        }
                    }

                    Item {
                        id: gallery
                        objectName: "participantGallery"
                        anchors.fill: parent
                        anchors.margins: 12
                        anchors.topMargin: stage.contentTop === 18 ? 12 : stage.contentTop
                        property real spacing: 8
                        readonly property var allPeople: GalleryLayout.galleryPeople(meetingController.participants, window.smallGallerySelf)
                        readonly property int perPage: meetingController.mediaSettings.galleryTiles || 25
                        readonly property int pageCount: GalleryLayout.pageCount(allPeople.length, perPage)
                        readonly property int page: Math.min(window.galleryPage, pageCount - 1)
                        // Off-page tiles are invisible, so their video is unsubscribed.
                        readonly property var people: GalleryLayout.galleryPage(allPeople, page, perPage)
                        readonly property int count: people.length
                        readonly property real availableWidth: Math.max(0, width - (window.smallGallerySelf && window.rightPanelOpen && window.panelOverStage ? sidePane.width : 0))
                        readonly property var cornerDock: ({x: availableWidth - selfViewDock.cornerWidth - 18,
                            y: height - selfViewDock.cornerHeight - 18,
                            width: selfViewDock.cornerWidth, height: selfViewDock.cornerHeight})
                        readonly property var fit: window.smallGallerySelf && window.selfViewShown ?
                            GalleryLayout.fitSmallSelf(count, availableWidth, height, spacing, 16 / 9, cornerDock, window.selfViewHidden) :
                            GalleryLayout.placedGrid(count, availableWidth, height, spacing, 16 / 9)
                        readonly property int columns: fit.columns
                        readonly property int rows: fit.rows
                        visible: meetingController.meetingVisible && !window.fullShareStage && (window.selfSharing || window.galleryView)
                        Repeater {
                            model: meetingController.participantModel
                            FrameTile {
                                required property var modelData
                                required property int index
                                participant: modelData
                                exposed: !window.leaveConfirm && (!window.rightPanelOpen || !window.panelOverStage || x + gallery.x < stage.width - sidePane.width)
                                readonly property int fittedIndex: gallery.people.findIndex(p => p.id === modelData.id)
                                readonly property var rect: fittedIndex >= 0 ? gallery.fit.tiles[fittedIndex] : null
                                visible: rect !== null && rect !== undefined
                                width: rect ? rect.width : 0
                                height: rect ? rect.height : 0
                                x: rect ? rect.x : 0
                                y: rect ? rect.y : 0
                            }
                        }
                        Rectangle {
                            objectName: "galleryPageIndicator"
                            visible: gallery.pageCount > 1
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            height: 28
                            width: pageLabel.implicitWidth + 24
                            color: Theme.alpha(Theme.background, 0.85)
                            border.color: Theme.cardBorder
                            Label {
                                id: pageLabel
                                anchors.centerIn: parent
                                text: "Page " + (gallery.page + 1) + " / " + gallery.pageCount + " · " + gallery.allPeople.length + " people · PgUp/PgDn"
                                color: Theme.foreground
                                font.pixelSize: Theme.caption
                            }
                        }
                    }

                    FrameTile {
                        objectName: "speakerStage"
                        anchors.fill: parent
                        anchors.margins: 18
                        anchors.topMargin: stage.contentTop
                        visible: meetingController.meetingVisible && !window.fullShareStage && !window.selfSharing && !window.galleryView
                        exposed: !window.leaveConfirm
                        participant: window.participantById(meetingController.speakerStageUser)
                    }

                    Item {
                        objectName: "fullShareLayout"
                        anchors.fill: parent
                        anchors.margins: 18
                        anchors.topMargin: stage.contentTop
                        visible: window.fullShareStage
                        Loader {
                            objectName: "shareStage"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: window.shareFilmstripTop ? filmstrip.bottom : parent.top
                            anchors.bottom: window.shareFilmstripTop ? parent.bottom : filmstrip.top
                            anchors.topMargin: window.shareFilmstripTop ? 12 : 0
                            anchors.bottomMargin: window.shareFilmstripTop ? 0 : 12
                            active: window.fullShareStage
                            sourceComponent: FrameTile {
                                participant: window.participantById(meetingController.shareUser || meetingController.selfUser)
                                streamKind: 1
                            }
                        }
                        ListView {
                            id: filmstrip
                            objectName: "shareFilmstrip"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            y: window.shareFilmstripTop ? 0 : parent.height - height
                            height: 130
                            orientation: ListView.Horizontal
                            spacing: 10
                            clip: true
                            model: meetingController.participantModel
                            delegate: FrameTile {
                                required property var modelData
                                participant: modelData
                                compact: true
                                exposed: !window.leaveConfirm && x + width > filmstrip.contentX && x < filmstrip.contentX + filmstrip.width - (window.rightPanelOpen && window.panelOverStage ? sidePane.width : 0)
                                width: 220
                                height: 124
                            }
                        }
                    }

                    Loader {
                        objectName: "selfShareThumbnail"
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 30
                        width: Math.min(260, parent.width * 0.3)
                        height: width * 9 / 16 + 28
                        active: !meetingController.audioOnly && window.selfSharing && meetingController.selfSharePreview === "thumbnail"
                        visible: active
                        sourceComponent: FrameTile {
                            participant: window.participantById(meetingController.selfUser)
                            streamKind: 1
                            compact: true
                        }
                    }

                    SelfView {
                        id: selfViewDock
                        objectName: "selfView"
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        readonly property real cornerWidth: collapsed ? collapsedWidth : Math.min(304, Math.max(200, stage.width * 0.24),
                            Math.max(0, stage.width - (window.rightPanelOpen && window.panelOverStage ? sidePane.width : 0) - 60))
                        readonly property real cornerHeight: collapsed ? collapsedHeight : Math.round(cornerWidth * 9 / 16) + 32
                        readonly property var galleryDock: window.smallGallerySelf ? gallery.fit.dock : null
                        slotMode: window.smallGallerySelf && gallery.fit.kind === "slot"
                        anchors.rightMargin: galleryDock ? stage.width - gallery.x - galleryDock.x - galleryDock.width :
                            30 + (window.rightPanelOpen && window.panelOverStage ? sidePane.width : 0)
                        // Share/speaker positions remain independent of gallery docking.
                        anchors.bottomMargin: galleryDock ? stage.height - gallery.y - galleryDock.y - galleryDock.height :
                            window.fullShareStage && !window.shareFilmstripTop ? 18 + filmstrip.height + 12 + 12 : 30
                        width: galleryDock ? galleryDock.width : cornerWidth
                        height: galleryDock ? galleryDock.height : implicitHeight
                        visible: window.selfViewShown
                        exposed: !window.leaveConfirm
                        collapsed: window.selfViewHidden
                        name: window.participantById(meetingController.selfUser).name || ""
                        onToggleRequested: meetingController.selfViewCollapsed = !meetingController.selfViewCollapsed
                        onCameraSettingsRequested: if (!window.rightPanelOpen || window.rightPanelTab !== 2) window.togglePanel(2)
                    }

                    ScrollView {
                        id: prejoinScroll
                        anchors.centerIn: parent
                        width: Math.min(1060, parent.width - 48)
                        height: parent.height - 48
                        clip: true
                        contentWidth: availableWidth
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                        readonly property bool stacked: availableWidth < joinCard.implicitWidth + startCard.implicitWidth + prejoinCards.columnSpacing
                        objectName: "prejoinPane"
                        onVisibleChanged: meetingController.setSdkMicTest(visible)
                        visible: !meetingController.meetingVisible && !window.showingEnded &&
                                 (meetingController.linkConnecting || meetingController.meetingState === "Ready to join" ||
                                  meetingController.meetingState === "Meeting ended" ||
                                  meetingController.meetingState === "Unable to join")
                        GridLayout {
                            id: prejoinCards
                            width: prejoinScroll.availableWidth
                            height: prejoinScroll.stacked ? implicitHeight : Math.max(implicitHeight, prejoinScroll.availableHeight)
                            columns: prejoinScroll.stacked ? 1 : 2
                            columnSpacing: 24
                            rowSpacing: 24
                    Rectangle {
                        id: joinCard
                        objectName: "joinCard"
                        implicitWidth: Math.max(mutedOption.implicitWidth + cameraOption.implicitWidth + mediaOptions.columnSpacing, joinTitle.implicitWidth) + 48
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: 480
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredHeight: prejoinColumn.implicitHeight + 48
                        radius: Theme.radius
                        color: Theme.card
                        border.color: Theme.cardBorder
                        Column {
                            id: prejoinColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 24
                            spacing: 14
                            Label {
                                id: joinTitle
                                text: "Join a meeting"
                                color: Theme.foreground
                                font.pixelSize: Theme.display
                                font.weight: Font.DemiBold
                            }
                            Label {
                                objectName: "linkJoinProgress"
                                width: parent.width
                                visible: meetingController.linkConnecting
                                text: meetingController.stateDetail + " · Escape to cancel"
                                color: Theme.lightForeground
                                wrapMode: Text.WordWrap
                            }
                            Rectangle {
                                width: parent.width
                                height: authRow.implicitHeight + 20
                                radius: Theme.radius
                                color: Theme.controlFill
                                border.color: Theme.cardBorder
                                RowLayout {
                                    id: authRow
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 10
                                    spacing: 10
                                    Rectangle {
                                        width: 8
                                        height: 8
                                        radius: Theme.radius
                                        color: meetingController.authState === "Signed in" ? Theme.green :
                                               meetingController.authState === "Waiting for browser" ? Theme.yellow : Theme.muted
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 1
                                        Label {
                                            text: meetingController.authState === "Signed in" ?
                                                      meetingController.signedInName : meetingController.authState
                                            color: Theme.foreground
                                            font.pixelSize: Theme.body
                                            font.weight: Font.DemiBold
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            visible: meetingController.authState === "Waiting for browser" ||
                                                     meetingController.authDetail.length > 0
                                            text: meetingController.authDetail
                                            color: meetingController.authState === "Signed out" ? Theme.red : Theme.lightForeground
                                            font.pixelSize: Theme.caption
                                            elide: Text.ElideRight
                                        }
                                    }
                                    ActionButton {
                                        visible: meetingController.authState !== "Signed in"
                                        text: meetingController.authState === "Waiting for browser" ? "Waiting…" : "Sign in · Alt+I"
                                        enabled: meetingController.authState !== "Waiting for browser"
                                        onClicked: meetingController.signIn()
                                    }
                                }
                            }
                            Label {
                                width: parent.width
                                visible: meetingController.meetingState === "Unable to join"
                                text: meetingController.stateDetail
                                color: Theme.red
                                wrapMode: Text.WordWrap
                                font.pixelSize: Theme.body
                            }
                            ThemedField {
                                id: meetingNumber
                                objectName: "meetingNumber"
                                onAccepted: window.submitPrejoin()
                                width: parent.width
                                placeholderText: "Meeting ID or Zoom link"
                                text: ""
                                onTextEdited: {
                                    meetingController.checkMeetingOwnership("")
                                    ownershipDebounce.restart()
                                }
                                inputMethodHints: Qt.ImhNoPredictiveText
                                onEditingFinished: window.normalizeMeetingInput()
                            }
                            Label {
                                width: parent.width
                                visible: meetingController.authState === "Signed in" &&
                                         meetingController.meetingOwnership.length > 0
                                objectName: "ownershipBadge"
                                text: meetingController.meetingOwnership
                                color: meetingController.meetingOwnership === "You host this meeting" ?
                                           Theme.blue : Theme.lightForeground
                                font.pixelSize: Theme.bodySmall
                                wrapMode: Text.WordWrap
                            }
                            ActionButton {
                                objectName: "openInBrowserButton"
                                visible: meetingController.browserJoinUrl.length > 0
                                text: "Open in browser"
                                onClicked: window.browserOpener(meetingController.browserJoinUrl)
                            }
                            Row {
                                width: parent.width
                                spacing: 10
                                ThemedField {
                                    id: passcode
                                    objectName: "passcode"
                                    onAccepted: window.submitPrejoin()
                                    width: (parent.width - 10) / 2
                                    placeholderText: "Passcode"
                                    echoMode: TextInput.Password
                                }
                                ThemedField {
                                    id: displayName
                                    objectName: "displayName"
                                    onAccepted: window.submitPrejoin()
                                    width: (parent.width - 10) / 2
                                    placeholderText: "Your name"
                                    text: "Omarchy User"
                                }
                            }
                            // P: what Zoom will use, chosen before walking in. The mic
                            // meter is the local PipeWire stream ("local"): there is
                            // no SDK mic test on Linux 7.1.5.
                            Column {
                                id: joinDevices
                                objectName: "joinDevices"
                                width: parent.width
                                spacing: 6
                                readonly property bool starting: meetingController.audioDeviceStatus === "starting" || meetingController.audioDeviceStatus === "unavailable"
                                RowLayout {
                                    width: parent.width
                                    Label { text: "Devices"; color: Theme.lightForeground; font.pixelSize: Theme.bodySmall }
                                    Item { Layout.fillWidth: true }
                                    Label { text: "D"; color: Theme.muted; font.pixelSize: Theme.caption }
                                }
                                component SummaryRow: Rectangle {
                                    id: summary
                                    property string glyph
                                    property string name
                                    property alias trailing: trailingSlot.data
                                    property alias below: belowSlot.data
                                    width: parent ? parent.width : 0
                                    implicitHeight: summaryColumn.implicitHeight + 16
                                    radius: 0
                                    color: Theme.controlFill
                                    border.color: summaryMouse.containsMouse ? Theme.hoverBorder : Theme.cardBorder
                                    opacity: joinDevices.starting ? 0.6 : 1
                                    MouseArea { id: summaryMouse; anchors.fill: parent; hoverEnabled: true; onClicked: window.toggleDevices() }
                                    ColumnLayout {
                                        id: summaryColumn
                                        anchors.left: parent.left; anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: 12; anchors.rightMargin: 10
                                        spacing: 6
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 10
                                            Label { text: summary.glyph; color: Theme.lightForeground; font.pixelSize: Theme.body }
                                            Label { Layout.fillWidth: true; text: summary.name; textFormat: Text.PlainText; elide: Text.ElideRight; color: joinDevices.starting ? Theme.muted : Theme.foreground; font.pixelSize: Theme.body }
                                            RowLayout { id: trailingSlot; spacing: 8 }
                                            Label { text: joinDevices.starting ? "…" : "▾"; color: Theme.muted; font.pixelSize: Theme.caption }
                                        }
                                        ColumnLayout { id: belowSlot; Layout.fillWidth: true; visible: children.length > 0 }
                                    }
                                }
                                SummaryRow {
                                    objectName: "joinMicSummary"
                                    visible: !window.joinDevicesExpanded
                                    glyph: "󰍬"
                                    name: joinDevices.starting
                                          ? (meetingController.preferredMicrophoneName.length ? meetingController.preferredMicrophoneName : "Zoom default") + " · last used"
                                          : window.deviceName(meetingController.microphones, meetingController.selectedMicrophone) || "No microphone"
                                    trailing: Label { visible: !joinDevices.starting; text: "local"; color: Theme.muted; font.pixelSize: Theme.caption }
                                    below: AudioLevelMeter {
                                        objectName: "joinMicMeter"
                                        visible: !joinDevices.starting
                                        Layout.fillWidth: true
                                        implicitHeight: 3
                                        level: meetingController.selfAudioLevel
                                        peak: meetingController.selfAudioPeak
                                        clipping: meetingController.selfAudioClipping
                                    }
                                }
                                SummaryRow {
                                    objectName: "joinSpeakerSummary"
                                    visible: !window.joinDevicesExpanded
                                    glyph: "󰕾"
                                    name: joinDevices.starting
                                          ? (meetingController.preferredSpeakerName.length ? meetingController.preferredSpeakerName : "Zoom default") + " · last used"
                                          : window.deviceName(meetingController.speakers, meetingController.selectedSpeaker) || "No speaker"
                                    trailing: Button {
                                        id: joinTestButton
                                        objectName: "joinSpeakerTest"
                                        visible: !joinDevices.starting && meetingController.selectedSpeaker.length > 0
                                        text: meetingController.speakerTestActive ? "■ Stop   T" : "▶ Test   T"
                                        focusPolicy: Qt.NoFocus
                                        hoverEnabled: true
                                        padding: 4; leftPadding: 8; rightPadding: 8
                                        font.pixelSize: Theme.caption
                                        contentItem: Label { text: joinTestButton.text; color: Theme.foreground; font: joinTestButton.font }
                                        background: Rectangle { radius: 0; color: joinTestButton.hovered ? Theme.hoverFill : Theme.controlFill; border.color: Theme.cardBorder }
                                        onClicked: meetingController.testSpeaker()
                                    }
                                }
                                Label {
                                    objectName: "joinDevicesStarting"
                                    width: parent.width
                                    visible: joinDevices.starting
                                    text: meetingController.audioDeviceStatus === "unavailable"
                                          ? "Zoom audio is unavailable, so devices cannot be listed."
                                          : "Starting Zoom audio… lists appear when the SDK is ready. Join now and Omaroom applies your last choice."
                                    color: meetingController.audioDeviceStatus === "unavailable" ? Theme.red : Theme.yellow
                                    font.pixelSize: Theme.bodySmall
                                    wrapMode: Text.Wrap
                                }
                                Rectangle {
                                    objectName: "joinDeviceLists"
                                    visible: window.joinDevicesExpanded
                                    width: parent.width
                                    implicitHeight: joinDeviceList.implicitHeight + 12
                                    height: implicitHeight
                                    radius: 0
                                    color: Theme.card
                                    border.color: joinDeviceList.activeFocus ? Theme.accent : Theme.cardBorder
                                    DeviceList {
                                        id: joinDeviceList
                                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                                        anchors.margins: 1
                                        anchors.topMargin: 4
                                        controller: meetingController
                                        maxSpeakers: 2
                                        tabSwitchesSections: false
                                        onTabOut: backwards => backwards ? displayName.forceActiveFocus(Qt.BacktabFocusReason) : joinButton.forceActiveFocus(Qt.TabFocusReason)
                                    }
                                }
                            }
                            GridLayout {
                                id: mediaOptions
                                width: parent.width
                                columns: width < mutedOption.implicitWidth + cameraOption.implicitWidth + columnSpacing ? 1 : 2
                                CheckBox { id: mutedOption; objectName: "joinMuted"; text: "Muted · Space"; checked: window.prejoinMicMuted; onToggled: window.prejoinMicMuted = checked }
                                CheckBox { id: cameraOption; objectName: "cameraOff"; text: "Camera off · Space"; checked: window.prejoinVideoOff; onToggled: window.prejoinVideoOff = checked }
                            }
                            ActionButton {
                                    width: parent.width
                                    id: joinButton
                                    objectName: "joinButton"
                                    text: "Join · ↵"
                                    enabled: meetingNumber.text.length > 0 && displayName.text.length > 0 &&
                                             meetingController.backendAvailable && !meetingController.linkConnecting
                                    onClicked: window.submitPrejoin()
                                    Keys.onReturnPressed: window.submitPrejoin()
                                    Keys.onEnterPressed: window.submitPrejoin()
                            }
                        }
                    }

                    Rectangle {
                        id: startCard
                        implicitWidth: personalMeetingButton.implicitWidth + 48
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredWidth: 480
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredHeight: prejoinScroll.stacked ? startColumn.implicitHeight + 48 : meetingController.meetingsExpanded
                            ? prejoinScroll.availableHeight : Math.min(prejoinScroll.availableHeight, startColumn.implicitHeight + 48)
                        objectName: "startMeetingPanel"
                        color: Theme.card
                        border.color: Theme.cardBorder
                        radius: Theme.radius
                        ColumnLayout {
                            id: startColumn
                            anchors.fill: parent
                            anchors.margins: 24
                            spacing: 16
                            Label { text: "Start a meeting"; color: Theme.foreground; font.pixelSize: Theme.display; font.weight: Font.DemiBold }
                            Label {
                                Layout.fillWidth: true
                                text: meetingController.authState === "Signed in" ? "Your upcoming meetings" : "Sign in to see upcoming meetings and host your own."
                                color: Theme.lightForeground
                                font.pixelSize: Theme.body
                                wrapMode: Text.Wrap
                            }
                            ActionButton {
                                visible: meetingController.authState !== "Signed in"
                                text: meetingController.authState === "Waiting for browser" ? "Waiting for browser…" : "Sign in · Alt+I"
                                enabled: meetingController.authState !== "Waiting for browser"
                                onClicked: meetingController.signIn()
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: meetingsNotice.implicitHeight + 24
                                visible: meetingController.meetingsDetail.length > 0
                                radius: Theme.radius
                                color: Theme.alpha(Theme.yellow, 0.08)
                                border.color: Theme.yellow
                                ColumnLayout {
                                    id: meetingsNotice
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 12
                                    Label {
                                        Layout.fillWidth: true
                                        text: meetingController.needsReconsent ? "Needs re-consent · Sign in again to allow meeting access." : meetingController.meetingsDetail
                                        color: Theme.yellow
                                        font.pixelSize: Theme.body
                                        wrapMode: Text.Wrap
                                    }
                                    ActionButton {
                                        visible: meetingController.needsReconsent
                                        text: "Sign in again · Alt+I"
                                        enabled: meetingController.authState !== "Waiting for browser"
                                        onClicked: meetingController.signIn()
                                    }
                                }
                            }
                            Label {
                                visible: meetingController.meetingsUpdating || (meetingController.authState === "Signed in" && meetingController.upcomingMeetings.length === 0 && meetingController.meetingsDetail.length === 0)
                                text: meetingController.meetingsUpdating ? "Updating…" : "No upcoming meetings"
                                color: Theme.muted
                                font.pixelSize: Theme.body
                            }
                            ScrollView {
                                id: meetingsScroll
                                objectName: "meetingsScroll"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.minimumHeight: 0
                                Layout.preferredHeight: meetingRows.implicitHeight
                                clip: true
                                contentWidth: availableWidth
                                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                                ColumnLayout {
                                    id: meetingRows
                                    width: meetingsScroll.availableWidth
                                    spacing: 8
                            Repeater {
                                model: meetingController.authState === "Signed in" ? meetingController.upcomingMeetings : []
                                onItemAdded: Qt.callLater(() => { if (prejoinScroll.visible) meetingController.meetingsListShown(window) })
                                delegate: Rectangle {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    implicitHeight: meetingRow.implicitHeight + 24
                                    radius: Theme.radius
                                    color: Theme.card
                                    border.color: Theme.cardBorder
                                    RowLayout {
                                        id: meetingRow
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 12
                                        spacing: 12
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Label { Layout.fillWidth: true; text: modelData.topic; textFormat: Text.PlainText; elide: Text.ElideRight; color: Theme.foreground; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
                                            Label { text: modelData.relativeTime; color: Theme.cyan; font.pixelSize: Theme.bodySmall }
                                            Label { Layout.fillWidth: true; text: modelData.absoluteTime; wrapMode: Text.Wrap; color: Theme.lightForeground; font.pixelSize: Theme.caption }
                                            RoleTag { role: modelData.owned ? "Host" : "" }
                                        }
                                        ActionButton {
                                            text: modelData.owned ? "Start · ↵" : "Join · ↵"
                                            enabled: displayName.text.trim().length > 0
                                            onClicked: meetingController.startListedMeeting(modelData.id, displayName.text, window.prejoinMicMuted, window.prejoinVideoOff)
                                        }
                                    }
                                }
                            }
                                }
                            }
                            ActionButton {
                                id: meetingFold
                                objectName: "meetingFold"
                                Layout.fillWidth: true
                                visible: meetingController.authState === "Signed in" && meetingController.hasMoreMeetings
                                text: meetingController.meetingsExpanded ? "Show less · Alt+M" : "Show more · Alt+M"
                                onClicked: {
                                    meetingController.meetingsExpanded = !meetingController.meetingsExpanded
                                    meetingsScroll.contentItem.contentY = 0
                                }
                            }
                            PaneEdge { Layout.fillWidth: true; visible: meetingController.authState === "Signed in" }
                            ActionButton {
                                id: personalMeetingButton
                                objectName: "personalMeetingButton"
                                Layout.fillWidth: true
                                visible: meetingController.authState === "Signed in"
                                text: "Start my personal meeting · Alt+P"
                                enabled: meetingController.personalMeetingId.length > 0 && displayName.text.trim().length > 0
                                onClicked: meetingController.startPersonalMeeting(displayName.text, window.prejoinMicMuted, window.prejoinVideoOff)
                            }
                            ActionButton {
                                id: instantMeetingButton
                                objectName: "instantMeetingButton"
                                Layout.fillWidth: true
                                visible: meetingController.authState === "Signed in"
                                text: "New instant meeting · Alt+N"
                                enabled: !meetingController.meetingsBusy && !meetingController.needsReconsent && displayName.text.trim().length > 0
                                onClicked: meetingController.startInstantMeeting(displayName.text, window.prejoinMicMuted, window.prejoinVideoOff)
                            }
                            ActionButton {
                                visible: meetingController.authState === "Signed in"
                                text: "Refresh · Alt+R"
                                enabled: !meetingController.meetingsBusy
                                onClicked: meetingController.refreshMeetings()
                            }
                        }
                    }
                        }
                    }

                    Rectangle {
                        anchors.centerIn: parent
                        width: Math.min(440, parent.width - 48)
                        height: stateColumn.implicitHeight + 48
                        radius: Theme.radius
                        color: Theme.card
                        border.color: Theme.cardBorder
                        objectName: "meetingStatePane"
                        visible: window.showingEnded || (!meetingController.linkConnecting && !meetingController.meetingVisible &&
                                 meetingController.meetingState !== "Ready to join" &&
                                 meetingController.meetingState !== "Meeting ended" &&
                                 meetingController.meetingState !== "Unable to join")
                        Column {
                            id: stateColumn
                            anchors.centerIn: parent
                            width: parent.width - 48
                            spacing: 12
                            Label { width: parent.width; text: meetingController.meetingState; color: window.showingEnded ? Theme.foreground : Theme.yellow; font.pixelSize: Theme.heading; font.weight: Font.DemiBold; wrapMode: Text.Wrap }
                            Label { width: parent.width; text: meetingController.stateDetail; color: Theme.lightForeground; font.pixelSize: Theme.body; wrapMode: Text.Wrap }
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: Theme.alpha(Theme.background, 0.86)
                        visible: window.leaveConfirm
                        z: 20
                        Rectangle {
                            anchors.centerIn: parent
                            width: 400
                            height: 180
                            radius: Theme.radius
                            color: Theme.popupBackground
                            border.color: Theme.cardBorder
                            Column {
                                anchors.centerIn: parent
                                spacing: 20
                                Label { anchors.horizontalCenter: parent.horizontalCenter; text: "Leave this meeting?"; color: Theme.foreground; font.pixelSize: Theme.display; font.weight: Font.DemiBold }
                                Row {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    spacing: 12
                                    ActionButton {
                                        id: stayButton
                                        objectName: "stayButton"
                                        text: "Stay · Esc"
                                        KeyNavigation.priority: KeyNavigation.BeforeItem
                                        KeyNavigation.tab: leaveButton
                                        KeyNavigation.backtab: leaveButton
                                        Keys.onReturnPressed: clicked()
                                        Keys.onEnterPressed: clicked()
                                        onClicked: window.leaveConfirm = false
                                    }
                                    ActionButton {
                                        id: leaveButton
                                        objectName: "leaveButton"
                                        text: "Leave · ↵"
                                        palette.buttonText: Theme.red
                                        KeyNavigation.priority: KeyNavigation.BeforeItem
                                        KeyNavigation.tab: stayButton
                                        KeyNavigation.backtab: stayButton
                                        Keys.onReturnPressed: clicked()
                                        Keys.onEnterPressed: clicked()
                                        onClicked: { window.leaveConfirm = false; meetingController.leave() }
                                    }
                                }
                            }
                        }
                    }
                }

                Loader {
                    id: sidePane
                    active: window.panelCreated
                    onLoaded: { item.updateChatFocus(); item.focusDevices() }
                    readonly property real preferredWidth: 380
                    width: Math.min(preferredWidth, parent.width)
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    z: 10
                    visible: window.rightPanelOpen
                    sourceComponent: Rectangle {
                    objectName: "peoplePane"
                    function clearChat() { chatInput.text = "" }
                    function focusDevices() { if (window.rightPanelOpen && window.rightPanelTab === 2) paneDevices.forceActiveFocus(Qt.TabFocusReason) }
                    function updateChatFocus() {
                        if (window.chatPaneVisible) {
                            chatList.positionViewAtEnd()
                            chatInput.forceActiveFocus()
                        } else if (chatInput.activeFocus) stage.forceActiveFocus()
                    }
                    clip: true
                    color: Theme.card
                    Rectangle { anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 1; color: Theme.cardBorder }
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 60
                            Layout.leftMargin: 14
                            Layout.rightMargin: 10
                            PaneTab { text: "People P"; checked: window.rightPanelTab === 0; onClicked: window.rightPanelTab = 0 }
                            PaneTab { text: "Chat C"; checked: window.rightPanelTab === 1; onClicked: window.rightPanelTab = 1 }
                            PaneTab { text: "Audio ,"; checked: window.rightPanelTab === 2; onClicked: window.rightPanelTab = 2 }
                            Item { Layout.fillWidth: true }
                            PaneTab { text: "× Esc"; onClicked: window.rightPanelOpen = false }
                        }
                        PaneEdge { Layout.fillWidth: true }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.margins: 16
                            spacing: 8
                            visible: window.rightPanelTab === 0 && meetingController.inMeeting
                            Label { text: "PEOPLE · " + meetingController.participants.length; color: Theme.foreground; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
                            Label { text: "Meeting ID  " + meetingController.meetingId; color: Theme.lightForeground; font.pixelSize: Theme.bodySmall }
                            Label { Layout.fillWidth: true; text: "Passcode  " + (meetingController.meetingPasscode.length > 0 ? meetingController.meetingPasscode : "None"); textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere; color: Theme.lightForeground; font.pixelSize: Theme.bodySmall }
                            ActionButton { objectName: "copyMeetingLinkButton"; Layout.fillWidth: true; text: "Copy meeting link  L"; enabled: meetingController.meetingJoinUrl.length > 0; onClicked: meetingController.copyMeetingLink() }
                            Label { Layout.fillWidth: true; text: "AI Companion · " + meetingController.aiCompanionLabel; color: Theme.cyan; font.pixelSize: Theme.caption; wrapMode: Text.Wrap }
                        }
                        PaneEdge { Layout.fillWidth: true; visible: window.rightPanelTab === 0 }
                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            visible: window.rightPanelTab === 0
                            clip: true
                            model: meetingController.participantModel
                            delegate: Rectangle {
                                required property var modelData
                                width: ListView.view.width
                                height: 58
                                color: Theme.transparent
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 16
                                    anchors.rightMargin: 16
                                    Rectangle { width: 30; height: 30; radius: Theme.radius; color: Theme.selection; Label { anchors.centerIn: parent; text: modelData.name.charAt(0); color: Theme.accent } }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 1
                                        Label { Layout.fillWidth: true; text: modelData.name + (modelData.self ? " (you)" : ""); textFormat: Text.PlainText; elide: Text.ElideRight; color: Theme.foreground; font.pixelSize: Theme.body }
                                        AudioLevelMeter {
                                            objectName: "peopleAudioLevel"
                                            level: meetingController.audioLevelOf(modelData.id, meetingController.audioLevelsRevision)
                                            peak: meetingController.audioPeakOf(modelData.id, meetingController.audioLevelsRevision)
                                            clipping: modelData.self && meetingController.selfAudioClipping
                                            Layout.fillWidth: true
                                            height: 3
                                        }
                                        RoleTag { role: modelData.host ? "Host" : modelData.cohost ? "Co-host" : "" }
                                        Label { visible: !modelData.host && !modelData.cohost; text: "Participant"; color: Theme.muted; font.pixelSize: Theme.caption }
                                    }
                                    Label { objectName: "peopleHand"; property double participantId: modelData.id; text: modelData.handRaised ? "󰹆 Hand" : ""; color: Theme.magenta; font.pixelSize: Theme.bodySmall; font.weight: Font.DemiBold }
                                    Label { text: modelData.muted ? "●" : "◉"; color: modelData.muted ? Theme.red : Theme.green; font.pixelSize: Theme.caption }
                                }
                            }
                        }
                        ListView {
                            id: chatList
                            objectName: "chatList"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.margins: 14
                            spacing: 12
                            visible: window.rightPanelTab === 1
                            clip: true
                            model: meetingController.chatMessages
                            onCountChanged: positionViewAtEnd()
                            // Mouse drags select message text; wheel and touch still scroll.
                            acceptedButtons: Qt.NoButton
                            delegate: Column {
                                required property var modelData
                                width: ListView.view.width
                                spacing: 3
                                RowLayout {
                                    width: parent.width
                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.sender
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: Theme.accent
                                        font.pixelSize: Theme.caption
                                        font.weight: Font.DemiBold
                                    }
                                    Label {
                                        objectName: "chatTime"
                                        text: Qt.formatTime(new Date(modelData.timestamp), "hh:mm")
                                        color: Theme.muted
                                        font.pixelSize: Theme.caption
                                    }
                                }
                                // Read-only TextEdit so messages can be selected with the mouse.
                                // It never takes focus: typing stays in chatInput and the
                                // single-key meeting shortcuts keep working; copy is routed
                                // through window.copyChatSelection().
                                TextEdit {
                                    id: chatBody
                                    objectName: "chatBody"
                                    width: parent.width
                                    text: "<style>a { text-decoration: " + (hoveredLink ? "underline" : "none") + "; }</style>" + modelData.richText
                                    textFormat: TextEdit.RichText
                                    readOnly: true
                                    selectByMouse: true
                                    activeFocusOnPress: false
                                    persistentSelection: true
                                    color: Theme.foreground
                                    selectionColor: Theme.selection
                                    selectedTextColor: Theme.brightForeground
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.body
                                    wrapMode: TextEdit.WrapAnywhere
                                    onLinkActivated: link => window.openChatLink(link)
                                    onSelectedTextChanged: {
                                        if (selectedText.length > 0) {
                                            if (window.selectedChatBody && window.selectedChatBody !== chatBody)
                                                window.selectedChatBody.deselect()
                                            window.selectedChatBody = chatBody
                                        } else if (window.selectedChatBody === chatBody) {
                                            window.selectedChatBody = null
                                        }
                                    }
                                    HoverHandler {
                                        cursorShape: chatBody.hoveredLink ? Qt.PointingHandCursor : Qt.IBeamCursor
                                    }
                                }
                            }
                        }
                        ScrollView {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.min(140, Math.max(70, chatInput.implicitHeight))
                            Layout.leftMargin: 12
                            Layout.rightMargin: 12
                            visible: window.rightPanelTab === 1
                            clip: true
                            TextArea {
                                id: chatInput
                                objectName: "chatInput"
                                placeholderText: "Message everyone…"
                                enabled: meetingController.inMeeting
                                wrapMode: TextEdit.Wrap
                                textFormat: TextEdit.PlainText
                                color: Theme.foreground
                                placeholderTextColor: Theme.muted
                                selectionColor: Theme.selection
                                selectedTextColor: Theme.brightForeground
                                font.pixelSize: Theme.body
                                background: Rectangle {
                                    radius: Theme.radius
                                    color: Theme.controlFill
                                    border.color: chatInput.activeFocus ? Theme.accent : Theme.cardBorder
                                }
                                function send() {
                                    if (text.trim().length === 0) return
                                    meetingController.sendChat(text)
                                    text = ""
                                }
                                Keys.priority: Keys.BeforeItem
                                Keys.onPressed: event => {
                                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) &&
                                            !(event.modifiers & Qt.ShiftModifier)) {
                                        send()
                                        event.accepted = true
                                    } else if (event.matches(StandardKey.Copy) && selectedText.length === 0 &&
                                               window.copyChatSelection()) {
                                        event.accepted = true
                                    }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.margins: 12
                            visible: window.rightPanelTab === 1
                            Label {
                                Layout.fillWidth: true
                                text: "Shift+Return for newline"
                                color: Theme.muted
                                font.pixelSize: Theme.caption
                            }
                            ActionButton {
                                text: "Send · ↵"
                                enabled: meetingController.inMeeting && chatInput.text.trim().length > 0
                                onClicked: { chatInput.send(); chatInput.forceActiveFocus() }
                            }
                        }
                        ScrollView {
                            id: audioSettingsScroll
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            visible: window.rightPanelTab === 2
                            contentWidth: availableWidth
                            clip: true
                            ColumnLayout {
                                width: audioSettingsScroll.availableWidth
                                spacing: 10
                                // R: devices lead the tab, with the same rows and keys as the popover.
                                DeviceList {
                                    id: paneDevices
                                    objectName: "paneDeviceList"
                                    Layout.fillWidth: true
                                    Layout.topMargin: 4
                                    controller: meetingController
                                }
                                Label {
                                    objectName: "microphoneClippingHint"
                                    Layout.leftMargin: 16
                                    text: "clipping"
                                    color: Theme.red
                                    font.pixelSize: Theme.caption
                                    visible: meetingController.selfAudioClipping
                                }
                                Label {
                                    Layout.leftMargin: 14
                                    Layout.topMargin: 6
                                    text: "CAMERA"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    font.weight: Font.Bold
                                    font.letterSpacing: 1.1
                                }
                                Repeater {
                                    model: meetingController.cameras
                                    delegate: DeviceRow {
                                        required property var modelData
                                        objectName: "cameraDevice"
                                        Layout.fillWidth: true
                                        device: ({displayName: modelData.name, detail: "", present: true})
                                        selected: modelData.selected
                                        onPicked: meetingController.selectCamera(modelData.id)
                                    }
                                }
                                Label {
                                    Layout.leftMargin: 16
                                    visible: meetingController.cameras.length === 0
                                    text: "No cameras available"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                }
                                PaneEdge { Layout.fillWidth: true; Layout.topMargin: 6 }
                                Label {
                                    objectName: "meetingSettingsHeading"
                                    Layout.leftMargin: 14
                                    Layout.topMargin: 6
                                    text: "MEETING SETTINGS"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    font.weight: Font.Bold
                                    font.letterSpacing: 1.1
                                }
                                CheckBox {
                                    objectName: "joinLinksImmediatelySetting"
                                    text: "Join from links immediately"
                                    checked: meetingController.joinLinksImmediately
                                    onToggled: meetingController.joinLinksImmediately = checked
                                }
                                CheckBox {
                                    objectName: "stayAwakeSetting"
                                    text: "Stay awake during calls"
                                    checked: meetingController.stayAwakeInCalls
                                    onToggled: meetingController.stayAwakeInCalls = checked
                                }
                                CheckBox {
                                    objectName: "tellRoamSetting"
                                    text: "Tell Roam I'm in a meeting"
                                    checked: meetingController.tellRoam
                                    onToggled: meetingController.tellRoam = checked
                                }
                                ActionButton {
                                    objectName: "audioOnlySetting"
                                    Layout.fillWidth: true
                                    text: meetingController.audioOnly ? "Audio-only receive: On · O" : "Audio-only receive: Off · O"
                                    onClicked: meetingController.audioOnly = !meetingController.audioOnly
                                }
                                ActionButton {
                                    objectName: "graphicsBackendSetting"
                                    Layout.fillWidth: true
                                    text: "Graphics: " + (meetingController.graphicsBackend === "opengl" ? "OpenGL" : meetingController.graphicsBackend === "auto" ? "Auto (Vulkan)" : "Vulkan") + " · ↵"
                                    onClicked: meetingController.graphicsBackend = meetingController.graphicsBackend === "opengl" ? "vulkan" : "opengl"
                                }
                                Label {
                                    objectName: "graphicsRestartNotice"
                                    visible: meetingController.graphicsRestartRequired
                                    text: "Restart Omaroom to apply"
                                    color: Theme.lightForeground
                                }
                                Repeater {
                                    model: [
                                        {key:"sendResolution",label:"Send resolution",values:[0,720,1080],labels:["Auto","720p*","1080p*"]},
                                        {key:"sendFps",label:"Send frame rate",values:[0,10,15,24,30],labels:["SDK maximum","10 fps","15 fps","24 fps","30 fps"]},
                                        {key:"hd",label:"HD send",values:[1,0],labels:["On","Off"]},
                                        {key:"originalSound",label:"Original sound",values:[1,0],labels:["On","Off"]},
                                        {key:"noise",label:"Noise preference",values:[-1,0,1,2,3,4],labels:["Device default","Off","Auto","Low","Medium","High"]},
                                        {key:"echo",label:"Echo cancellation",values:[0,1,2,3],labels:["Auto","Low","High","Off*"]},
                                        {key:"videoDenoise",label:"Video denoise",values:[1,0],labels:["On","Off"]},
                                        {key:"originalSize",label:"Original capture size",values:[1,0],labels:["On","Off"]},
                                        {key:"smoothPlayout",label:"Smooth remote video",values:[1,0],labels:["On","Off"]},
                                        {key:"receiveClass",label:"Receive video",values:[0,90,180,360,720,1080],labels:["Fit each tile","90p","180p","360p","720p","1080p"]},
                                        {key:"pauseOccluded",label:"Pause hidden video",values:[1,0],labels:["On","Off"]},
                                        {key:"galleryTiles",label:"Gallery tiles per page",values:[25,49,16,9],labels:["25","49","16","9"]},
                                        {key:"idleSeconds",label:"Pause video when away",values:[300,0,60,600],labels:["5 minutes","Never","1 minute","10 minutes"]},
                                        {key:"shareHardware",label:"Share video acceleration",values:[-1,1,0],labels:["SDK default","On","Off"]},
                                        {key:"annotationHardware",label:"Annotation acceleration",values:[-1,1,0],labels:["SDK default","On","Off"]},
                                        {key:"rawVideoMemory",label:"Video memory*",values:[0,1],labels:["Stack","Heap"]},
                                        {key:"rawShareMemory",label:"Share memory*",values:[0,1],labels:["Stack","Heap"]},
                                        {key:"rawAudioMemory",label:"Audio memory*",values:[0,1],labels:["Stack","Heap"]}
                                    ]
                                    delegate: ActionButton {
                                        required property var modelData
                                        readonly property int selected: Math.max(0,modelData.values.indexOf(meetingController.mediaSettings[modelData.key]))
                                        objectName: "mediaSetting_" + modelData.key
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 10
                                        Layout.rightMargin: 10
                                        text: modelData.label + ": " + modelData.labels[selected] + " · ↵"
                                        onClicked: meetingController.setMediaSetting(modelData.key,modelData.values[(selected+1)%modelData.values.length])
                                        background: Rectangle {
                                            radius: 0
                                            color: parent.down ? Theme.pressedFill : parent.hovered ? Theme.hoverFill : Theme.controlFill
                                            border.color: parent.visualFocus ? Theme.accent : Theme.cardBorder
                                        }
                                    }
                                }
                                Label {
                                    objectName: "noiseAppliedStatus"
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 16
                                    Layout.rightMargin: 16
                                    text: meetingController.noiseStatus
                                    color: Theme.lightForeground
                                    font.pixelSize: Theme.caption
                                    wrapMode: Text.Wrap
                                }
                                Label {
                                    Layout.leftMargin: 16
                                    Layout.topMargin: 14
                                    text: "Your video in gallery"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    font.weight: Font.Bold
                                }
                                Repeater {
                                    model: [{mode: "small", label: "Small (default)"}, {mode: "equal", label: "Equal tile"}]
                                    delegate: ActionButton {
                                        required property var modelData
                                        objectName: "gallerySelf_" + modelData.mode
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 10
                                        Layout.rightMargin: 10
                                        text: (meetingController.gallerySelfView === modelData.mode ? "●  " : "○  ") + modelData.label
                                        onClicked: meetingController.gallerySelfView = modelData.mode
                                    }
                                }
                                Label {
                                    Layout.leftMargin: 16
                                    Layout.topMargin: 14
                                    text: "Self share preview"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    font.weight: Font.Bold
                                }
                                Repeater {
                                    model: [{mode: "thumbnail", label: "Thumbnail (default)"},
                                            {mode: "full", label: "Full stage"},
                                            {mode: "none", label: "None"}]
                                    delegate: ActionButton {
                                        required property var modelData
                                        objectName: "sharePreview_" + modelData.mode
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 10
                                        Layout.rightMargin: 10
                                        text: (meetingController.selfSharePreview === modelData.mode ? "●  " : "○  ") + modelData.label
                                        palette.buttonText: meetingController.selfSharePreview === modelData.mode ? Theme.accent : Theme.foreground
                                        onClicked: meetingController.selfSharePreview = modelData.mode
                                    }
                                }
                                Label {
                                    Layout.leftMargin: 16
                                    Layout.topMargin: 14
                                    text: "Filmstrip while sharing · F"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    font.weight: Font.Bold
                                }
                                Repeater {
                                    model: [{position: "top", label: "Top (default)"},
                                            {position: "bottom", label: "Bottom"}]
                                    delegate: ActionButton {
                                        required property var modelData
                                        objectName: "shareFilmstrip_" + modelData.position
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 10
                                        Layout.rightMargin: 10
                                        text: (meetingController.shareFilmstripPosition === modelData.position ? "●  " : "○  ") + modelData.label
                                        palette.buttonText: meetingController.shareFilmstripPosition === modelData.position ? Theme.accent : Theme.foreground
                                        onClicked: meetingController.shareFilmstripPosition = modelData.position
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 16
                                    Layout.rightMargin: 16
                                    text: "Auto sends the best quality allowed by Zoom. *Exact 720p/1080p selection applies to external sources; this Linux SDK manages physical-camera resolution. Dedicated music mode and camera hardware/mirror toggles are unavailable; original sound is supported. Device default requests original input for Wave XLR and Auto suppression otherwise. The SDK level read-back is shown above; Off uses original input, whose state this Linux SDK cannot read back. Echo Off requires original sound. Share/annotation acceleration is experimental; SDK acceptance is logged. Memory changes apply next SDK initialization."
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    wrapMode: Text.Wrap
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 16
                                    Layout.rightMargin: 16
                                    text: "T plays a 2 s chime on the selected output through PipeWire; Linux SDK 7.1.5 has no Zoom speaker or mic test. The mic meter is the local PipeWire input, so it moves while muted."
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                    wrapMode: Text.Wrap
                                }
                                Label {
                                    Layout.leftMargin: 16
                                    Layout.rightMargin: 16
                                    Layout.topMargin: 12
                                    text: "Press , to toggle settings"
                                    color: Theme.muted
                                    font.pixelSize: Theme.caption
                                }
                            }
                        }
                    }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: meetingController.tokenNotice.length > 0
                Label { objectName: "tokenNotice"; Layout.fillWidth: true; text: meetingController.tokenNotice; color: Theme.yellow; wrapMode: Text.Wrap }
                ActionButton { text: "Sign in again"; enabled: meetingController.authState !== "Waiting for browser"; onClicked: meetingController.signIn() }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: meetingController.recoveryBanner.length > 0 || meetingController.canRetry ||
                         meetingController.meetingAction === "Back" ||
                         meetingController.meetingState === "Waiting room" || meetingController.meetingState === "Waiting for host"
                Label {
                    objectName: "recoveryBanner"
                    Layout.fillWidth: true
                    text: meetingController.recoveryBanner.length ? meetingController.recoveryBanner : meetingController.stateDetail
                    color: Theme.yellow
                    wrapMode: Text.Wrap
                }
                ActionButton { objectName: "retryMeetingButton"; visible: meetingController.canRetry; text: "Retry · R"; onClicked: meetingController.retryMeeting() }
                ActionButton {
                    visible: meetingController.meetingState === "Unable to join" || meetingController.meetingState === "Meeting ended"
                    text: "Back"; onClicked: { endedTimer.stop(); window.showingEnded = false; meetingController.backToJoin() }
                }
                Label { visible: meetingController.meetingAction === "Wait"; text: "Wait"; color: Theme.muted }
            }

            Label {
                objectName: "meetingNotice"
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: meetingController.meetingVisible && meetingController.meetingNotice.length > 0
                text: meetingController.meetingNotice + " · " + meetingController.meetingAction
                color: Theme.yellow
                wrapMode: Text.Wrap
            }
            Label {
                objectName: "cameraError"
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                visible: meetingController.inMeeting && meetingController.cameraError.length > 0
                text: meetingController.cameraError
                color: Theme.red
                font.pixelSize: Theme.bodySmall
                wrapMode: Text.Wrap
            }

            Label {
                objectName: "shareNote"
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                visible: meetingController.shareNote.length > 0
                text: meetingController.shareNote
                color: Theme.muted
                font.pixelSize: Theme.caption
                wrapMode: Text.WordWrap
            }

            AdaptiveBar {
                id: bottomBar
                objectName: "bottomBar"
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                popupParent: window.contentItem
                readonly property bool handRaised: window.participantById(meetingController.selfUser).handRaised
                actions: [
                    {name: "muteButton", glyph: meetingController.micMuted ? "M" : "●", label: meetingController.micMuted ? "Unmute" : "Mute", hint: "M", essential: true, active: !meetingController.micMuted, enabled: meetingController.inMeeting, run: () => meetingController.toggleMic(),
                     secondary: {glyph: "▴", hint: "D", label: "Microphone and speaker", detail: "Microphone and speaker · D", active: devicePopover.opened, enabled: meetingController.inMeeting, run: () => window.toggleDevices()}},
                    {name: "audioOnlyButton", glyph: "◉", label: "Audio only", hint: "O", active: meetingController.audioOnly, enabled: meetingController.inMeeting, run: () => meetingController.audioOnly = !meetingController.audioOnly},
                    {name: "videoButton", glyph: meetingController.videoOn ? "■" : "□", label: meetingController.videoOn ? "Stop video" : "Start video", hint: "V", essential: true, active: meetingController.videoOn, enabled: meetingController.inMeeting, run: () => meetingController.toggleVideo()},
                    {name: "shareButton", glyph: "↑", label: meetingController.sharePickerOpen ? "Choosing…" : meetingController.sharing ? "Sharing" : "Share", hint: "S", essential: true, active: meetingController.sharing, enabled: meetingController.inMeeting, run: () => meetingController.toggleShare()},
                    {name: "peopleButton", glyph: "◫", label: "People", hint: "P", active: window.rightPanelOpen && window.rightPanelTab === 0, enabled: meetingController.inMeeting, run: () => window.togglePanel(0)},
                    {name: "chatButton", glyph: "≡", label: "Chat", hint: "C", badge: meetingController.chatUnread, active: window.rightPanelOpen && window.rightPanelTab === 1, enabled: meetingController.inMeeting, run: () => window.togglePanel(1)},
                    {name: "aiStatusButton", glyph: "●", label: meetingController.aiCompanionLabel, hint: "A", detail: meetingController.aiCompanionHint ? meetingController.aiCompanionAction + " · " + meetingController.aiCompanionHint : meetingController.aiCompanionAction, color: meetingController.aiCompanionStatus === "On" ? Theme.green : meetingController.aiCompanionStatus === "Requested" ? Theme.yellow : Theme.muted, active: meetingController.aiCompanionStatus === "On" || meetingController.aiCompanionStatus === "Requested", enabled: meetingController.inMeeting && meetingController.aiCompanionStatus !== "Unavailable", run: () => meetingController.toggleAiCompanion()},
                    {name: "handButton", glyph: "󰹆", label: handRaised ? "Lower hand" : "Hand", hint: "H", active: handRaised, color: handRaised ? Theme.magenta : Theme.foreground, enabled: meetingController.inMeeting, run: () => meetingController.toggleHand()},
                    {name: "audioButton", glyph: "󰒓", label: "Audio", hint: ",", active: window.rightPanelOpen && window.rightPanelTab === 2, enabled: true, run: () => window.togglePanel(2)},
                    {name: "leaveControl", glyph: "×", label: "Leave", hint: "Esc", essential: true, danger: true, enabled: meetingController.inMeeting, run: () => { window.leaveConfirm = true }}
                ]
            }
        }

        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 96
            width: Math.min(toastLabel.implicitWidth + 36, parent.width - 48)
            height: toastLabel.implicitHeight + 24
            radius: Theme.radius
            color: Theme.card
            border.color: Theme.cyan
            visible: window.toastText.length > 0
            z: 30
            Label {
                id: toastLabel
                anchors.centerIn: parent
                width: Math.min(implicitWidth, parent.parent.width - 84)
                text: window.toastText
                color: Theme.cyan
                font.pixelSize: Theme.body
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
            }
        }

        // S1/S2 toasts. Actions use D or U, never Esc (Esc in a meeting is Leave).
        Rectangle {
            id: deviceToast
            objectName: "deviceNotice"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: window.toastText.length > 0 ? 96 + toastLabel.implicitHeight + 36 : 96
            readonly property bool good: meetingController.deviceNoticeTone === "good"
            width: Math.min(deviceToastRow.implicitWidth + 36, parent.width - 48)
            height: deviceToastRow.implicitHeight + 20
            radius: 0
            color: Theme.card
            border.color: good ? Theme.green : Theme.cyan
            visible: meetingController.deviceNoticeText.length > 0
            z: 30
            RowLayout {
                id: deviceToastRow
                anchors.centerIn: parent
                width: Math.min(implicitWidth, deviceToast.parent.width - 84)
                spacing: 16
                Label {
                    Layout.fillWidth: true
                    text: meetingController.deviceNoticeText
                    textFormat: Text.PlainText
                    color: deviceToast.good ? Theme.green : Theme.cyan
                    font.pixelSize: Theme.body
                    wrapMode: Text.Wrap
                }
                Button {
                    id: deviceToastAction
                    objectName: "deviceNoticeAction"
                    visible: meetingController.deviceNoticeAction.length > 0
                    text: meetingController.deviceNoticeAction + "   " + meetingController.deviceNoticeKey
                    focusPolicy: Qt.NoFocus
                    padding: 4; leftPadding: 10; rightPadding: 10
                    contentItem: Label { text: deviceToastAction.text; color: deviceToast.good ? Theme.green : Theme.cyan; font.pixelSize: Theme.bodySmall }
                    background: Rectangle { radius: 0; color: deviceToastAction.hovered ? Theme.hoverFill : Theme.transparent; border.color: deviceToast.good ? Theme.green : Theme.cyan }
                    onClicked: meetingController.deviceNoticeKey === "D" ? window.toggleDevices() : meetingController.acceptDeviceNotice()
                }
            }
            Timer {
                id: deviceToastTimer
                interval: 8000
                running: deviceToast.visible
                onTriggered: meetingController.dismissDeviceNotice()
            }
            Connections { target: meetingController; function onDeviceNoticeChanged() { deviceToastTimer.restart() } }
        }

        // A: the Mute caret popover. In-window (Popup.Item), square, accent border.
        Popup {
            id: devicePopover
            objectName: "devicePopover"
            parent: window.contentItem
            popupType: Popup.Item
            property double closedAt: 0
            width: Math.min(460, parent.width - 16)
            height: Math.min(implicitHeight, parent.height - bottomBar.height - 76)
            y: parent.height - bottomBar.height - height - 8
            padding: 1
            modal: false
            focus: true
            closePolicy: Popup.CloseOnPressOutside
            function place() {
                const anchor = bottomBar.secondaryAnchor ? bottomBar.secondaryAnchor.parent : null
                const left = anchor ? anchor.mapToItem(window.contentItem, 0, 0).x : 8
                x = Math.max(8, Math.min(parent.width - width - 8, left))
            }
            onAboutToShow: place()
            onWidthChanged: if (opened) place()
            onOpened: popoverDevices.forceActiveFocus(Qt.PopupFocusReason)
            onClosed: { closedAt = Date.now(); if (meetingController.inMeeting) stage.forceActiveFocus() }
            background: Rectangle { color: Theme.card; border.color: Theme.accent; radius: 0 }
            contentItem: ColumnLayout {
                spacing: 0
                implicitWidth: 440
                ScrollView {
                    id: popoverScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredHeight: popoverDevices.implicitHeight + 8
                    contentWidth: availableWidth
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    DeviceList {
                        id: popoverDevices
                        objectName: "popoverDeviceList"
                        width: popoverScroll.availableWidth
                        controller: meetingController
                    }
                }
                PaneEdge { Layout.fillWidth: true }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 8
                    Layout.topMargin: 4
                    Layout.bottomMargin: 4
                    Label { text: "↑↓ move   ↵ use   Tab section   Esc close"; color: Theme.muted; font.pixelSize: Theme.caption }
                    Item { Layout.fillWidth: true }
                    Button {
                        id: allSettings
                        objectName: "allAudioSettings"
                        flat: true
                        focusPolicy: Qt.NoFocus
                        text: "All audio settings   ,"
                        contentItem: Label { text: allSettings.text; color: Theme.accent; font.pixelSize: Theme.bodySmall }
                        background: Rectangle { radius: 0; color: allSettings.hovered ? Theme.hoverFill : Theme.transparent }
                        onClicked: { devicePopover.close(); window.rightPanelTab = 2; window.rightPanelOpen = true }
                    }
                }
            }
        }
    }
}
