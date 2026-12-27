import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * Tells why the picture is empty, and leads to the maps
 *
 * It is only there if there is no map at all, see MapsController::noMaps. While the first one is loaded it tells how far
 * that is.
 */
Rectangle {
    id: __root

    required property MapsController maps
    required property DrivingState driving
    property real maximumWidth: 0
    property real maximumHeight: 0

    signal mapsRequested()

    width: Math.min(maximumWidth, Theme.touchSize * 7)
    height: Math.min(maximumHeight, content.implicitHeight + Theme.spacing * 4)
    color: Theme.surface
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1

    // a tap beside the button isn't for the empty map
    MouseArea {
        anchors.fill: parent
    }

    ColumnLayout {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.spacing * 2
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.spacing * 1.5

        PlainText {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            // with a reason there can have been one before, for example on a card that was taken out
            text: __root.maps.noMapsReason !== "" ? qsTr("There is no map now") : qsTr("There is no map yet")
            color: Theme.foreground
            font.pixelSize: Theme.textSize * 1.25
            font.bold: true
        }

        PlainText {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: {
                if (__root.maps.status !== "")
                    return __root.maps.status;

                if (__root.maps.noMapsReason !== "")
                    return __root.maps.noMapsReason;

                return __root.maps.available ? qsTr("With a map of your region Navit works without the internet.") : qsTr("The manual tells how to add one.");
            }
            color: Theme.foreground
            font.pixelSize: Theme.textSize
        }

        ThemeButton {
            Layout.fillWidth: true
            // like the entry in the menu, it isn't there while driving
            visible: __root.maps.available && !__root.driving.reduced
            primary: !__root.maps.busy
            text: __root.maps.status !== "" ? qsTr("Show maps") : qsTr("Choose a map")
            onClicked: __root.mapsRequested()
        }

    }

}
