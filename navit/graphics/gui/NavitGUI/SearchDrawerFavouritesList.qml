import QtQuick

ListView {
    id: __root

    clip: true
    anchors.fill: parent

    delegate: Rectangle {
        id: element

        height: Theme.touchSize
        width: parent.width
        color: mouseArea.pressed ? Theme.highlight : Theme.surface

        Text {
            text: model.label
            color: Theme.foreground
            font.pixelSize: Theme.textSize
            font.bold: true
            elide: Text.ElideRight
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: Theme.spacing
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
                // they do nothing here, and the menu would be higher than a small screen
                pois: false
                view: false
                showResults: false
                onItemClicked: (action) => {
                    switch (action) {
                    case "addBookmark":
                        __root.model.addAsBookmark(index);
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

                SearchDrawerContextMenu.Entry {
                    text: qsTr("Delete")
                    onTriggered: __root.model.remove(index)
                }

            }

        }

    }

}
