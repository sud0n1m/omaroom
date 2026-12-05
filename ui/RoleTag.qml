import QtQuick
import QtQuick.Controls
import Omaroom

Rectangle {
    id: tag
    objectName: "roleTag"
    property string role: ""
    visible: role.length > 0
    implicitWidth: roleLabel.implicitWidth + 12
    implicitHeight: roleLabel.implicitHeight + 4
    radius: Theme.radius
    color: Theme.alpha(Theme.blue, 0.14)
    border.width: 1
    border.color: Theme.alpha(Theme.blue, 0.4)
    Label {
        id: roleLabel
        anchors.centerIn: parent
        text: tag.role
        color: Theme.blue
        font.pixelSize: Theme.caption
        font.weight: Font.DemiBold
    }
}
