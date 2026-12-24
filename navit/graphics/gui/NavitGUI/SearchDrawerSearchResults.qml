import QtQuick

Item {
    id: __root

    property alias results: listView.model
    property int boxRadius: 10
    property alias reduced: listView.reduced
    readonly property alias isCut: listView.isCut
    readonly property alias count: listView.count

    signal itemClicked(var index)
    signal itemRightClicked(var index)

    clip: true

    Rectangle {
        color: Theme.surface
        anchors.fill: parent
        radius: __root.boxRadius
    }

    GlanceList {
        id: listView

        margin: Theme.spacing
        currentIndex: -1

        delegate: Item {
            id: element

            height: Theme.touchSize
            width: listView.width

            Item {
                id: distanceItem

                visible: distance >= 0
                width: awayText.implicitWidth
                height: distanceText.height + awayText.height
                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing
                anchors.verticalCenter: parent.verticalCenter

                PlainText {
                    id: distanceText

                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: distance >= 0 ? (distance / 1000).toFixed(1) : ""
                    color: Theme.foreground
                    font.pixelSize: Theme.largeTextSize
                }

                PlainText {
                    id: awayText

                    anchors.top: distanceText.bottom
                    text: qsTr("kilometers away")
                    color: Theme.secondary
                    font.pixelSize: Theme.smallTextSize
                }

            }

            Column {
                anchors.left: distanceItem.right
                anchors.leftMargin: Theme.spacing * 2
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing
                anchors.verticalCenter: parent.verticalCenter

                PlainText {
                    width: parent.width
                    elide: Text.ElideRight
                    text: name
                    color: Theme.foreground
                    font.pixelSize: Theme.textSize
                    font.bold: true
                }

                PlainText {
                    width: parent.width
                    elide: Text.ElideRight
                    text: address
                    color: Theme.secondary
                    font.pixelSize: Theme.smallTextSize
                }

            }

            MouseArea {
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
            color: Theme.highlight
        }

    }

}
