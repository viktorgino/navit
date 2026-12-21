import QtQuick

//* Texts and icons of the map, see LabelOverlayController
Item {
    id: root

    property alias model: repeater.model

    Repeater {
        id: repeater

        delegate: Item {
            id: label

            required property double labelX
            required property double labelY
            required property string labelText
            required property url labelIcon
            required property int iconSize
            required property int textSize
            required property int radius
            required property color labelColor
            required property color haloColor
            required property bool centered

            x: Math.round(labelX)
            y: Math.round(labelY)

            Image {
                visible: label.iconSize > 0
                source: label.labelIcon
                sourceSize: Qt.size(label.iconSize, label.iconSize)
                x: -label.iconSize / 2
                y: -label.iconSize / 2
                asynchronous: true
            }

            Rectangle {
                visible: label.radius > 0
                width: label.radius * 2
                height: width
                radius: width / 2
                x: -label.radius
                y: -label.radius
                color: label.haloColor
                border.color: label.labelColor
                border.width: 2
            }

            Text {
                text: label.labelText
                visible: text !== ""
                color: label.labelColor
                style: Text.Outline
                styleColor: label.haloColor
                font.pixelSize: label.textSize
                horizontalAlignment: label.centered ? Text.AlignHCenter : Text.AlignLeft
                x: label.centered ? -width / 2 : Math.max(label.radius, label.iconSize / 2) + 2
                y: -height / 2
            }

            NumberAnimation on opacity {
                from: 0
                to: 1
                duration: 150
            }

        }

    }

}
