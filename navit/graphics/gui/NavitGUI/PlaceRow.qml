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
    //* The right button of the mouse does something else than a tap
    property bool hasMenu: false
    //* A long press does the same as the right button
    property bool menuOnHold: hasMenu
    //* A name that is a bit too long gets smaller, for buttons
    property bool fitsName: false
    //* Its menu is open
    property bool selected: false
    //* There is a finger on it
    readonly property bool pressed: rowArea.pressed || buttonArea.pressed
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
            mouse.accepted = __root.menuOnHold;
            if (__root.menuOnHold)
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

        // Names can have line breaks. All of them begin at the same side as the icon, whatever their letters are.
        Column {
            Layout.fillWidth: true

            PlainText {
                width: parent.width
                horizontalAlignment: Text.AlignLeft
                maximumLineCount: 1
                elide: Text.ElideRight
                text: __root.name
                color: Theme.foreground
                fontSizeMode: __root.fitsName ? Text.HorizontalFit : Text.FixedSize
                minimumPixelSize: Theme.smallTextSize
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            PlainText {
                objectName: "detailLine"
                width: parent.width
                visible: text !== ""
                horizontalAlignment: Text.AlignLeft
                maximumLineCount: 1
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
