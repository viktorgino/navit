import NavitGUI
import QtQuick
import QtQuick3D

/**
 * The map drawn by the graphics hardware. Has the same properties, functions and signals as NavitMap.
 */
Item {
    id: root

    property alias navit: cameraController.navit
    readonly property int zoomLevel: Math.round(cameraController.zoomLevel)
    property alias pitch: cameraController.pitch
    property alias orientation: cameraController.orientation
    property alias followVehicle: cameraController.followVehicle
    property alias autoZoom: cameraController.autoZoom
    property alias tracking: cameraController.tracking
    //* Show buildings with their height if the map is tilted
    property bool enable3DBuildings: true
    //* Smooth edges, can be disabled if the hardware is too slow for it
    property bool smoothEdges: true
    readonly property alias controller: cameraController
    readonly property alias tileManager: tiles
    readonly property alias labelController: labels
    readonly property alias route: routeGeometry
    readonly property alias view: view3D
    //* Colour of what is far away
    readonly property color horizonColor: tiles.dark ? "#1d2430" : "#dfe9f2"
    readonly property real fogStrength: Math.max(0, Math.min(1, (cameraController.currentPitch - 20) / 20))
    readonly property real fogNear: cameraController.clipFar * 0.3
    readonly property real fogFar: cameraController.clipFar * 0.85

    signal leftButtonClicked(point position)
    signal rightButtonClicked(point position)
    signal poiClicked(string label, point coordinate, point position)
    signal positionChanged()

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

    function centerOn(coordinate) {
        cameraController.centerOn(coordinate);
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

    MapCameraController {
        id: cameraController

        viewport: Qt.size(root.width, root.height)
    }

    MapTileManager {
        id: tiles

        navit: root.navit
        camera: cameraController
    }

    LabelOverlayController {
        id: labels

        camera: cameraController
        tiles: tiles
    }

    RouteGeometry {
        id: routeGeometry

        navit: root.navit
        camera: cameraController
    }

    FrameAnimation {
        running: cameraController.animating
        onTriggered: cameraController.tick(frameTime)
    }

    View3D {
        id: view3D

        anchors.fill: parent

        Repeater3D {
            model: tiles

            delegate: Node {
                id: tile

                required property meshData ground
                required property meshData buildings
                required property vector3d tilePosition
                required property bool tileVisible
                required property int tileLod

                position: tilePosition
                visible: tileVisible

                Model {
                    materials: groundMaterial
                    // While a tile is loaded, one with less details is shown below its neighbours. The ground doesn't
                    // use the depth buffer, so the tile with more details has to be drawn later.
                    depthBias: tile.tileLod * 1e+12
                    castsShadows: false
                    receivesShadows: false

                    geometry: MeshGeometry {
                        mesh: tile.ground
                    }

                }

                Model {
                    // the buildings rise when the map is tilted
                    readonly property real rise: Math.min(1, cameraController.currentPitch / 25)

                    visible: root.enable3DBuildings && !tile.buildings.empty && rise > 0.02
                    scale: Qt.vector3d(1, rise, 1)
                    materials: solidMaterial
                    castsShadows: false
                    receivesShadows: false

                    geometry: MeshGeometry {
                        mesh: tile.buildings
                    }

                }

            }

        }

        // Everything opaque is sorted by its distance, the bias makes sure that the route is drawn after the ground
        Model {
            geometry: routeGeometry
            visible: !routeGeometry.empty
            position: routeGeometry.position
            depthBias: 1e+15
            castsShadows: false
            receivesShadows: false

            materials: RouteMaterial {
                routeColor: tiles.dark ? "#0f3d91" : "#1a56c4"
                halfWidth: cameraController.resolution * 8
            }

        }

        Model {
            geometry: routeGeometry
            visible: !routeGeometry.empty
            position: routeGeometry.position
            depthBias: 2e+15
            castsShadows: false
            receivesShadows: false

            materials: RouteMaterial {
                routeColor: tiles.dark ? "#4d8dff" : "#4a90ff"
                halfWidth: cameraController.resolution * 5
            }

        }

        Model {
            readonly property real size: cameraController.resolution * 44

            visible: cameraController.vehicleValid
            position: cameraController.vehiclePosition
            eulerRotation.y: -cameraController.vehicleHeading
            scale: Qt.vector3d(size, size, size)
            materials: solidMaterial
            castsShadows: false
            receivesShadows: false

            geometry: VehicleMarkerGeometry {
            }

        }

        environment: SceneEnvironment {
            backgroundMode: SceneEnvironment.Color
            clearColor: Qt.tint(tiles.background, Qt.rgba(root.horizonColor.r, root.horizonColor.g, root.horizonColor.b, root.fogStrength))
            // the colours of the layout are used as they are
            tonemapMode: SceneEnvironment.TonemapModeNone
            antialiasingMode: root.smoothEdges ? SceneEnvironment.MSAA : SceneEnvironment.NoAA
            antialiasingQuality: SceneEnvironment.High
        }

        camera: PerspectiveCamera {
            position: cameraController.cameraPosition
            eulerRotation: cameraController.cameraRotation
            fieldOfView: cameraController.fieldOfView
            clipNear: cameraController.clipNear
            clipFar: cameraController.clipFar
        }

    }

    // The ground is flat. It is drawn in the order of the layout and doesn't use the depth buffer.
    MapMaterial {
        id: groundMaterial

        flatGround: true
        depthDrawMode: Material.NeverDepthDraw
    }

    MapMaterial {
        id: solidMaterial
    }

    LabelOverlay {
        anchors.fill: parent
        clip: true
        model: labels
    }

    // Move the map, the place below the pointer stays there
    DragHandler {
        target: null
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

        target: null
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.ShiftModifier
        maximumPointCount: 1
        onActiveChanged: last = centroid.position
        onCentroidChanged: {
            if (!active)
                return ;

            cameraController.changeYaw((centroid.position.x - last.x) * 0.3);
            cameraController.changePitch((last.y - centroid.position.y) * 0.3);
            last = centroid.position;
            root.positionChanged();
        }
    }

    // Zoom and rotate with two fingers
    PinchHandler {
        target: null
        onScaleChanged: (delta) => {
            cameraController.transformAt(centroid.position, Math.log2(delta), 0);
            root.positionChanged();
        }
        onRotationChanged: (delta) => {
            cameraController.transformAt(centroid.position, 0, -delta);
            root.positionChanged();
        }
    }

    // Tilt by moving two fingers up and down
    DragHandler {
        property real last

        target: null
        minimumPointCount: 2
        maximumPointCount: 2
        xAxis.enabled: false
        grabPermissions: PointerHandler.ApprovesTakeOverByAnything
        onActiveChanged: last = centroid.position.y
        onCentroidChanged: {
            if (!active)
                return ;

            cameraController.changePitch((last - centroid.position.y) * 0.2);
            last = centroid.position.y;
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
        onLongPressed: root.rightButtonClicked(point.position)
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        gesturePolicy: TapHandler.DragThreshold
        onTapped: (eventPoint) => {
            root.rightButtonClicked(eventPoint.position);
        }
    }

    component MapMaterial: CustomMaterial {
        property bool flatGround: false
        property color fogColor: root.horizonColor
        property real fogStrength: root.fogStrength
        property real fogNear: root.fogNear
        property real fogFar: root.fogFar

        shadingMode: CustomMaterial.Unshaded
        cullMode: Material.NoCulling
        vertexShader: "qrc:/NavitGUI/shaders/map.vert"
        fragmentShader: "qrc:/NavitGUI/shaders/map.frag"
    }

    component RouteMaterial: CustomMaterial {
        property color routeColor
        property real halfWidth: 1
        property color fogColor: root.horizonColor
        property real fogStrength: root.fogStrength
        property real fogNear: root.fogNear
        property real fogFar: root.fogFar

        shadingMode: CustomMaterial.Unshaded
        cullMode: Material.NoCulling
        depthDrawMode: Material.NeverDepthDraw
        vertexShader: "qrc:/NavitGUI/shaders/route.vert"
        fragmentShader: "qrc:/NavitGUI/shaders/route.frag"
    }

}
