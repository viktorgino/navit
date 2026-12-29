import NavitGUI
import QtQuick

/**
 * Shows what a press of the knob or of Enter is for, and the middle of the map while that is moved with keys
 *
 * It is in front of everything, also of the menus, so it has two lines: one of them can be seen on each background.
 */
Item {
    id: __root

    required property KeyNavigator keys
    //* The place of the map that a long press is for, in the window
    property point mapCenter
    property bool showsCenter: false
    readonly property rect area: keys.frame
    readonly property real gap: Theme.focusWidth

    parent: Window.window ? Window.window.contentItem : null
    // the menus are in the overlay of Qt Quick Controls, which has 1000001
    z: 2e+06

    Rectangle {
        id: outer

        // all of it stays inside of the window
        readonly property real startX: Math.max(0, __root.area.x - __root.gap)
        readonly property real startY: Math.max(0, __root.area.y - __root.gap)

        objectName: "focusFrame"
        visible: __root.area.width > 0 && __root.area.height > 0
        x: startX
        y: startY
        width: Math.min(__root.parent ? __root.parent.width : 0, __root.area.x + __root.area.width + __root.gap) - startX
        height: Math.min(__root.parent ? __root.parent.height : 0, __root.area.y + __root.area.height + __root.gap) - startY
        // the software renderer can't draw corners that are smaller than a pixel
        radius: Math.floor(Math.min(width, height, 2 * ((__root.keys.radius || Theme.radius / 2) + __root.gap)) / 2)
        color: "transparent"
        border.color: Theme.focus
        border.width: Math.round(Theme.focusWidth * 1.5)

        Rectangle {
            anchors.fill: parent
            anchors.margins: parent.border.width
            radius: Math.max(0, parent.radius - parent.border.width)
            color: "transparent"
            border.color: Theme.surface
            border.width: Math.max(1, Math.round(Theme.focusWidth / 2))
        }

    }

    // Thin, so that the place can still be seen
    Item {
        objectName: "mapCross"
        visible: __root.showsCenter
        x: __root.mapCenter.x
        y: __root.mapCenter.y

        Repeater {
            model: [true, false]

            Rectangle {
                required property bool modelData
                readonly property real size: Theme.touchSize * 0.6

                width: modelData ? size : Theme.focusWidth * 2
                height: modelData ? Theme.focusWidth * 2 : size
                x: -width / 2
                y: -height / 2
                color: Theme.focus
                border.color: Theme.surface
                border.width: Math.max(1, Math.round(Theme.focusWidth / 2))
            }

        }

    }

}
