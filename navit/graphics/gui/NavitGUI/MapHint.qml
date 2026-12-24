import NavitGUI
import QtQuick

//* Tells for a few seconds what to do on the map
Rectangle {
    id: __root

    property real maximumWidth: 0
    //* There is something more important now
    property bool covered: false
    property alias text: label.text

    function show() {
        timer.restart();
    }

    width: Math.min(Math.ceil(label.implicitWidth) + 2 * radius, maximumWidth)
    height: label.implicitHeight + Theme.spacing * 2
    visible: timer.running
    color: Theme.surface
    radius: metrics.height / 2 + Theme.spacing
    border.color: Theme.border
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
        anchors.rightMargin: parent.radius
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: Theme.foreground
        font: metrics.font
        wrapMode: Text.Wrap
        maximumLineCount: 3
        elide: Text.ElideRight
    }

    FontMetrics {
        id: metrics

        font.pixelSize: Theme.textSize
    }

}
