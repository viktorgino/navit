/*##^## Designer {
    D{i:0;autoSize:true;height:240;width:1200}D{i:1;anchors_height:240}
}
 ##^##*/

import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    property alias address: addressText.text

    signal routeOverviewClicked()
    signal poisClicked()
    signal addBookmarkClicked()

    Rectangle {
        id: buttonsBackground

        height: parent.height * 0.65
        anchors.right: parent.right
        anchors.left: parent.left
        border.width: 1
        radius: height / 2
        anchors.top: parent.top
        visible: true

        Text {
            id: addressText

            anchors.horizontalCenter: parent.horizontalCenter
            anchors.verticalCenter: parent.verticalCenter
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            Layout.fillHeight: true
            Layout.fillWidth: true
            font.pixelSize: Theme.largeTextSize
        }

    }

    RowLayout {
        id: rowLayout

        height: parent.height * 0.25
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.left: parent.left
        anchors.leftMargin: 0
        spacing: 0

        Rectangle {
            color: Theme.surface
            radius: height / 2
            Layout.fillHeight: true
            Layout.fillWidth: true
            border.width: 1

            Text {
                text: qsTr("Route Overview")
                font.pixelSize: Theme.largeTextSize
                fontSizeMode: Text.HorizontalFit
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
            }

            MouseArea {
                anchors.fill: parent
                onClicked: __root.routeOverviewClicked()
            }

        }

        Rectangle {
            id: rectangle1

            color: Theme.surface
            radius: height / 2
            Layout.fillHeight: true
            Layout.fillWidth: true
            border.width: 1

            Text {
                text: qsTr("POIs")
                anchors.verticalCenter: parent.verticalCenter
                font.pixelSize: Theme.largeTextSize
                anchors.horizontalCenter: parent.horizontalCenter
                fontSizeMode: Text.HorizontalFit
            }

            MouseArea {
                anchors.fill: parent
                onClicked: __root.poisClicked()
            }

        }

        Rectangle {
            id: rectangle

            color: Theme.surface
            radius: height / 2
            Layout.fillHeight: true
            Layout.fillWidth: true
            border.width: 1

            Text {
                text: qsTr("Add as Bookmark")
                fontSizeMode: Text.HorizontalFit
                anchors.horizontalCenter: parent.horizontalCenter
                font.pixelSize: Theme.largeTextSize
                anchors.verticalCenter: parent.verticalCenter
            }

            MouseArea {
                anchors.fill: parent
                onClicked: __root.addBookmarkClicked()
            }

        }

    }

}
