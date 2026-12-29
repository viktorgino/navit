import NavitGUI
import QtQuick

//* A place on the way that the driver should know about: its sign and how far away it is
Rectangle {
    id: __root

    //* See AlertState
    property string image: ""
    property string distance: ""
    //* Of a camera, 0 if it isn't known
    property int limit: 0
    property real signSize: Theme.touchSize * 1.25
    property int textSize: Theme.textSize
    //* As white as beside the road it would dazzle the driver at night
    readonly property real brightness: 1 - Theme.night * 0.2

    // It is about the road, and not about the language
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    implicitWidth: Math.max(signSize, metrics.width) + 2 * Theme.spacing
    implicitHeight: content.height + 2 * Theme.spacing
    color: Theme.surface
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1

    Column {
        id: content

        anchors.centerIn: parent

        Icon {
            id: sign

            objectName: "alertImage"
            width: __root.signSize
            height: width * 0.94
            anchors.horizontalCenter: parent.horizontalCenter
            source: __root.image !== "" ? "assets/alert-" + __root.image + ".svg" : ""
            opacity: __root.brightness

            Rectangle {
                objectName: "alertLimit"
                visible: __root.limit > 0
                width: height
                height: parent.height * 0.5
                radius: height / 2
                color: Theme.surface
                border.color: Theme.foreground
                border.width: height * 0.1
                anchors.right: parent.right
                anchors.rightMargin: -Theme.spacing / 2
                anchors.bottom: parent.bottom

                PlainText {
                    anchors.centerIn: parent
                    text: __root.limit
                    color: Theme.foreground
                    font.pixelSize: Math.round(__root.textSize * 0.85)
                    font.bold: true
                }

            }

        }

        PlainText {
            objectName: "alertDistance"
            visible: text !== ""
            anchors.horizontalCenter: parent.horizontalCenter
            text: __root.distance
            color: Theme.foreground
            font: metrics.font
        }

    }

    // it doesn't get smaller with each position
    TextMetrics {
        id: metrics

        font.pixelSize: Math.round(__root.textSize * 1.6)
        font.bold: true
        text: "0000 m"
    }

}
