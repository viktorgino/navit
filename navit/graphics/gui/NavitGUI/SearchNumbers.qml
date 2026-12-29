import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * The house numbers of a street, as buttons that can be touched. See NavitHousesModel.
 *
 * What is typed into the field leaves only some of them. If that number isn't in the map the page says so, and offers
 * the closest one. This and the middle of the street have a place of their own, so the numbers don't move.
 */
Item {
    id: __root

    required property NavitHousesModel houses
    readonly property bool isNarrow: width < Theme.touchSize * 9
    //* Why numbers can be missing, or why there are none
    readonly property string problem: {
        if (!houses.loaded)
            return "";

        const names = houses.failedRegions;
        if (names.length > 0)
            return names.length === 1 ? qsTr("The map of %1 can't be searched").arg(Theme.isolated(names[0])) : qsTr("These maps can't be searched: %1").arg(Theme.joined(names, ", "));

        if (!houses.complete)
            return qsTr("Some house numbers can be missing");

        return houses.empty ? qsTr("No house numbers in the map") : "";
    }

    clip: true

    Connections {
        function onTopRequested() {
            list.positionViewAtBeginning();
        }

        target: __root.houses
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        GridLayout {
            Layout.fillWidth: true
            columns: __root.isNarrow ? 2 : 3
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            WideButton {
                objectName: "middleOfStreet"
                // it is always there, also while the numbers are read
                Layout.fillWidth: __root.isNarrow && !nearButton.visible
                text: qsTr("Middle of the street")
                onClicked: __root.houses.chooseStreet()
            }

            WideButton {
                id: nearButton

                objectName: "nearNumber"
                Layout.column: __root.isNarrow ? 1 : 2
                Layout.row: 0
                Layout.fillWidth: __root.isNarrow
                visible: __root.houses.near !== ""
                primary: true
                text: (__root.houses.nearApproximate ? qsTr("Near %1 (approximate)") : qsTr("Near %1")).arg(Theme.isolated(__root.houses.near))
                onClicked: __root.houses.chooseNear()
            }

            Line {
                objectName: "missingNumber"
                Layout.column: __root.isNarrow ? 0 : 1
                Layout.row: __root.isNarrow ? 1 : 0
                Layout.columnSpan: __root.isNarrow ? 2 : 1
                visible: text !== "" || !__root.isNarrow
                horizontalAlignment: __root.isNarrow ? Text.AlignLeft : Text.AlignRight
                text: __root.houses.missing === "" ? "" : qsTr("%1 isn't in the map").arg(Theme.isolated(__root.houses.missing))
                font.bold: true
            }

        }

        RowLayout {
            Layout.fillWidth: true
            visible: __root.problem !== ""
            spacing: Theme.spacing

            Line {
                objectName: "housesProblem"
                text: __root.problem
            }

            WideButton {
                visible: !__root.houses.complete
                text: qsTr("Try again")
                onClicked: __root.houses.search()
            }

        }

        ListView {
            id: list

            readonly property real wantedWidth: Theme.touchSize + Theme.spacing

            objectName: "houseNumbers"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            spacing: Theme.spacing
            model: __root.houses
            // the keyboard would cover most of them
            onMovementStarted: OnScreenKeyboard.hide()

            PlaceDetails.ScrollMark {
                view: list
            }

            Binding {
                target: __root.houses
                property: "columns"
                value: Math.floor(list.width / list.wantedWidth)
                when: list.width > 0
            }

            delegate: Row {
                id: line

                required property var buttons
                required property bool wide

                // The list puts each row at x = 0 whatever that is bound to. From right to left the buttons begin at the
                // other end of the row, which has to be the one of the list.
                width: Theme.mirrored ? list.width : implicitWidth
                spacing: Theme.spacing

                Repeater {
                    model: line.buttons.length

                    NumberButton {
                        required property int index

                        button: line.buttons[index]
                        wide: line.wide
                    }

                }

            }

        }

    }

    component NumberButton: Rectangle {
        id: number

        property var button
        // it is gone for a moment when there are fewer in the line
        readonly property var house: button || {
            "text": "",
            "hint": "",
            "estimated": false,
            "columns": 1
        }
        property bool wide: false
        // with the space behind it, which is where the mark of the list is at the end of the line
        // From right to left the row begins at the edge that cuts the list, and a part of a pixel would cost its border.
        readonly property real unit: Theme.mirrored ? Math.floor(list.width / __root.houses.columns) : list.width / __root.houses.columns

        objectName: "houseNumber"
        width: unit * house.columns - Theme.spacing
        height: Theme.touchSize
        radius: Theme.radius / 2
        color: area.pressed ? Theme.highlight : Theme.surface
        border.color: Theme.border
        border.width: 1

        Column {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: number.wide ? Theme.spacing * 2 : Theme.spacing / 2
            anchors.verticalCenter: parent.verticalCenter

            PlainText {
                width: parent.width
                horizontalAlignment: number.wide ? Text.AlignLeft : Text.AlignHCenter
                maximumLineCount: 1
                elide: Text.ElideRight
                text: number.house.text
                color: number.house.estimated ? Theme.secondary : Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
            }

            PlainText {
                width: parent.width
                visible: text !== ""
                horizontalAlignment: number.wide ? Text.AlignLeft : Text.AlignHCenter
                maximumLineCount: 1
                elide: Text.ElideRight
                text: number.house.hint
                color: Theme.secondary
                font.pixelSize: Theme.smallTextSize
            }

        }

        MouseArea {
            id: area

            anchors.fill: parent
            onClicked: __root.houses.choose(number.house.houseId)
        }

    }

    component Line: PlainText {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        maximumLineCount: 2
        elide: Text.ElideRight
        color: Theme.foreground
        font.pixelSize: Theme.textSize
    }

    component WideButton: ThemeButton {
        id: wideButton

        // a long number is shortened, so that the button never leaves the screen
        Layout.preferredWidth: Math.min(Math.ceil(buttonMetrics.advanceWidth) + Theme.touchSize / 2 + Theme.spacing, __root.width / 2)

        TextMetrics {
            id: buttonMetrics

            text: wideButton.text
            font.pixelSize: Theme.textSize
        }

    }

}
