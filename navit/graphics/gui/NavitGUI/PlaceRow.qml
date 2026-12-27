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
    //* Whether it is open now, empty if that isn't known. The tone is for Theme.openingColor().
    property string opening: ""
    property string openingTone: ""
    //* With its unit, empty if it isn't known
    required property string distance
    //* The row is for a list of possible stops. How much longer the trip takes with this one is at its end then, and the
    //* distance is in the second line, or below the other text if the row is narrow: whether it is open would be cut. The
    //* text can be empty until it is known.
    property bool isStop: false
    property string detour: ""
    //* The pin of a kind of place, or a symbol. A file is from an own layout of the map and keeps its colours.
    required property url icon
    //* Of the button at the end of the row, there is none if this is empty
    property url buttonIcon
    //* The other rows have the button. Its space stays empty, so that the texts of all rows end at the same place.
    property bool hasButton: true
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

        PlaceIcon {
            Layout.preferredWidth: size
            Layout.preferredHeight: size
            visible: source.toString() !== ""
            source: __root.icon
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
                // nobody can go there
                color: __root.hasButton ? Theme.foreground : Theme.secondary
                fontSizeMode: __root.fitsName ? Text.HorizontalFit : Text.FixedSize
                minimumPixelSize: Theme.smallTextSize
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            // the distance is never cut, and the address before anything else
            Row {
                id: secondLine

                readonly property string shownDistance: __root.narrow !== __root.isStop ? __root.distance : ""

                width: parent.width

                SecondLine {
                    id: distanceBefore

                    visible: __root.opening !== "" && secondLine.shownDistance !== ""
                    text: secondLine.shownDistance + " · "
                }

                SecondLine {
                    id: openingText

                    objectName: "openingText"
                    width: Math.min(implicitWidth, secondLine.width - (distanceBefore.visible ? distanceBefore.width : 0))
                    visible: __root.opening !== ""
                    text: __root.opening
                    color: Theme.openingColor(__root.openingTone)
                }

                SecondLine {
                    readonly property real space: secondLine.width - (distanceBefore.visible ? distanceBefore.width : 0) - (openingText.visible ? openingText.width : 0)

                    objectName: "detailLine"
                    width: space
                    // a few letters of an address are of no use
                    visible: text !== "" && (__root.opening === "" || space > Theme.smallTextSize * 4)
                    text: {
                        if (__root.opening !== "")
                            return __root.detail !== "" ? " · " + __root.detail : "";

                        return [secondLine.shownDistance, __root.detail].filter((part) => {
                            return part !== "";
                        }).join(" · ");
                    }
                }

            }

        }

        Column {
            visible: __root.isStop || (!__root.narrow && __root.distance !== "")

            PlainText {
                objectName: "rowEnd"
                anchors.right: parent.right
                visible: text !== ""
                text: __root.isStop ? __root.detour : __root.distance
                color: __root.hasButton ? Theme.foreground : Theme.secondary
                font.pixelSize: Theme.textSize
            }

            SecondLine {
                anchors.right: parent.right
                visible: __root.isStop && __root.narrow && text !== ""
                text: __root.distance
            }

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
                visible: __root.hasButton
                source: __root.buttonIcon
                color: Theme.foreground
            }

            MouseArea {
                id: buttonArea

                anchors.fill: parent
                enabled: __root.hasButton
                onClicked: __root.buttonClicked()
            }

        }

    }

    component SecondLine: PlainText {
        horizontalAlignment: Text.AlignLeft
        maximumLineCount: 1
        elide: Text.ElideRight
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
    }

}
