import NavitGUI
import QtQuick
import QtQuick.Layouts

//* What was found for the text in the one search field, or why there is nothing. See NavitResultsModel.
Item {
    id: __root

    required property NavitResultsModel results
    required property DrivingState driving
    property int boxRadius: 10
    //* The user is where only the other maps can have something, so the way to them comes first
    property bool otherMapsFirst: false
    //* A text can be typed for the next step only while the vehicle is parked
    readonly property bool canUseSteps: results.otherMaps && !driving.reduced
    readonly property bool isCut: results.cut || list.isCut
    //* There was not enough time, so somebody may miss something
    readonly property bool isPartial: !results.complete && !results.searching
    //* Nothing was found, or not everything could be searched. A single letter is only the beginning of a text.
    readonly property bool hasMessage: list.count === 0 && results.searchedText !== "" && (results.failedRegions.length > 0 || !results.complete || results.searchedText.trim().length > 1)
    readonly property string failedText: {
        const names = results.failedRegions;
        if (names.length === 0)
            return "";

        return names.length === 1 ? qsTr("The map of %1 can't be searched").arg(names[0]) : qsTr("These maps can't be searched: %1").arg(names.join(", "));
    }

    //* The user wants to go on with the search step by step
    signal stepsRequested()
    //* The user wants to look for the place on the map
    signal mapRequested()

    clip: true
    // the finger may still be on a row, and nothing would change any more
    Component.onDestruction: results.held = false

    // The vehicle moves, and the language can be changed. Every few seconds is enough.
    Timer {
        interval: 5000
        repeat: true
        triggeredOnStart: true
        running: __root.visible
        onTriggered: __root.results.updateTexts()
    }

    Connections {
        function onTopRequested() {
            list.positionViewAtBeginning();
        }

        target: __root.results
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing

        // What the rows are for, if that isn't just the text
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacing
            visible: headline.text !== ""
            spacing: Theme.spacing

            Line {
                id: headline

                text: __root.hasMessage ? "" : __root.results.correctionTitle || __root.results.category
                font.bold: true
            }

            // The text as it was typed
            ThemeButton {
                Layout.fillWidth: true
                Layout.maximumWidth: implicitWidth * 4
                visible: __root.results.corrected && !__root.driving.reduced
                text: qsTr("Only \"%1\"").arg(__root.results.searchedText.trim())
                onClicked: __root.results.searchExactly()
            }

        }

        Line {
            Layout.leftMargin: Theme.spacing
            visible: text !== ""
            text: __root.hasMessage ? "" : __root.failedText
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Rectangle {
                anchors.fill: parent
                color: Theme.surface
                radius: __root.boxRadius
            }

            GlanceList {
                id: list

                margin: Theme.spacing
                visible: !__root.hasMessage
                model: __root.results
                reduced: __root.driving.reduced
                header: __root.canUseSteps && __root.otherMapsFirst ? otherMaps : null
                footer: lastRows
                // it comes above the first row, where nobody would see it
                onHeaderItemChanged: Qt.callLater(positionViewAtBeginning)
                // the keyboard would cover most of them
                onMovementStarted: Qt.inputMethod.hide()

                delegate: PlaceRow {
                    required property int rowId
                    required property bool canNavigate

                    width: ListView.view.width
                    buttonIcon: canNavigate ? "assets/ionicons/md-arrow-forward.svg" : ""
                    onPressedChanged: __root.results.held = pressed
                    onClicked: __root.results.open(rowId)
                    onButtonClicked: __root.results.navigate(rowId)
                }

            }

            ColumnLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: Theme.spacing * 2
                anchors.verticalCenter: parent.verticalCenter
                visible: __root.hasMessage
                spacing: Theme.spacing * 2

                Line {
                    horizontalAlignment: Text.AlignHCenter
                    maximumLineCount: 3
                    font.pixelSize: Theme.largeTextSize
                    text: {
                        if (!__root.hasMessage)
                            return "";

                        if (__root.failedText !== "")
                            return __root.failedText;

                        return __root.results.complete ? qsTr("Nothing found for \"%1\"").arg(__root.results.searchedText.trim()) : qsTr("Not everything could be searched in time");
                    }
                }

                Line {
                    horizontalAlignment: Text.AlignHCenter
                    maximumLineCount: 2
                    visible: __root.results.searchedRegions.length > 0
                    text: qsTr("Searched in: %1").arg(__root.results.searchedRegions.join(", "))
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: width < Theme.touchSize * 9 ? 1 : 2
                    columnSpacing: Theme.spacing
                    rowSpacing: Theme.spacing

                    MessageButton {
                        visible: !__root.results.complete || __root.results.failedRegions.length > 0
                        primary: true
                        text: qsTr("Try again")
                        onClicked: __root.results.search()
                    }

                    MessageButton {
                        visible: __root.canUseSteps
                        text: qsTr("Search step by step")
                        onClicked: __root.stepsRequested()
                    }

                    MessageButton {
                        visible: !__root.driving.reduced
                        text: qsTr("Choose on the map")
                        onClicked: __root.mapRequested()
                    }

                }

            }

        }

    }

    Component {
        id: otherMaps

        PlaceRow {
            objectName: "otherMaps"
            width: list.width
            index: -1
            name: qsTr("Other maps: search step by step")
            detail: ""
            distance: ""
            icon: "assets/ionicons/md-list.svg"
            onClicked: __root.stepsRequested()
        }

    }

    Component {
        id: lastRows

        Column {
            width: list.width

            PlaceRow {
                objectName: "tryAgain"
                width: parent.width
                visible: __root.isPartial && list.count > 0 && !__root.driving.reduced
                index: -1
                name: qsTr("Try again")
                detail: qsTr("Not everything could be searched in time")
                distance: ""
                icon: "assets/ionicons/md-refresh.svg"
                onClicked: __root.results.search()
            }

            Loader {
                width: parent.width
                active: __root.canUseSteps && !__root.otherMapsFirst
                visible: active
                sourceComponent: otherMaps
            }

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

    component MessageButton: ThemeButton {
        Layout.fillWidth: true
        Layout.preferredWidth: 1
    }

}
