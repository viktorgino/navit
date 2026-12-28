import NavitGUI
import QtQuick
import QtQuick.Window

/**
 * The guidance on a screen of its own, see ClusterScreen
 *
 * Nothing in it can be used, and it doesn't belong to the window of the map: that one can be minimized.
 */
Window {
    id: __root

    property alias navigation: view.navigation
    property alias speed: view.speed
    property alias alert: view.alert
    property alias guiding: view.guiding
    property alias margin: view.margin

    visible: false
    transientParent: null
    title: qsTr("Navit")
    color: Theme.surface

    ClusterView {
        id: view

        anchors.fill: parent
        // it isn't the screen of the map
        density: Screen.pixelDensity
    }

}
