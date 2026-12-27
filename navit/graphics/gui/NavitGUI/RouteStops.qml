import NavitGUI
import QtQuick

/**
 * Marks the stops and the destination on the map while the driver looks at the routes
 *
 * The stops have their numbers, so that he sees in which order he comes there. They don't take the taps.
 */
Item {
    id: root

    //* MapView2D, MapView3D or MapViewGpu, this item has to be at the same place
    property var map
    //* The map coordinates of all destinations, the next one first
    property var places: []

    signal moved()

    Connections {
        function onViewChanged() {
            root.moved();
        }

        target: root.map
        enabled: root.places.length > 0
    }

    Repeater {
        model: root.places

        delegate: Rectangle {
            id: mark

            required property int index
            required property point modelData
            readonly property bool last: index === root.places.length - 1
            //* The place on the screen, undefined if it can't be seen
            property var position

            function update() {
                position = root.map ? root.map.positionOf(modelData) : undefined;
            }

            objectName: "routeStop"
            width: Math.round(Theme.textSize * 1.7)
            height: width
            radius: width / 2
            visible: position !== undefined
            x: position ? position.x - width / 2 : 0
            y: position ? position.y - height / 2 : 0
            // where a stop is close to the next one, the first one is above it
            z: -index
            color: Theme.surface
            border.color: Theme.accent
            border.width: Math.max(2, Math.round(width / 10))
            Component.onCompleted: update()

            Connections {
                function onMoved() {
                    mark.update();
                }

                function onMapChanged() {
                    mark.update();
                }

                target: root
            }

            PlainText {
                anchors.centerIn: parent
                visible: !mark.last
                text: mark.index + 1
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize
                font.bold: true
            }

            Icon {
                anchors.centerIn: parent
                width: Math.round(mark.width * 0.6)
                height: width
                visible: mark.last
                source: "assets/ionicons/md-flag.svg"
                color: Theme.accent
            }

        }

    }

}
