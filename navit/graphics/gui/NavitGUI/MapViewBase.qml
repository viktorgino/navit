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
    //* The part of the item that isn't covered, for the vehicle and for zoomToRoute(). All of it if this is empty.
    property alias freeArea: cameraController.freeArea
    //* Show the other routes that the driver can choose. MapView3D can't do it.
    property alias showOtherRoutes: mapRoute.showOthers
    //* Show buildings with their height if the map is tilted
    property bool enable3DBuildings: true
    //* How many samples of each pixel make smooth edges, 1 for none
    property int samples: performance.samples
    //* The most pictures per second, and while somebody moves the map. 0 for as many as the screen can show.
    property alias pictureLimit: clock.limit
    property alias touchPictureLimit: clock.touchLimit
    //* How much of all this fits to the device
    readonly property alias performance: performance
    //* Something else hides all of the map, so it stands still
    property alias covered: clock.covered
    //* Whether anybody can see the map
    readonly property alias watched: clock.watched
    readonly property alias clock: clock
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
    //* Of the routes that can be chosen instead
    readonly property color otherRouteColor: Theme.mix("#8fa3bf", "#66758c", night)
    readonly property color otherRouteBorderColor: Theme.mix("#5c6e88", "#39455a", night)
    //* A gesture with two fingers was made, and one of them may still be there
    property bool severalFingers: false
    //* The gestures of the map never begin on something in front of it. A list in a drawer couldn't be scrolled
    //* otherwise, and a finger that slips on a button would move the map.
    readonly property int gesturePermissions: PointerHandler.CanTakeOverFromHandlersOfDifferentType | PointerHandler.ApprovesTakeOverByAnything
    //* What was below the finger when it was pressed, the map can move before it is lifted
    property var pressedPoi: ({
    })
    //* The two fingers move up or down together
    property bool fingersTilt: false
    readonly property bool twoFingers: firstFinger.active && secondFinger.active
    //* Where the fingers were when the last one was pressed
    property point firstStart
    property point secondStart
    //* Between the fingers
    property real lastMiddle

    signal leftButtonClicked(point position)
    signal rightButtonClicked(point position)
    //* A symbol or a name, see LabelOverlayController::poiAt()
    signal poiClicked(var poi, point position)
    signal positionChanged()
    signal viewChanged()

    function zoomIn(factor) {
        movement.restart();
        cameraController.zoomIn(factor);
    }

    function zoomOut(factor) {
        movement.restart();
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

    //* The map moves around this position when the vehicle isn't beside a drawer any more
    function hold(position) {
        cameraController.hold(position);
    }

    //* For keys, in pixels. A positive x shows more of the right side.
    function moveBy(x, y) {
        const middle = Qt.point(width / 2, height / 2);
        cameraController.grab(middle);
        cameraController.moveGrabbed(Qt.point(middle.x - x, middle.y - y));
        positionChanged();
    }

    function positionOf(coordinate) {
        return cameraController.positionOf(coordinate);
    }

    function coordinateAt(x, y) {
        return cameraController.coordinateAt(x, y);
    }

    function poiAt(position) {
        return labels.poiAt(position.x, position.y);
    }

    function select(position) {
        if (pressedPoi.symbol)
            root.poiClicked(pressedPoi, position);
        else
            root.leftButtonClicked(position);
    }

    // There is no place in the sky that could be opened
    function openMenu(position) {
        if (cameraController.isOnMap(position.x, position.y))
            root.rightButtonClicked(position);

    }

    function pressFinger(pressed) {
        fingersTilt = false;
        if (!pressed)
            return ;

        // the next gesture begins
        if (!twoFingers)
            severalFingers = false;

        firstStart = firstFinger.point.position;
        secondStart = secondFinger.point.position;
    }

    function distance(first, second) {
        return Math.hypot(second.x - first.x, second.y - first.y);
    }

    /**
     * Tilt the map by moving two fingers up or down together
     *
     * A DragHandler for two fingers would measure from where the first one was pressed, and that one may already have
     * moved the map. It would also compete with the PinchHandler for the fingers. What begins first goes on here.
     *
     * If the pictures take long the fingers have moved far when they are seen again, before the PinchHandler could
     * begin. So they only tilt if the distance between them has changed less than their place.
     */
    function moveFingers() {
        if (!twoFingers)
            return ;

        const first = firstFinger.point.position.y;
        const second = secondFinger.point.position.y;
        const middle = (first + second) / 2;
        if (fingersTilt) {
            cameraController.changePitch((lastMiddle - middle) * 0.2);
            positionChanged();
        } else if (!pinch.zooming && !pinch.rotating) {
            const way = first - firstStart.y;
            const otherWay = second - secondStart.y;
            const together = way * otherWay > 0 ? Math.min(Math.abs(way), Math.abs(otherWay)) : 0;
            const apart = distance(firstFinger.point.position, secondFinger.point.position) - distance(firstStart, secondStart);
            if (together > firstFinger.dragThreshold && Math.abs(apart) < together)
                fingersTilt = severalFingers = true;

        }
        lastMiddle = middle;
    }

    onPositionChanged: movement.restart()

    PerformanceState {
        id: performance

        navit: root.navit
    }

    MapCameraController {
        id: cameraController

        viewport: Qt.size(root.width, root.height)
        smallestStep: performance.smallestStep
        onCameraChanged: root.viewChanged()
    }

    MapTileManager {
        id: tiles

        navit: root.navit
        camera: cameraController
        maxTiles: performance.tiles
        maxMegabytes: performance.tileMemory
        threads: performance.tileThreads
        uploadsPerFrame: performance.uploads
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
        // a symbol is as easy to hit as a button
        reach: Theme.touchSize / 2
        maxLabels: performance.labels
    }

    MapClock {
        id: clock

        view: root
        camera: cameraController
        tiles: tiles
        labels: labels
        limit: performance.pictureLimit
        touchLimit: performance.touchPictureLimit
        touched: moveHandler.active || tiltHandler.active || pinch.active || root.twoFingers || movement.running
        onGraphicsFound: (name, software) => {
            performance.setGraphics(name, software);
        }
    }

    FrameAnimation {
        running: clock.everyPicture
        onTriggered: clock.nextPicture(frameTime)
    }

    // The map still moves a bit after the wheel or the buttons were used, and after the fingers were lifted
    Timer {
        id: movement

        interval: 700
    }

    LabelOverlay {
        // above the scene, which is added later
        z: 1
        anchors.fill: parent
        clip: true
        visible: !root.covered
        paced: labels.paced
        model: labels
    }

    // Move the map, the place below the pointer stays there
    DragHandler {
        id: moveHandler

        target: null
        grabPermissions: root.gesturePermissions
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
        id: tiltHandler

        property point last
        // nobody moves the mouse exactly sideways, and a pitch that was set by hand doesn't follow the speed any more
        property bool tilting: false

        target: null
        grabPermissions: root.gesturePermissions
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
        id: pinch

        // The fingers never move exactly in one direction. A map that is only zoomed isn't rotated.
        property bool zooming: false
        property bool rotating: false

        target: null
        grabPermissions: root.gesturePermissions
        onActiveChanged: {
            zooming = rotating = false;
            if (active)
                root.severalFingers = true;

        }
        onScaleChanged: (delta) => {
            if (Math.abs(Math.log2(activeScale)) > 0.05)
                zooming = true;

            if (!zooming || root.fingersTilt)
                return ;

            cameraController.transformAt(centroid.position, Math.log2(delta), 0);
            root.positionChanged();
        }
        onRotationChanged: (delta) => {
            if (Math.abs(activeRotation) > 10)
                rotating = true;

            if (!rotating || root.fingersTilt)
                return ;

            cameraController.transformAt(centroid.position, 0, -delta);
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
        onPressedChanged: {
            if (pressed)
                root.pressedPoi = root.poiAt(point.position);

        }
        onTapped: (eventPoint) => {
            root.select(eventPoint.position);
        }
        onLongPressed: root.openMenu(point.position)
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        gesturePolicy: TapHandler.DragThreshold
        onPressedChanged: {
            if (pressed)
                root.pressedPoi = root.poiAt(point.position);

        }
        onTapped: (eventPoint) => {
            root.openMenu(eventPoint.position);
        }
    }

    // Each of these takes a finger that the other one doesn't have. This only works if they have the same type, so they
    // can't have properties of their own. They are told about it before the other handlers, because they are the last.
    PointHandler {
        id: firstFinger

        onActiveChanged: root.pressFinger(active)
        onPointChanged: root.moveFingers()
    }

    PointHandler {
        id: secondFinger

        onActiveChanged: root.pressFinger(active)
        onPointChanged: root.moveFingers()
    }

}
