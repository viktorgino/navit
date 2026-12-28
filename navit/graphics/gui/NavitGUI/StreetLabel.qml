import QtQuick

// The street where the vehicle is
Rectangle {
    id: __root

    //* Empty if it isn't known, nothing is shown then
    property string street: ""
    //* There is no position in a tunnel, this is where the vehicle probably is
    property bool estimated: false
    //* A long name gets smaller letters first, and is cut if that isn't enough
    property real maximumWidth: 1000
    readonly property real lineHeight: Theme.largeTextSize * 1.4
    readonly property real fullWidth: Math.ceil(Math.max(label.implicitWidth, estimated ? notice.implicitWidth : 0) + lineHeight)
    // not if there is only space for a few letters
    readonly property bool hasSpace: maximumWidth >= Math.min(fullWidth, lineHeight * 4)
    //* The driver always has to see that his position is estimated, so this needs another place without the street
    readonly property bool onlyNotice: estimated && !hasSpace

    visible: estimated || (street !== "" && hasSpace)
    width: onlyNotice ? Math.ceil(notice.implicitWidth + lineHeight) : Math.min(fullWidth, maximumWidth)
    height: (label.visible ? lineHeight : 0) + (estimated ? lineHeight * 0.75 : 0)
    color: Theme.surface
    radius: lineHeight / 2
    border.color: Theme.border
    border.width: 1

    PlainText {
        id: label

        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width - __root.lineHeight
        height: __root.lineHeight
        visible: text !== "" && !__root.onlyNotice
        text: __root.street
        color: Theme.foreground
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font.pixelSize: Theme.largeTextSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Theme.textSize
    }

    PlainText {
        id: notice

        anchors.bottom: parent.bottom
        anchors.bottomMargin: label.visible ? __root.lineHeight * 0.1 : 0
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width - __root.lineHeight * 0.6
        height: __root.lineHeight * 0.75
        visible: __root.estimated
        text: qsTr("Estimated position")
        color: Theme.foreground
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font.pixelSize: Theme.textSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Theme.smallTextSize
    }

}
