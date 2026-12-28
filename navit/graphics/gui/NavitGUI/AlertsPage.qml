import NavitGUI
import QtQuick

/**
 * The page where the driver chooses what he wants to be told about on his way
 *
 * Nothing of it can be used while driving.
 */
Item {
    id: __root

    required property AlertState alerts
    required property DrivingState driving
    //* Whether there is a voice at all
    property bool hasVoice: true

    signal backRequested()
    signal closeRequested()

    PageHeader {
        id: header

        title: qsTr("Alerts")
        anchors.left: parent.left
        anchors.right: parent.right
        onBackRequested: __root.backRequested()
        onCloseRequested: __root.closeRequested()
    }

    Flickable {
        id: page

        objectName: "alertsPage"
        clip: true
        visible: !__root.driving.reduced
        contentHeight: rows.height
        anchors.topMargin: Theme.spacing
        anchors.top: header.bottom
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.left: parent.left

        PlaceDetails.ScrollMark {
            objectName: "scrollMark"
            view: page
            visible: page.contentHeight > page.height + 1
        }

        Column {
            id: rows

            width: parent.width

            SwitchRow {
                objectName: "levelCrossings"
                width: parent.width
                height: Theme.touchSize
                name: qsTr("Level crossings")
                active: __root.alerts.levelCrossings
                onClicked: __root.alerts.levelCrossings = !__root.alerts.levelCrossings
            }

            SwitchRow {
                objectName: "sharpBends"
                width: parent.width
                height: Theme.touchSize
                name: qsTr("Sharp bends if you are too fast")
                active: __root.alerts.sharpBends
                onClicked: __root.alerts.sharpBends = !__root.alerts.sharpBends
            }

            SwitchRow {
                objectName: "schools"
                width: parent.width
                height: Theme.touchSize
                name: qsTr("Schools on weekdays")
                active: __root.alerts.schools
                onClicked: __root.alerts.schools = !__root.alerts.schools
            }

            SwitchRow {
                objectName: "speedCameras"
                width: parent.width
                height: Theme.touchSize
                name: qsTr("Speed cameras")
                active: __root.alerts.speedCameras
                last: cameraNotice.visible
                onClicked: __root.alerts.speedCameras = !__root.alerts.speedCameras
            }

            // why the switch does nothing here
            Rectangle {
                id: cameraNotice

                width: parent.width
                height: cameraText.height + Theme.spacing * 1.5
                visible: cameraText.text !== ""
                color: Theme.surface

                PlainText {
                    id: cameraText

                    objectName: "cameraNotice"
                    x: Theme.spacing * 1.5
                    width: parent.width - 2 * x
                    text: __root.alerts.cameraNotice
                    wrapMode: Text.Wrap
                    color: Theme.secondary
                    font.pixelSize: Theme.smallTextSize
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.border
                }

            }

            SwitchRow {
                objectName: "alertVoice"
                width: parent.width
                height: Theme.touchSize
                visible: __root.hasVoice
                name: qsTr("Say alerts, too")
                active: __root.alerts.voice
                last: true
                onClicked: __root.alerts.voice = !__root.alerts.voice
            }

        }

    }

    DrivingNotice {
        visible: __root.driving.reduced
        large: true
        anchors.fill: page
        driving: __root.driving
    }

}
