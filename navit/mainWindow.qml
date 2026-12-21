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
    }

    Settings {
        id: windowSettings

        property alias x: window.x
        property alias y: window.y
        property alias width: window.width
        property alias height: window.height
    }

}
