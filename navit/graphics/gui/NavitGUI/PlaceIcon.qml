import NavitGUI
import QtQuick

/**
 * What a place is, beside its name: the pin that it has on the map, or a symbol for a street and the like
 *
 * Both need the same space, so that the names in a list are below each other.
 */
Item {
    id: __root

    property alias source: image.source
    readonly property bool isPin: source.toString().startsWith("image:")
    readonly property int size: Math.round(Theme.textSize * 2)

    implicitWidth: size
    implicitHeight: size

    Icon {
        id: image

        anchors.centerIn: parent
        // the picture on a pin is smaller than the pin
        width: __root.isPin ? parent.width : Math.min(parent.width, Theme.largeTextSize)
        height: width
        // a file is from an own layout of the map
        color: source.toString().startsWith("file:") ? "transparent" : Theme.foreground
    }

}
