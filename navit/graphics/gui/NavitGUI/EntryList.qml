import QtQuick
import QtQuick.Layouts

/**
 * The rows of a page where something can be installed, see EntriesModel
 *
 * A row can have a button, and several others when it is open.
 */
ListView {
    id: __root

    //* The buttons don't touch the mark at the edge
    readonly property real rowWidth: width - Theme.spacing
    //* The user is at the beginning. What is new there should be seen, and not be above it.
    property bool atTop: true
    //* The heading where something can be searched, -1 if there is none
    property int searchRow: -1

    //* The user wants something of a row, see EntriesModel::ActionRole
    signal runRequested(string action, string region)
    signal searchRequested()

    function stayAtTop() {
        if (atTop)
            positionViewAtBeginning();

    }

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    spacing: 1
    onMovementStarted: {
        if (OnScreenKeyboard.shown)
            OnScreenKeyboard.hide();

    }
    // new rows above don't change this, only the origin
    onContentYChanged: atTop = atYBeginning
    onOriginYChanged: Qt.callLater(stayAtTop)
    onCountChanged: Qt.callLater(stayAtTop)

    PlaceDetails.ScrollMark {
        objectName: "scrollMark"
        view: __root
    }

    // As wide as the list, which puts each row at x = 0 whatever that is bound to. What is in it leaves the space for the
    // mark, at the end of the line.
    delegate: Item {
        id: row

        required property int index
        required property string kind
        required property string region
        required property int depth
        required property string name
        required property string detail
        required property string problem
        required property string advice
        required property string more
        required property real progress
        required property bool open
        required property bool canOpen
        required property bool active
        required property var action
        required property var moreActions
        readonly property bool isHeading: kind === "heading"
        readonly property bool isSwitch: kind === "switch"

        width: __root.width
        height: isHeading ? heading.height : isSwitch ? Theme.touchSize : entry.height

        Loader {
            anchors.left: parent.left
            width: __root.rowWidth
            height: parent.height
            active: row.isSwitch

            sourceComponent: SwitchRow {
                objectName: row.action.action
                name: row.name
                active: row.active
                last: true
                radius: Theme.radius / 2
                onClicked: __root.runRequested(row.action.action, "")
            }

        }

        Item {
            id: heading

            readonly property bool hasSearch: row.region === "" && row.isHeading && row.index === __root.searchRow

            anchors.left: parent.left
            width: __root.rowWidth
            height: hasSearch ? Theme.touchSize + Theme.spacing : headingText.implicitHeight + Theme.spacing * 2.5
            visible: row.isHeading

            PlainText {
                id: headingText

                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing
                anchors.right: heading.hasSearch ? searchButton.left : parent.right
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.spacing * (heading.hasSearch ? 2 : 0.75)
                elide: Text.ElideRight
                text: row.isHeading ? row.name : ""
                color: Theme.foreground
                font.pixelSize: Theme.textSize * 1.15
                font.bold: true
            }

            ThemeButton {
                id: searchButton

                objectName: "searchRegions"
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.spacing / 2
                visible: heading.hasSearch
                icon: "assets/ionicons/md-search.svg"
                onClicked: __root.searchRequested()
            }

        }

        Rectangle {
            id: entry

            anchors.left: parent.left
            width: __root.rowWidth
            height: Math.max(Theme.touchSize, content.implicitHeight + Theme.spacing * 1.5)
            visible: !row.isHeading && !row.isSwitch
            radius: Theme.radius / 2
            color: rowArea.pressed ? Theme.highlight : Theme.surface

            MouseArea {
                id: rowArea

                anchors.fill: parent
                enabled: row.canOpen
                onClicked: __root.model.toggle(row.index)
            }

            ColumnLayout {
                id: content

                anchors.left: parent.left
                anchors.leftMargin: Theme.spacing + row.depth * Theme.spacing * 2
                anchors.right: parent.right
                anchors.rightMargin: Theme.spacing / 2
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.spacing / 2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing

                    // as large as on the card of a place
                    Icon {
                        Layout.preferredWidth: Math.round(Theme.smallTextSize * 2.2)
                        Layout.preferredHeight: Layout.preferredWidth
                        visible: row.canOpen
                        source: row.open ? "assets/ionicons/md-arrow-dropdown-circle.svg" : "assets/ionicons/md-arrow-dropright-circle.svg"
                        color: Theme.foreground
                    }

                    Column {
                        Layout.fillWidth: true
                        spacing: Theme.spacing / 4

                        Line {
                            text: row.name
                            color: Theme.foreground
                            font.pixelSize: Theme.textSize
                            font.bold: true
                        }

                        Line {
                            objectName: "regionDetail"
                            text: row.detail
                            color: row.kind === "message" ? Theme.foreground : Theme.secondary
                        }

                    }

                    ActionButton {
                        offered: row.action
                        region: row.region
                    }

                }

                // How much of it is done
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.max(4, Theme.spacing * 0.75)
                    Layout.rightMargin: Theme.spacing / 2
                    visible: row.progress >= 0
                    radius: height / 2
                    color: Theme.panel
                    border.color: Theme.secondary
                    border.width: 1

                    Rectangle {
                        anchors.left: parent.left
                        width: parent.width * Math.max(0, row.progress)
                        height: parent.height
                        radius: height / 2
                        color: Theme.accent
                    }

                }

                Line {
                    Layout.fillWidth: true
                    text: row.problem
                    color: Theme.warning
                    font.bold: true
                }

                Line {
                    Layout.fillWidth: true
                    text: row.advice
                    color: Theme.foreground
                }

                Line {
                    Layout.fillWidth: true
                    visible: row.open && text !== ""
                    text: row.more
                }

                Flow {
                    Layout.fillWidth: true
                    visible: (row.moreActions || []).length > 0
                    spacing: Theme.spacing

                    Repeater {
                        model: row.moreActions

                        ActionButton {
                            required property var modelData

                            offered: modelData
                            region: row.region
                        }

                    }

                }

            }

        }

    }

    //* A text of a row, there is no space for it if it is empty
    component Line: PlainText {
        width: parent ? parent.width : 0
        visible: text !== ""
        wrapMode: Text.Wrap
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
    }

    component ActionButton: ThemeButton {
        id: button

        //* With `action` and `text`, empty if there is none. It is undefined for a moment when its row goes away.
        required property var offered
        required property string region

        objectName: (offered && offered.action) || ""
        implicitWidth: Math.max(Theme.touchSize * 1.5, Math.min(Theme.touchSize * 3, metrics.advanceWidth + Theme.spacing * 3))
        visible: text !== ""
        text: (offered && offered.text) || ""
        onClicked: __root.runRequested(offered.action, region)

        TextMetrics {
            id: metrics

            font.pixelSize: Theme.textSize
            text: button.text
        }

    }

}
