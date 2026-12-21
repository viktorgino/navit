import QtQuick 2.2
import QtQuick.Window 2.0

Window {
    width: 200
    height: 200

    Loader {
        id: navit_loader

        anchors.fill: parent
        source: "qrc:/NavitGUI/MainLayout.qml"
    }

}
