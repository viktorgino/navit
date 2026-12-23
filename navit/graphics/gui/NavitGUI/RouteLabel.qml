import QtQuick

//* The time that a route needs, on a part of the map that only this route uses
Item {
    id: root

    //* MapView2D, MapView3D or MapViewGpu
    property var map
    property point coordinate
    //* The part of the map that nothing covers, there is no label anywhere else
    property rect area
    property alias text: label.text
    property bool current: false
    //* The place on the screen, undefined if it can't be seen
    property var position

    signal clicked()

    function update() {
        position = map ? map.positionOf(coordinate) : undefined;
    }

    function bounded(value, minimum, size, available) {
        return Math.max(minimum, Math.min(minimum + available - size, value - size / 2));
    }

    // can be touched, also if the text is short
    width: Math.max(Theme.touchSize, frame.width)
    height: Theme.touchSize
    visible: position !== undefined && position.x >= area.left && position.x <= area.right && position.y >= area.top && position.y <= area.bottom
    x: position ? bounded(position.x, area.x, width, area.width) : 0
    y: position ? bounded(position.y, area.y, height, area.height) : 0
    z: current ? 1 : 0
    onMapChanged: update()
    onCoordinateChanged: update()
    Component.onCompleted: update()

    Connections {
        function onViewChanged() {
            root.update();
        }

        target: root.map
    }

    Rectangle {
        id: frame

        anchors.centerIn: parent
        width: label.implicitWidth + Theme.spacing * 2
        height: label.implicitHeight + Theme.spacing
        radius: height / 2
        color: root.current ? Theme.accent : Theme.surface
        border.color: Theme.border
        border.width: 1

        Text {
            id: label

            anchors.centerIn: parent
            color: root.current ? Theme.surface : Theme.foreground
            font.pixelSize: Theme.textSize
            font.bold: root.current
        }

    }

    MouseArea {
        anchors.fill: parent
        onClicked: root.clicked()
    }

}
