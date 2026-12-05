import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Omaroom
import "BarLayout.js" as BarLayout

Rectangle {
    id: bar
    required property var actions
    required property var popupParent
    readonly property var overflowActions: actions.filter(entryData => !entryData.essential)
    readonly property var requiredWidths: {
        let items = []
        for (let i = 0; i < measures.count; ++i) {
            const item = measures.itemAt(i)
            if (!item) return [0, 0, 0, 0, 0]
            items.push({essential: actions[i].essential, widths: item.measuredWidths, secondary: actions[i].secondary ? bar.secondaryWidth : 0})
        }
        return BarLayout.requiredWidths(items, {widths: moreMeasure.measuredWidths}, controls.spacing)
            .map(width => width + controls.spacing) // Stretch space before Leave adds one gap.
    }
    readonly property int presentation: BarLayout.select(controls.width, requiredWidths)
    readonly property bool moreOpen: morePopup.opened
    function toggleMore() { if (morePopup.opened) morePopup.close(); else morePopup.open() }
    function closeMore() { morePopup.close() }
    onPresentationChanged: if (presentation < 2) morePopup.close()
    property string hoverDetail: ""
    readonly property int secondaryWidth: 34
    // The secondary segment (Mute caret) that popovers anchor to; null if none.
    property Item secondaryAnchor: null
    implicitHeight: 78
    color: Theme.card
    Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.cardBorder }
    Item {
        visible: false
        Repeater {
            id: measures
            model: bar.actions.length
            ControlButton {
                required property int index
                readonly property var modelData: bar.actions[index]
                glyph: modelData.glyph
                label: modelData.label
                hint: modelData.hint
                text: label + "  " + hint
            }
        }
        ControlButton { id: moreMeasure; glyph: "⋯"; label: "More"; hint: "."; text: "More · ." }
    }
    component ActionControl: ControlButton {
        required property var entryData
        objectName: entryData.name
        glyph: entryData.glyph
        label: entryData.label
        hint: entryData.hint
        text: label + "  " + hint
        presentation: bar.presentation
        active: entryData.active || false
        danger: entryData.danger || false
        enabled: entryData.enabled
        badgeCount: entryData.badge || 0
        glyphColor: entryData.color || (!enabled ? Theme.muted : danger ? Theme.red : active ? Theme.accent : Theme.foreground)
        labelColor: entryData.color || (enabled ? Theme.lightForeground : Theme.muted)
        onClicked: entryData.run()
        onHoveredChanged: bar.hoverDetail = hovered ? (entryData.detail || "") : ""
    }
    RowLayout {
        id: controls
        anchors.fill: parent
        anchors.margins: 8
        spacing: 4
        Repeater {
            model: bar.actions.length
            RowLayout {
                id: slot
                required property int index
                readonly property var entryData: bar.actions[index]
                visible: !entryData.danger && (bar.presentation < 2 || !!entryData.essential)
                spacing: 0
                ActionControl {
                    entryData: slot.entryData
                    open: !!slot.entryData.secondary && !!slot.entryData.secondary.active
                }
                // A joined segment with its own hit area, e.g. the Mute caret (D).
                Button {
                    id: secondary
                    objectName: slot.entryData.name + "Caret"
                    readonly property var spec: slot.entryData.secondary || null
                    visible: spec !== null
                    Component.onCompleted: if (spec) bar.secondaryAnchor = secondary
                    implicitWidth: bar.secondaryWidth
                    implicitHeight: 58
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    enabled: spec ? spec.enabled !== false : false
                    Accessible.name: spec ? spec.label || "" : ""
                    contentItem: Column {
                        spacing: 4
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: secondary.spec ? secondary.spec.glyph : ""
                            color: !secondary.enabled ? Theme.muted : secondary.spec && secondary.spec.active ? Theme.accent : Theme.foreground
                            font.pixelSize: Theme.bodySmall
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            visible: bar.presentation < 3
                            text: secondary.spec ? secondary.spec.hint : ""
                            color: secondary.enabled ? Theme.lightForeground : Theme.muted
                            font.pixelSize: Theme.bodySmall
                        }
                    }
                    background: Rectangle {
                        radius: 0
                        readonly property bool open: secondary.spec && secondary.spec.active
                        color: secondary.down ? Theme.pressedFill : open ? Theme.selection :
                               secondary.hovered || secondary.visualFocus ? Theme.hoverFill : Theme.transparent
                        border.width: open || secondary.hovered || secondary.visualFocus ? 1 : 0
                        border.color: open || secondary.visualFocus ? Theme.accent : Theme.hoverBorder
                        Rectangle { width: 1; height: parent.height - 16; anchors.verticalCenter: parent.verticalCenter; color: Theme.cardBorder; visible: !parent.open }
                    }
                    onClicked: if (spec) spec.run()
                    onHoveredChanged: bar.hoverDetail = hovered && spec ? (spec.detail || "") : ""
                }
            }
        }
        ControlButton {
            objectName: "moreButton"
            visible: bar.presentation >= 2
            glyph: "⋯"; label: "More"; hint: "."; text: "More · ."
            presentation: bar.presentation
            active: morePopup.opened
            badgeCount: bar.overflowActions.reduce((sum, entryData) => sum + (entryData.badge || 0), 0)
            onClicked: bar.toggleMore()
        }
        Item { Layout.fillWidth: true; Layout.minimumWidth: 0 }
        ActionControl { entryData: bar.actions.find(entryData => entryData.danger) }
    }
    Rectangle {
        anchors.bottom: parent.top
        anchors.right: parent.right
        anchors.margins: 8
        width: Math.min(hintLabel.implicitWidth + 24, bar.width - 16)
        height: hintLabel.implicitHeight + 16
        visible: bar.hoverDetail.length > 0 && !morePopup.opened
        color: Theme.popupBackground
        border.color: Theme.cardBorder
        radius: Theme.radius
        Label {
            id: hintLabel
            anchors.centerIn: parent
            width: parent.width - 24
            text: bar.hoverDetail
            wrapMode: Text.Wrap
            color: Theme.foreground
            font.pixelSize: Theme.bodySmall
        }
    }
    Popup {
        id: morePopup
        objectName: "morePopup"
        parent: bar.popupParent
        popupType: Popup.Item
        x: Math.max(0, parent.width - width - 8)
        y: Math.max(0, parent.height - bar.height - height - 8)
        width: Math.min(parent.width - 16, menu.implicitWidth + 24)
        height: Math.min(parent.height - bar.height - 16, implicitHeight)
        padding: 12
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        background: Rectangle { color: Theme.popupBackground; border.color: Theme.cardBorder; radius: Theme.radius }
        contentItem: ScrollView {
            implicitWidth: menu.implicitWidth
            implicitHeight: menu.implicitHeight
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: menu
                width: parent.width
                spacing: 4
                Repeater {
                    model: bar.overflowActions.length
                    Button {
                        id: entry
                        required property int index
                        readonly property var modelData: bar.overflowActions[index]
                        objectName: "more_" + modelData.name
                        Layout.fillWidth: true
                        text: modelData.glyph + "  " + modelData.label + (modelData.badge ? " (" + modelData.badge + ")" : "") + "   " + modelData.hint
                        enabled: modelData.enabled
                        Accessible.name: text
                        hoverEnabled: true
                        padding: 12
                        contentItem: RowLayout {
                            spacing: 12
                            Label { text: entry.modelData.glyph; color: entry.modelData.color || Theme.foreground; font.pixelSize: Theme.heading }
                            Label {
                                Layout.fillWidth: true
                                text: entry.modelData.label
                                wrapMode: Text.Wrap
                                color: entry.modelData.color || (entry.modelData.active ? Theme.accent : Theme.foreground)
                                font.pixelSize: Theme.bodySmall
                            }
                            Rectangle {
                                visible: (entry.modelData.badge || 0) > 0
                                implicitWidth: countLabel.implicitWidth + 10
                                implicitHeight: countLabel.implicitHeight + 4
                                color: Theme.accent
                                radius: Theme.radius
                                Label { id: countLabel; anchors.centerIn: parent; text: entry.modelData.badge || 0; color: Theme.background; font.pixelSize: Theme.caption }
                            }
                            Label { text: entry.modelData.hint; color: Theme.muted; font.pixelSize: Theme.bodySmall }
                        }
                        background: Rectangle { color: entry.hovered || entry.visualFocus ? Theme.hoverFill : Theme.transparent; border.width: entry.visualFocus ? 1 : 0; border.color: Theme.accent; radius: Theme.radius }
                        onClicked: { morePopup.close(); modelData.run() }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    Layout.maximumWidth: morePopup.width - 24
                    text: bar.actions.find(entryData => entryData.name === "aiStatusButton").detail || ""
                    visible: text.length > 0
                    wrapMode: Text.Wrap
                    color: Theme.muted
                    font.pixelSize: Theme.caption
                }
            }
        }
    }
}
