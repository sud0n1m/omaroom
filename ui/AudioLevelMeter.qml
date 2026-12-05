import QtQuick
import Omaroom 1.0

Rectangle {
    id: meter
    property real level: 0
    property real peak: 0
    property bool clipping: false
    property color meterColor: Theme.green
    color: Theme.controlFill
    radius: Theme.radius
    border.color: Theme.cardBorder
    Rectangle {
        width: parent.width * Math.max(0, Math.min(1, meter.level))
        height: parent.height
        radius: Theme.radius
        color: meter.meterColor
    }
    Rectangle {
        objectName: "peakMarker"
        visible: meter.peak > 0 || meter.clipping
        x: Math.max(0, (parent.width - width) * (meter.clipping ? 1 : Math.min(1, meter.peak)))
        width: 2; height: parent.height
        color: meter.clipping ? Theme.red : meter.peak >= 1 ? Theme.yellow : Theme.foreground
    }
}
