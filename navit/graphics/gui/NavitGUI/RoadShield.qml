import QtQuick

//* The number of a road as it is on signs and maps
Rectangle {
    id: __root

    property alias text: label.text
    //* The colours of its country, see core/road_signs.h. If they aren't known it only has a frame in the colour of the text around it.
    property color background: "transparent"
    property color foreground: Theme.foreground
    property real maximumWidth: 1000
    property int textSize: Theme.signTextSize

    width: Math.min(Math.ceil(label.implicitWidth + height * 0.5), maximumWidth)
    height: Math.ceil(label.implicitHeight * 1.1)
    color: background
    radius: height * 0.18
    border.color: foreground
    border.width: Math.max(1, Math.round(height / 18))

    PlainText {
        id: label

        anchors.centerIn: parent
        width: parent.width - parent.height * 0.3
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        color: __root.foreground
        font.bold: true
        font.pixelSize: __root.textSize
    }

}
