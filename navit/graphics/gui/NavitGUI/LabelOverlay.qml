import QtQuick

//* Texts and icons of the map, see LabelOverlayController
Item {
    id: root

    property alias model: repeater.model
    //* The model lets new labels appear, so that there aren't more pictures than wanted
    property bool paced: false
    readonly property real pixelRatio: Screen.devicePixelRatio

    //* The nearest pixel of the screen. An image that begins in the middle of one is blurred.
    function onPixel(position) {
        return Math.round(position * pixelRatio) / pixelRatio;
    }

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
            //* Of a label that comes or goes while the map changes to another layout
            required property double labelOpacity
            property real appeared: 1

            x: root.onPixel(labelX)
            y: root.onPixel(labelY)
            opacity: appeared * labelOpacity
            // Only what is new. The limit can change at any time, for example when a finger touches the map.
            Component.onCompleted: {
                if (root.paced)
                    return ;

                appeared = 0;
                appearing.start();
            }

            Image {
                visible: label.iconSize > 0
                source: label.labelIcon
                sourceSize: Qt.size(label.iconSize, label.iconSize)
                x: root.onPixel(-label.iconSize / 2)
                y: x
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

            PlainText {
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

            NumberAnimation {
                id: appearing

                target: label
                property: "appeared"
                from: 0
                to: 1
                duration: 150
            }

        }

    }

}
