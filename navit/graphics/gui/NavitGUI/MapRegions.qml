import NavitGUI
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

/**
 * The page with the maps: what is installed, and what can be loaded. See NavitRegionsModel for its rows.
 *
 * It can be left while a map is loaded, that goes on. Nothing of it can be used while driving.
 */
Item {
    id: __root

    required property MapsController maps
    required property DrivingState driving
    property bool searching: false
    //* What the user wants to do with a map, if something is lost then. He is asked before.
    property string pendingAction: ""
    property var confirmation: ({
    })

    signal backRequested()
    signal closeRequested()
    //* Something else may be at the place where a finger is about to touch the page, also after its first tap
    signal entriesMoved()

    function startSearch() {
        searching = true;
        field.start();
    }

    function endSearch() {
        field.release();
        searching = false;
        regions.search = "";
    }

    function run(action, region) {
        // "Update" becomes "Pause" at the same place
        entriesMoved();
        pendingAction = action;
        confirmation = maps.confirmation(action, region);
        if (confirmation.title === undefined)
            maps.run(action, region);

    }

    onSearchingChanged: list.positionViewAtBeginning()
    Component.onCompleted: maps.seen()
    StackView.onDeactivating: maps.seen()

    NavitRegionsModel {
        id: regions

        maps: __root.maps
        onEntriesMoved: __root.entriesMoved()
    }

    Connections {
        function onReducedChanged() {
            // the driver has something else to do
            __root.endSearch();
            __root.confirmation = {
            };
        }

        target: __root.driving
    }

    PageHeader {
        id: header

        anchors.left: parent.left
        anchors.right: parent.right
        visible: !__root.searching
        title: qsTr("Maps")
        onBackRequested: __root.backRequested()
        onCloseRequested: __root.closeRequested()
    }

    SearchField {
        id: field

        anchors.left: parent.left
        anchors.right: parent.right
        visible: __root.searching
        driving: __root.driving
        open: true
        oneField: true
        hint: qsTr("Name of a region")
        text: regions.search
        onEdited: (text) => {
            regions.search = text;
        }
        onAccepted: OnScreenKeyboard.hide()
        onBackRequested: __root.endSearch()
        onCloseRequested: __root.closeRequested()
    }

    ListView {
        id: list

        //* The buttons don't touch the mark at the edge
        readonly property real rowWidth: width - Theme.spacing
        //* The user is at the beginning. What is new there should be seen, and not be above it.
        property bool atTop: true

        function stayAtTop() {
            if (atTop)
                positionViewAtBeginning();

        }

        objectName: "mapRegions"
        anchors.top: header.bottom
        anchors.topMargin: Theme.spacing
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: !__root.driving.reduced
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        spacing: 1
        model: regions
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
            view: list
        }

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

            width: list.rowWidth
            height: isHeading ? heading.height : isSwitch ? Theme.touchSize : entry.height

            Loader {
                anchors.fill: parent
                active: row.isSwitch

                sourceComponent: SwitchRow {
                    objectName: row.action.action
                    name: row.name
                    active: row.active
                    last: true
                    radius: Theme.radius / 2
                    onClicked: __root.run(row.action.action, "")
                }

            }

            Item {
                id: heading

                readonly property bool hasSearch: row.region === "" && row.isHeading && row.index === regions.searchRow

                width: parent.width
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
                    onClicked: __root.startSearch()
                }

            }

            Rectangle {
                id: entry

                width: parent.width
                height: Math.max(Theme.touchSize, content.implicitHeight + Theme.spacing * 1.5)
                visible: !row.isHeading && !row.isSwitch
                radius: Theme.radius / 2
                color: rowArea.pressed ? Theme.highlight : Theme.surface

                MouseArea {
                    id: rowArea

                    anchors.fill: parent
                    enabled: row.canOpen
                    onClicked: regions.toggle(row.index)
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

    }

    DrivingNotice {
        anchors.fill: list
        visible: __root.driving.reduced
        large: true
        driving: __root.driving
        text: qsTr("Available when parked")
    }

    // The way back stays free: somebody may want to ask the maker of the maps before he answers
    MapsQuestion {
        anchors.fill: list
        visible: active && !__root.driving.reduced
        question: __root.maps.question
        onAnswered: (key, accepted) => {
            // the list is there again
            __root.entriesMoved();
            __root.maps.answer(key, accepted);
        }
    }

    MapsQuestion {
        objectName: "confirmation"
        anchors.fill: list
        visible: active && !__root.driving.reduced
        question: __root.confirmation
        onAnswered: (key, accepted) => {
            __root.entriesMoved();
            __root.confirmation = {
            };
            if (accepted)
                __root.maps.run(__root.pendingAction, key);

        }
    }

    //* A text of a row, there is no space for it if it is empty
    component Line: PlainText {
        width: parent ? parent.width : 0
        visible: text !== ""
        horizontalAlignment: Text.AlignLeft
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
        onClicked: __root.run(offered.action, region)

        TextMetrics {
            id: metrics

            font.pixelSize: Theme.textSize
            text: button.text
        }

    }

}
