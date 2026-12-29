import NavitGUI
import QtQuick

/**
 * The map drawn by the core, and what can be done with it. MapView3D has the same properties, functions and signals.
 *
 * The last picture is moved, scaled and rotated during a gesture. The map is drawn again when it is finished.
 */
NavitMap {
    id: root

    //* A gesture with two fingers was made, and one of them may still be there
    property bool severalFingers: false
    //* The gestures of the map never begin on something in front of it. A list in a drawer couldn't be scrolled
    //* otherwise, and a finger that slips on a button would move the map.
    readonly property int gesturePermissions: PointerHandler.CanTakeOverFromHandlersOfDifferentType | PointerHandler.ApprovesTakeOverByAnything

    signal leftButtonClicked(point position)
    signal rightButtonClicked(point position)
    signal positionChanged()

    //* For keys, in pixels. A positive x shows more of the right side.
    function moveBy(x, y) {
        const middle = Qt.point(width / 2, height / 2);
        followVehicle = false;
        applyGesture(middle, Qt.point(middle.x - x, middle.y - y), 1, 0);
        positionChanged();
    }

    // Move the map
    DragHandler {
        property point last

        target: null
        grabPermissions: root.gesturePermissions
        // two fingers are never lifted at the same time, the last one would move the map by all of its way
        enabled: !root.severalFingers
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.NoModifier
        maximumPointCount: 1
        onActiveChanged: {
            if (active)
                root.followVehicle = false;
            else
                root.applyGesture(centroid.pressPosition, last, 1, 0);
        }
        onCentroidChanged: {
            if (!active)
                return ;

            last = centroid.position;
            root.previewGesture(centroid.pressPosition, last, 1, 0);
            root.positionChanged();
        }
    }

    // Rotate and tilt with the mouse
    DragHandler {
        property int startPitch
        property int startOrientation

        target: null
        grabPermissions: root.gesturePermissions
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.ShiftModifier
        maximumPointCount: 1
        onActiveChanged: {
            if (!active)
                return ;

            startPitch = root.pitch;
            startOrientation = Math.max(root.orientation, 0);
        }
        onCentroidChanged: {
            if (!active)
                return ;

            const dx = centroid.position.x - centroid.pressPosition.x;
            const dy = centroid.position.y - centroid.pressPosition.y;
            root.turnByHand((startOrientation + Math.round(dx / 5) % 360 + 360) % 360, Math.max(0, Math.min(60, startPitch - Math.round(dy / 5))));
            root.positionChanged();
        }
    }

    // Move, zoom and rotate with two fingers. A map that is only zoomed still follows the vehicle, so it isn't moved.
    PinchHandler {
        id: pinch

        property point start
        property point last
        property real lastZoom
        property real lastRotation

        function preview() {
            if (!active)
                return ;

            lastZoom = activeScale;
            // the fingers never move exactly in one direction
            lastRotation = Math.abs(activeRotation) > 10 ? activeRotation : 0;
            if (lastRotation !== 0)
                root.followVehicle = false;

            last = root.followVehicle ? start : centroid.position;
            root.previewGesture(start, last, lastZoom, lastRotation);
            root.positionChanged();
        }

        target: null
        grabPermissions: root.gesturePermissions
        onActiveChanged: {
            if (active) {
                root.severalFingers = true;
                start = centroid.position;
                preview();
            } else {
                root.applyGesture(start, last, lastZoom, lastRotation);
            }
        }
        onActiveScaleChanged: preview()
        onActiveRotationChanged: preview()
        onActiveTranslationChanged: preview()
    }

    WheelHandler {
        // of a touch pad, a mouse has steps of 120
        property real rest: 0

        target: null
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: (event) => {
            rest += event.angleDelta.y;
            for (; rest >= 120; rest -= 120) root.zoomInToPoint(2, event.x, event.y)
            for (; rest <= -120; rest += 120) root.zoomOutFromPoint(2, event.x, event.y)
            root.positionChanged();
        }
    }

    TapHandler {
        acceptedButtons: Qt.LeftButton
        gesturePolicy: TapHandler.DragThreshold
        onTapped: (eventPoint) => {
            root.leftButtonClicked(eventPoint.position);
        }
        onLongPressed: root.rightButtonClicked(point.position)
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        gesturePolicy: TapHandler.DragThreshold
        onTapped: (eventPoint) => {
            root.rightButtonClicked(eventPoint.position);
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
