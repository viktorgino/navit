import NavitGUI
import QtQuick
import QtQuick3D

/**
 * The map drawn with Qt Quick 3D. MapViewGpu is going to replace it.
 */
MapViewBase {
    id: root

    //* Smooth edges, can be disabled if the hardware is too slow for it
    property bool smoothEdges: true
    readonly property alias route: routeGeometry
    readonly property alias view: view3D
    //* Colour of what is far away
    readonly property color horizonColor: root.tileManager.dark ? "#1d2430" : "#dfe9f2"
    readonly property real fogStrength: Math.max(0, Math.min(1, (root.controller.currentPitch - 20) / 20))
    readonly property real fogNear: root.controller.clipFar * 0.3
    readonly property real fogFar: root.controller.clipFar * 0.85

    RouteGeometry {
        id: routeGeometry

        navit: root.navit
        camera: root.controller
    }

    View3D {
        id: view3D

        anchors.fill: parent

        Repeater3D {
            model: root.tileManager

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
                    readonly property real rise: Math.min(1, root.controller.currentPitch / 25)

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
                routeColor: root.tileManager.dark ? "#0f3d91" : "#1a56c4"
                halfWidth: root.controller.resolution * 8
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
                routeColor: root.tileManager.dark ? "#4d8dff" : "#4a90ff"
                halfWidth: root.controller.resolution * 5
            }

        }

        Model {
            readonly property real size: root.controller.resolution * 44

            visible: root.controller.vehicleValid
            position: root.controller.vehiclePosition
            eulerRotation.y: -root.controller.vehicleHeading
            scale: Qt.vector3d(size, size, size)
            materials: solidMaterial
            castsShadows: false
            receivesShadows: false

            geometry: VehicleMarkerGeometry {
            }

        }

        environment: SceneEnvironment {
            backgroundMode: SceneEnvironment.Color
            clearColor: Qt.tint(root.tileManager.background, Qt.rgba(root.horizonColor.r, root.horizonColor.g, root.horizonColor.b, root.fogStrength))
            // the colours of the layout are used as they are
            tonemapMode: SceneEnvironment.TonemapModeNone
            antialiasingMode: root.smoothEdges ? SceneEnvironment.MSAA : SceneEnvironment.NoAA
            antialiasingQuality: SceneEnvironment.High
        }

        camera: PerspectiveCamera {
            position: root.controller.cameraPosition
            eulerRotation: root.controller.cameraRotation
            fieldOfView: root.controller.fieldOfView
            clipNear: root.controller.clipNear
            clipFar: root.controller.clipFar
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
