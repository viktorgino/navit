import NavitGUI
import QtQuick
import QtQuick3D

/**
 * The map drawn with Qt Quick 3D. MapViewGpu has replaced it, this one is still there to compare them.
 */
MapViewBase {
    id: root

    readonly property alias view: view3D
    readonly property vector3d routePosition: Qt.vector3d(routeGeometry.origin.x - root.controller.origin.x, 0, root.controller.origin.y - routeGeometry.origin.y)
    readonly property real fogStrength: Math.max(0, Math.min(1, (root.controller.currentPitch - 20) / 20))
    readonly property real fogNear: root.controller.clipFar * 0.43
    readonly property real fogFar: root.controller.clipFar * 0.95

    // A material would convert a property with the type color, and it would be darker
    function toVector(value: color) : vector3d {
        return Qt.vector3d(value.r, value.g, value.b);
    }

    // The scene converts the colour of the background to a linear one, but nothing converts it back
    function toBackground(value: color) : color {
        const convert = (c) => {
            return c <= 0.0031308 ? c * 12.92 : 1.055 * Math.pow(c, 1 / 2.4) - 0.055;
        };
        return Qt.rgba(convert(value.r), convert(value.g), convert(value.b), 1);
    }

    RouteGeometry {
        id: routeGeometry

        route: root.route
    }

    View3D {
        id: view3D

        anchors.fill: parent
        visible: !root.covered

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
                    materials: buildingMaterial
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
            visible: !root.route.empty
            position: root.routePosition
            depthBias: 1e+15
            castsShadows: false
            receivesShadows: false

            materials: RouteMaterial {
                routeColor: root.toVector(root.routeBorderColor)
                halfWidth: root.controller.resolution * 8
            }

        }

        Model {
            geometry: routeGeometry
            visible: !root.route.empty
            position: root.routePosition
            depthBias: 2e+15
            castsShadows: false
            receivesShadows: false

            materials: RouteMaterial {
                routeColor: root.toVector(root.routeColor)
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
                estimated: root.controller.vehicleEstimated
            }

        }

        environment: SceneEnvironment {
            backgroundMode: SceneEnvironment.Color
            clearColor: root.toBackground(Qt.tint(root.tileManager.background, Qt.rgba(root.horizonColor.r, root.horizonColor.g, root.horizonColor.b, root.fogStrength)))
            // the colours of the layout are used as they are
            tonemapMode: SceneEnvironment.TonemapModeNone
            antialiasingMode: root.samples > 1 ? SceneEnvironment.MSAA : SceneEnvironment.NoAA
            antialiasingQuality: root.samples > 2 ? SceneEnvironment.High : SceneEnvironment.Medium
        }

        // The middle of the view can be beside the one of the item, a PerspectiveCamera can't do that
        camera: FrustumCamera {
            readonly property real halfWidth: view3D.height > 0 ? top * view3D.width / view3D.height : top

            position: root.controller.cameraPosition
            eulerRotation: root.controller.cameraRotation
            fieldOfView: root.controller.fieldOfView
            top: clipNear * Math.tan(fieldOfView * Math.PI / 360)
            bottom: -top
            left: -halfWidth * (1 + 2 * root.controller.viewShift)
            right: halfWidth * (1 - 2 * root.controller.viewShift)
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

    MapMaterial {
        id: buildingMaterial

        isBuilding: true
        roofColor: root.toVector(root.tileManager.roofColor)
        wallColor: root.toVector(root.tileManager.wallColor)
    }

    component MapMaterial: CustomMaterial {
        property bool flatGround: false
        property bool isBuilding: false
        property vector3d roofColor
        property vector3d wallColor
        property vector3d fogColor: root.toVector(root.horizonColor)
        property real fogStrength: root.fogStrength
        property real fogNear: root.fogNear
        property real fogFar: root.fogFar

        shadingMode: CustomMaterial.Unshaded
        cullMode: Material.NoCulling
        vertexShader: "qrc:/NavitGUI/shaders/map.vert"
        fragmentShader: "qrc:/NavitGUI/shaders/map.frag"
    }

    component RouteMaterial: CustomMaterial {
        property vector3d routeColor
        property real halfWidth: 1
        property vector3d fogColor: root.toVector(root.horizonColor)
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
