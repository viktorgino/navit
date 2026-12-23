import NavitGUI
import QtQuick

/**
 * Everything of the map drawn by the graphics hardware but the scene itself: the camera, the tiles, the route, the
 * labels, the colours and the gestures. Has the same properties, functions and signals as NavitMap. MapViewGpu and
 * MapView3D add the scene.
 */
Item {
    id: root

    property alias navit: cameraController.navit
    readonly property int zoomLevel: Math.round(cameraController.zoomLevel)
    property alias pitch: cameraController.pitch
    property alias orientation: cameraController.orientation
    property alias followVehicle: cameraController.followVehicle
    property alias autoZoom: cameraController.autoZoom
    readonly property alias away: cameraController.away
    property alias tracking: cameraController.tracking
    //* Height of what covers the upper edge of the map, the next maneuver is shown below it
    property alias coveredTop: cameraController.coveredTop
    //* Show buildings with their height if the map is tilted
    property bool enable3DBuildings: true
    //* Smooth edges, can be disabled if the hardware is too slow for it
    property bool smoothEdges: true
    readonly property alias controller: cameraController
    readonly property alias tileManager: tiles
    readonly property alias route: mapRoute
    readonly property alias labelController: labels
    //* Milliseconds to change to another layout, only for a scene that can blend the old and the new picture
    property alias fadeTime: tiles.fadeTime
    //* 1 if the map has the colours for the night and 0 if not, or between them while it changes
    readonly property alias night: tiles.night
    //* Colour of what is far away if the map is tilted
    readonly property color horizonColor: Theme.mix("#dfe9f2", "#1d2430", night)
    readonly property color routeColor: Theme.mix("#4a90ff", "#4d8dff", night)
    readonly property color routeBorderColor: Theme.mix("#1a56c4", "#0f3d91", night)
    //* A gesture with two fingers was made, and one of them may still be there
    property bool severalFingers: false

    signal leftButtonClicked(point position)
    signal rightButtonClicked(point position)
    signal poiClicked(string label, point coordinate, point position)
    signal positionChanged()
    signal viewChanged()

    function zoomIn(factor) {
        cameraController.zoomIn(factor);
    }

    function zoomOut(factor) {
        cameraController.zoomOut(factor);
    }

    function zoomToRoute() {
        cameraController.zoomToRoute();
    }

    function centerOnPosition() {
        cameraController.centerOnPosition();
    }

    function returnToVehicle() {
        cameraController.returnToVehicle();
    }

    function showAt(coordinate, position) {
        cameraController.showAt(coordinate, position);
    }

    function positionOf(coordinate) {
        return cameraController.positionOf(coordinate);
    }

    function coordinateAt(x, y) {
        return cameraController.coordinateAt(x, y);
    }

    function select(position) {
        const poi = labels.poiAt(position.x, position.y);
        if (poi.text)
            root.poiClicked(poi.text, poi.coordinate, poi.position);
        else
            root.leftButtonClicked(position);
    }

    // There is no place in the sky that could be opened
    function openMenu(position) {
        if (cameraController.isOnMap(position.x, position.y))
            root.rightButtonClicked(position);

    }

    MapCameraController {
        id: cameraController

        viewport: Qt.size(root.width, root.height)
        onCameraChanged: root.viewChanged()
    }

    MapTileManager {
        id: tiles

        navit: root.navit
        camera: cameraController
    }

    MapRoute {
        id: mapRoute

        navit: root.navit
        camera: cameraController
    }

    LabelOverlayController {
        id: labels

        camera: cameraController
        tiles: tiles
    }

    FrameAnimation {
        running: cameraController.animating
        onTriggered: cameraController.tick(frameTime)
    }

    FrameAnimation {
        running: tiles.fading
        onTriggered: tiles.tick(frameTime)
    }

    LabelOverlay {
        // above the scene, which is added later
        z: 1
        anchors.fill: parent
        clip: true
        model: labels
    }

    // Move the map, the place below the pointer stays there
    DragHandler {
        target: null
        // two fingers are never lifted at the same time, the last one would move the map by all of its way
        enabled: !root.severalFingers
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.NoModifier
        maximumPointCount: 1
        onActiveChanged: {
            if (active)
                cameraController.grab(centroid.pressPosition);

        }
        onCentroidChanged: {
            if (active) {
                cameraController.moveGrabbed(centroid.position);
                root.positionChanged();
            }
        }
    }

    // Rotate and tilt with the mouse
    DragHandler {
        property point last
        // nobody moves the mouse exactly sideways, and a pitch that was set by hand doesn't follow the speed any more
        property bool tilting: false

        target: null
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.ShiftModifier
        maximumPointCount: 1
        onActiveChanged: {
            last = centroid.position;
            tilting = false;
        }
        onCentroidChanged: {
            if (!active)
                return ;

            cameraController.changeYaw((centroid.position.x - last.x) * 0.3);
            const moved = Qt.point(centroid.position.x - centroid.pressPosition.x, centroid.position.y - centroid.pressPosition.y);
            if (Math.abs(moved.y) > Math.max(2 * dragThreshold, Math.abs(moved.x) / 3))
                tilting = true;

            if (tilting)
                cameraController.changePitch((last.y - centroid.position.y) * 0.3);

            last = centroid.position;
            root.positionChanged();
        }
    }

    // Zoom and rotate with two fingers
    PinchHandler {
        // The fingers never move exactly in one direction. A map that is only zoomed isn't rotated.
        property bool zooming: false
        property bool rotating: false

        target: null
        // the default would allow it to take the fingers from the handler below, at the moment when that one begins
        grabPermissions: PointerHandler.CanTakeOverFromItems | PointerHandler.ApprovesTakeOverByAnything
        onActiveChanged: {
            zooming = rotating = false;
            if (active)
                root.severalFingers = true;

        }
        onScaleChanged: (delta) => {
            if (Math.abs(Math.log2(activeScale)) > 0.05)
                zooming = true;

            if (!zooming)
                return ;

            cameraController.transformAt(centroid.position, Math.log2(delta), 0);
            root.positionChanged();
        }
        onRotationChanged: (delta) => {
            if (Math.abs(activeRotation) > 10)
                rotating = true;

            if (!rotating)
                return ;

            cameraController.transformAt(centroid.position, 0, -delta);
            root.positionChanged();
        }
    }

    // Tilt by moving two fingers up or down together. It gets each event before the PinchHandler, because it is declared
    // after it, and neither of them takes the fingers from the other one: what begins first goes on.
    DragHandler {
        property real last

        target: null
        minimumPointCount: 2
        maximumPointCount: 2
        xAxis.enabled: false
        grabPermissions: PointerHandler.CanTakeOverFromItems | PointerHandler.ApprovesTakeOverByAnything
        onActiveChanged: {
            last = centroid.position.y;
            if (active)
                root.severalFingers = true;

        }
        onCentroidChanged: {
            if (!active)
                return ;

            cameraController.changePitch((last - centroid.position.y) * 0.2);
            last = centroid.position.y;
            root.positionChanged();
        }
    }

    WheelHandler {
        target: null
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: (event) => {
            cameraController.zoomBy(event.angleDelta.y / 120 * 0.5, Qt.point(event.x, event.y));
            root.positionChanged();
        }
    }

    TapHandler {
        acceptedButtons: Qt.LeftButton
        gesturePolicy: TapHandler.DragThreshold
        onTapped: (eventPoint) => {
            root.select(eventPoint.position);
        }
        onLongPressed: root.openMenu(point.position)
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        gesturePolicy: TapHandler.DragThreshold
        onTapped: (eventPoint) => {
            root.openMenu(eventPoint.position);
        }
    }

    // The next gesture begins. It is told first, because it is the last of these handlers.
    PointHandler {
        onActiveChanged: {
            if (active)
                root.severalFingers = false;

        }
    }

}
