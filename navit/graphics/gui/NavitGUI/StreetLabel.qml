import QtQuick

// The street where the vehicle is
Rectangle {
    id: __root

    //* Empty if it isn't known, nothing is shown then
    property string street: ""
    //* A long name gets smaller letters first, and is cut if that isn't enough
    property real maximumWidth: 1000
    readonly property real fullWidth: Math.ceil(label.implicitWidth + height)

    // not if there is only space for a few letters
    visible: street !== "" && width >= Math.min(fullWidth, height * 4)
    width: Math.min(fullWidth, maximumWidth)
    height: Theme.largeTextSize * 1.4
    color: Theme.surface
    radius: height / 2
    border.color: Theme.border
    border.width: 1

    PlainText {
        id: label

        anchors.centerIn: parent
        width: parent.width - parent.height
        height: parent.height
        text: __root.street
        color: Theme.foreground
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font.pixelSize: Theme.largeTextSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Theme.textSize
    }

}
