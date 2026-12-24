import NavitGUI
import QtQuick
import QtQuick.Layouts

//* One place in a list. The models of all lists of places have roles with the names of the properties that are required.
Rectangle {
    id: __root

    required property int index
    required property string name
    //* What tells it apart from others with the same name, usually where it is
    required property string detail
    //* With its unit, empty if it isn't known
    required property string distance
    required property url icon
    //* Transparent to keep the colours of the icon
    property color iconColor: Theme.foreground
    //* Of the button at the end of the row, there is none if this is empty
    property url buttonIcon
    //* A long press and the right button of the mouse do something else than a tap
    property bool hasMenu: false
    //* Its menu is open
    property bool selected: false
    //* The name needs all of the width, the distance is in the second line then
    readonly property bool narrow: width < Theme.touchSize * 7

    signal clicked()
    signal menuRequested(point position)
    signal buttonClicked()

    implicitHeight: Theme.touchSize
    color: rowArea.pressed || selected ? Theme.highlight : Theme.surface

    MouseArea {
        id: rowArea

        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: (mouse) => {
            if (mouse.button === Qt.LeftButton)
                __root.clicked();
            else if (__root.hasMenu)
                __root.menuRequested(Qt.point(mouse.x, mouse.y));
        }
        onPressAndHold: (mouse) => {
            // it is still a tap otherwise
            mouse.accepted = __root.hasMenu;
            if (__root.hasMenu)
                __root.menuRequested(Qt.point(mouse.x, mouse.y));

        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacing
        anchors.rightMargin: button.visible ? 0 : Theme.spacing
        spacing: Theme.spacing

        Icon {
            Layout.preferredWidth: Theme.largeTextSize
            Layout.preferredHeight: Theme.largeTextSize
            visible: source.toString() !== ""
            source: __root.icon
            color: __root.iconColor
        }

        Column {
            Layout.fillWidth: true

            PlainText {
                width: parent.width
                elide: Text.ElideRight
                text: __root.name
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            PlainText {
                width: parent.width
                visible: text !== ""
                elide: Text.ElideRight
                // the distance is never cut
                text: __root.narrow ? [__root.distance, __root.detail].filter((part) => {
                    return part !== "";
                }).join(" · ") : __root.detail
                color: Theme.secondary
                font.pixelSize: Theme.smallTextSize
            }

        }

        PlainText {
            visible: !__root.narrow && text !== ""
            text: __root.distance
            color: Theme.foreground
            font.pixelSize: Theme.textSize
        }

        Item {
            id: button

            Layout.preferredWidth: Theme.touchSize
            Layout.fillHeight: true
            visible: __root.buttonIcon.toString() !== ""

            Rectangle {
                anchors.fill: parent
                visible: buttonArea.pressed
                color: Theme.highlight
            }

            Icon {
                anchors.centerIn: parent
                width: Theme.largeTextSize
                height: width
                source: __root.buttonIcon
                color: Theme.foreground
            }

            MouseArea {
                id: buttonArea

                anchors.fill: parent
                onClicked: __root.buttonClicked()
            }

        }

    }

}
