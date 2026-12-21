import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ListView {
    id: __root

    clip: true
    anchors.fill: parent

    delegate: Item {
        id: element

        height: Theme.rowHeight
        width: parent.width

        Text {
            y: 0
            text: model.label
            font.pixelSize: Theme.textSize
            anchors.left: parent.left
            font.bold: true
            anchors.verticalCenter: parent.verticalCenter
        }

        MouseArea {
            id: mouseArea

            anchors.fill: parent
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            onClicked: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    __root.model.setAsDestination(index);
                else if (mouse.button === Qt.RightButton)
                    contextMenu.popup();
            }
            onPressAndHold: (mouse) => {
                if (mouse.source === Qt.MouseEventNotSynthesized)
                    contextMenu.popup();

            }

            SearchDrawerContextMenu {
                id: contextMenu

                addBookmark: false
                onItemClicked: (action) => {
                    switch (action) {
                    case "addBookmark":
                        __root.model.addAsBookmark(index);
                        break;
                    case "pois":
                        break;
                    case "setPosition":
                        __root.model.setAsPosition(index);
                        break;
                    case "addStop":
                        __root.model.addStop(index, 0);
                        break;
                    case "setDestination":
                        __root.model.setAsDestination(index);
                        break;
                    }
                }

                MenuItem {
                    text: qsTr("Delete")
                    onTriggered: __root.model.remove(index)
                }

            }

        }

    }

}
