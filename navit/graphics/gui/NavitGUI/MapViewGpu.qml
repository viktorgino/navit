import NavitGUI
import QtQuick

/**
 * The map drawn by MapRenderer. The route, the vehicle and the fog are still missing, see MapView3D.
 */
MapViewBase {
    id: root

    readonly property alias view: scene

    MapRhiItem {
        id: scene

        anchors.fill: parent
        camera: root.controller
        tiles: root.tileManager
        showBuildings: root.enable3DBuildings
    }

}
