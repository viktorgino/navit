import QtQuick
import QtQuick.Window

Window {
    width: 200
    height: 200

    Loader {
        id: navit_loader

        anchors.fill: parent
        source: "qrc:/NavitGUI/MainLayout.qml"
    }

}
