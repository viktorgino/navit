import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "icons.js" as Icons

Item {
    id: __root

    property alias results: listView.model
    property int boxRadius: 10

    signal itemClicked(var index)
    signal itemRightClicked(var index)

    clip: true

    Rectangle {
        id: rectangle

        color: Theme.surface
        anchors.fill: parent
        radius: boxRadius
    }

    ListView {
        id: listView

        clip: true
        anchors.fill: parent
        anchors.topMargin: parent.height * 0.05
        anchors.bottomMargin: parent.height * 0.05
        anchors.leftMargin: parent.width * 0.05
        anchors.rightMargin: parent.width * 0.05
        currentIndex: -1

        delegate: Item {
            id: element

            height: Theme.rowHeight * 2
            width: listView.width

            Text {
                id: element1

                text: name
                font.pixelSize: Theme.textSize
                anchors.left: distanceText.right
                font.bold: true
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                id: element2

                text: address
                wrapMode: Text.NoWrap
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.top: element1.bottom
                anchors.left: distanceText.right
                font.bold: false
                font.pixelSize: Theme.smallTextSize
            }

            Text {
                id: distanceText

                width: height * 2
                height: parent.height * 0.8
                text: distance >= 0 ? (distance / 1000).toFixed(1) : ""
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                anchors.left: parent.left
                font.pixelSize: height * 0.8
                anchors.top: parent.top
                anchors.topMargin: 0
            }

            Text {
                id: awayText

                text: qsTr("kilometers away")
                visible: distance >= 0
                anchors.horizontalCenter: distanceText.horizontalCenter
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                anchors.top: distanceText.bottom
                anchors.bottom: parent.bottom
                font.pixelSize: Theme.smallTextSize
            }

            MouseArea {
                id: mouseArea

                anchors.fill: parent
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                onClicked: (mouse) => {
                    if (mouse.button === Qt.LeftButton)
                        __root.itemClicked(index);

                    if (mouse.button === Qt.RightButton)
                        __root.itemRightClicked(index);

                }
                onEntered: {
                    listView.currentIndex = index;
                }
                onPressed: {
                    listView.currentIndex = index;
                }
                onReleased: {
                    listView.currentIndex = -1;
                }
            }

        }

        highlight: Rectangle {
            color: "lightsteelblue"
        }

    }

}
