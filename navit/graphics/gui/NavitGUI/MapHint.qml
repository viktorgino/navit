import NavitGUI
import QtQuick

//* Tells for a few seconds what to do on the map
Rectangle {
    id: __root

    property real maximumWidth: 0
    //* There is something more important now
    property bool covered: false
    property alias text: label.text
    property alias interval: timer.interval
    //* Something went wrong
    property bool warning: false
    //* It stays until the user has done it, or doesn't want to any more
    property bool stays: false

    //* The user doesn't want to do it, only if it #stays
    signal canceled()

    function show() {
        timer.restart();
    }

    width: Math.min(Math.ceil(label.implicitWidth) + 2 * radius + (stays ? Theme.touchSize : 0), maximumWidth)
    height: Math.max(label.implicitHeight + Theme.spacing * 2, stays ? Theme.touchSize : 0)
    visible: timer.running || (stays && !covered)
    color: Theme.surface
    radius: metrics.height / 2 + Theme.spacing
    border.color: warning ? Theme.warning : Theme.border
    border.width: 1
    onCoveredChanged: {
        if (covered)
            timer.stop();

    }

    Timer {
        id: timer

        interval: 8000
    }

    PlainText {
        id: label

        anchors.fill: parent
        anchors.leftMargin: parent.radius
        anchors.rightMargin: __root.stays ? Theme.touchSize : parent.radius
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: Theme.foreground
        font: metrics.font
        wrapMode: Text.Wrap
        maximumLineCount: 3
        elide: Text.ElideRight
    }

    MouseArea {
        objectName: "cancelHint"
        anchors.right: parent.right
        width: Theme.touchSize
        height: parent.height
        visible: __root.stays
        onClicked: __root.canceled()

        Icon {
            anchors.centerIn: parent
            width: Theme.touchSize * 0.4
            height: width
            source: "assets/ionicons/md-close.svg"
            color: Theme.foreground
        }

    }

    FontMetrics {
        id: metrics

        font.pixelSize: Theme.textSize
    }

}
