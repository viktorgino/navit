import NavitGUI
import QtQuick

Rectangle {
    id: __root

    property string distance: ""
    property string street: ""
    property alias icon: directionImage.source
    //* A long name of a street is cut
    property int maximumWidth: 1000

    implicitWidth: directionImage.width + textColumn.width + height
    implicitHeight: textColumn.implicitHeight + Theme.spacing
    color: Theme.surface
    border.color: Theme.border
    border.width: 1
    radius: height / 2

    // it has several colours, and NavigationState chooses the ones for the night
    Icon {
        id: directionImage

        anchors.left: parent.left
        anchors.leftMargin: parent.height * 0.3
        anchors.verticalCenter: parent.verticalCenter
        width: height
        height: parent.height * 0.8
    }

    Column {
        id: textColumn

        anchors.left: directionImage.right
        anchors.leftMargin: parent.height * 0.2
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(Math.max(distanceText.implicitWidth, streetText.implicitWidth), __root.maximumWidth - directionImage.width - __root.height)

        PlainText {
            id: distanceText

            width: parent.width
            elide: Text.ElideRight
            text: __root.distance
            color: Theme.foreground
            font.pixelSize: Theme.hugeTextSize
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: Theme.textSize
        }

        PlainText {
            id: streetText

            width: parent.width
            elide: Text.ElideRight
            text: __root.street
            color: Theme.foreground
            font.pixelSize: Theme.largeTextSize
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: Theme.textSize
        }

    }

}
