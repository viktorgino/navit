import NavitGUI
import QtQuick
import QtQuick.Layouts

//* Tells that something is only available when the vehicle is parked. Passengers can go on, unless the product forbids it.
Rectangle {
    id: root

    required property DrivingState driving
    property alias text: label.text
    //* It is there instead of a whole page, and not only a row
    property bool large: false

    implicitHeight: Theme.touchSize
    color: Theme.surface
    radius: large ? Theme.radius : height / 2

    GridLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: root.large ? Theme.spacing : root.height / 4
        anchors.rightMargin: root.large ? Theme.spacing : 0
        anchors.verticalCenter: parent.verticalCenter
        columns: root.large ? 1 : 2
        columnSpacing: Theme.spacing
        rowSpacing: Theme.spacing * 2

        PlainText {
            id: label

            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: root.large ? Text.AlignHCenter : Text.AlignLeft
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            text: qsTr("Available when parked")
            color: Theme.foreground
            font.pixelSize: Theme.textSize * (root.large ? 1.6 : 1)
        }

        ThemeButton {
            //* For KeyNavigator, a press that was for something else must not end the restrictions
            readonly property bool deliberate: true

            Layout.fillWidth: true
            Layout.preferredWidth: 1
            visible: root.driving.passengerOverride
            text: qsTr("I'm a passenger")
            onClicked: root.driving.allowPassenger()
        }

    }

}
