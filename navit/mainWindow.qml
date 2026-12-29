import NavitGUI
import QtCore
import QtQuick
import QtQuick.Window

Window {
    id: window

    width: 1200
    height: 800
    visible: true
    title: qsTr("Navit")

    MainLayout {
        id: root

        anchors.fill: parent
        anchors.leftMargin: split.active && !cluster.atRight ? split.width : 0
        anchors.rightMargin: split.active && cluster.atRight ? split.width : 0
        // buttons that aren't needed now wait beside it, nobody should see or touch them in the other view
        clip: split.active
    }

    // What the driver needs on the way, on another screen or beside the map. Usually there is nothing.
    ClusterScreen {
        id: cluster

        navit: NavitController
        mainWindow: window
        window: separate.item
    }

    Loader {
        id: separate

        active: cluster.separate

        sourceComponent: ClusterWindow {
            navigation: root.navigationState
            speed: root.speedState
            alert: root.alertState
            guiding: root.guiding
            margin: cluster.margin
        }

    }

    Loader {
        id: split

        // the map needs the space on a screen that isn't wide
        active: cluster.split && window.width > window.height * 1.5
        width: Math.min(cluster.width, window.width / 2)
        height: parent.height
        x: cluster.atRight ? parent.width - width : 0

        sourceComponent: ClusterView {
            navigation: root.navigationState
            speed: root.speedState
            alert: root.alertState
            guiding: root.guiding
            margin: cluster.margin
            insetLeft: cluster.atRight ? 0 : insets.left
            insetTop: insets.top
            insetRight: cluster.atRight ? insets.right : 0
            insetBottom: insets.bottom

            WindowInsets {
                id: insets

                window: split.Window.window
            }

        }

    }

    Settings {
        id: windowSettings

        property alias x: window.x
        property alias y: window.y
        property alias width: window.width
        property alias height: window.height
    }

}
