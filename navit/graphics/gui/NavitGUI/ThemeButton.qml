import NavitGUI
import QtQuick

//* A round button with an icon or a text, large enough to be touched
Rectangle {
    id: root

    property alias icon: image.source
    property alias text: label.text
    property alias textSize: label.font.pixelSize

    signal clicked()

    implicitWidth: Theme.touchSize
    implicitHeight: Theme.touchSize
    radius: Math.min(width, height) / 2
    color: mouseArea.pressed ? Theme.highlight : Theme.surface
    border.color: Theme.border
    border.width: 1

    Icon {
        id: image

        anchors.centerIn: parent
        width: Math.min(parent.width, parent.height) * 0.6
        height: width
        color: Theme.foreground
    }

    Text {
        id: label

        anchors.fill: parent
        anchors.margins: Theme.spacing / 2
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: Theme.foreground
        font.pixelSize: Theme.textSize
    }

    MouseArea {
        id: mouseArea

        anchors.fill: parent
        onClicked: root.clicked()
    }

}
