import NavitGUI
import QtQuick

/**
 * The map drawn by MapRenderer
 */
MapViewBase {
    id: root

    readonly property alias view: scene

    fadeTime: performance.fadeTime
    labelController.alongStreets: true

    MapRhiItem {
        id: scene

        anchors.fill: parent
        camera: root.controller
        tiles: root.tileManager
        route: root.route
        labels: root.labelController
        routeColor: root.routeColor
        routeBorderColor: root.routeBorderColor
        otherRouteColor: root.otherRouteColor
        otherRouteBorderColor: root.otherRouteBorderColor
        horizonColor: root.horizonColor
        showBuildings: root.enable3DBuildings
        sampleCount: root.samples
        watched: root.watched
        visible: !root.covered
        onGraphicsFound: (name, software) => {
            root.performance.setGraphics(name, software);
        }
    }

}
