import NavitGUI
import QtQuick

//* Marks a place on the map, also while the map is moved
Icon {
    id: root

    //* MapView2D, MapView3D or MapViewGpu
    property var map
    property point coordinate
    property bool active: false
    //* The place on the screen, undefined if it can't be seen
    property var position

    function update() {
        position = active && map ? map.positionOf(coordinate) : undefined;
    }

    width: Theme.touchSize * 0.8
    height: width
    visible: position !== undefined
    x: position ? position.x - width / 2 : 0
    y: position ? position.y - height : 0
    source: "assets/map-pin.svg"
    onMapChanged: update()
    onCoordinateChanged: update()
    onActiveChanged: update()

    Connections {
        function onViewChanged() {
            root.update();
        }

        target: root.map
        enabled: root.active
    }

}
