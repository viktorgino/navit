import NavitGUI
import QtQuick
import QtQuick.Layouts

//* What was found for the text in the one search field, or why there is nothing. See NavitResultsModel.
Item {
    id: __root

    required property NavitResultsModel results
    required property DrivingState driving
    required property LinkController links
    //* Who knows the place of the short link in the text, empty if there is none
    readonly property string linkOwner: links.ownerOf(results.text)
    property int boxRadius: 10
    //* The user is where only the other maps can have something, so the way to them comes first
    property bool otherMapsFirst: false
    //* The map can be used to look for the place
    property bool hasMap: true
    //* A text can be typed for the next step only while the vehicle is parked
    readonly property bool canUseSteps: (results.available || results.otherMaps) && !driving.reduced
    readonly property bool isCut: results.cut || list.isCut
    //* There is a route, and the same text can be searched along it
    property bool canBeAlong: false
    //* There is no space for two buttons beside each other
    readonly property bool isNarrow: width < Theme.touchSize * 9
    //* There was not enough time, so somebody may miss something
    readonly property bool isPartial: !results.complete && !results.searching
    //* Nothing was found, or not everything could be searched. A single letter is only the beginning of a text.
    readonly property bool hasMessage: list.count === 0 && linkOwner === "" && results.searchedText !== "" && (results.failedRegions.length > 0 || !results.complete || results.searchedText.trim().length > 1)
    readonly property string failedText: {
        const names = results.failedRegions;
        if (names.length === 0)
            return "";

        return names.length === 1 ? qsTr("The map of %1 can't be searched").arg(Theme.isolated(names[0])) : qsTr("These maps can't be searched: %1").arg(Theme.joined(names, ", "));
    }
    //* The text as it was typed, without a correction
    readonly property string exactTitle: qsTr("Only \"%1\"").arg(Theme.isolated(results.searchedText.trim()))

    //* The user wants to go on with the search step by step
    signal stepsRequested()
    //* The user only wants what is along the route
    signal alongRequested(string text)
    //* The user wants to look for the place on the map
    signal mapRequested()
    //* Something else may be under a finger now
    signal entriesMoved()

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

        // Which text the rows are for, if that isn't what was typed, or if the user didn't want that
        GridLayout {
            readonly property bool isNarrow: __root.isNarrow && correction.implicitWidth + otherText.wantedWidth + Theme.spacing * 2 > __root.width

            Layout.fillWidth: true
            visible: correction.text !== ""
            columns: isNarrow ? 1 : 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            Line {
                id: correction

                Layout.leftMargin: Theme.spacing
                text: {
                    if (__root.hasMessage)
                        return "";

                    return __root.results.exact && __root.results.corrected ? __root.exactTitle : __root.results.correctionTitle;
                }
                font.bold: true
            }

            // The other one of both
            ThemeButton {
                id: otherText

                readonly property real wantedWidth: Math.ceil(metrics.advanceWidth(text)) + radius * 2

                // a long text is shortened, so that the button never leaves the screen
                Layout.preferredWidth: Math.min(wantedWidth, __root.width / 2)
                Layout.fillWidth: parent.isNarrow
                visible: __root.results.corrected && !__root.driving.reduced
                text: __root.results.exact ? __root.results.correctionTitle : __root.exactTitle
                onClicked: {
                    // the button does the opposite in a moment
                    __root.entriesMoved();
                    if (__root.results.exact)
                        __root.results.searchCorrected();
                    else
                        __root.results.searchExactly();
                }

                FontMetrics {
                    id: metrics

                    font.pixelSize: Theme.textSize
                }

            }

        }

        // Navit doesn't ask a website by itself, so this is the question
        PlaceRow {
            objectName: "shortLink"
            Layout.fillWidth: true
            visible: __root.linkOwner !== "" && !__root.driving.reduced
            radius: __root.boxRadius
            index: -1
            name: qsTr("Open this link")
            detail: qsTr("It has to be looked up at %1").arg(Theme.isolated(__root.linkOwner))
            distance: ""
            icon: "assets/ionicons/md-search.svg"
            onClicked: __root.links.lookUp(__root.results.text)
        }

        // The kind of places, and where. A driver sees the closest ones below it, the list has nothing more for him.
        Rectangle {
            id: category

            readonly property bool canOpen: !__root.driving.reduced

            objectName: "category"
            Layout.fillWidth: true
            implicitHeight: canOpen ? Theme.touchSize : categoryTitle.implicitHeight
            visible: categoryTitle.text !== ""
            color: canOpen ? (categoryArea.pressed ? Theme.highlight : Theme.surface) : "transparent"
            radius: __root.boxRadius

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: category.canOpen ? Theme.spacing * 2 : Theme.spacing
                anchors.rightMargin: Theme.spacing * 2
                spacing: Theme.spacing

                Line {
                    id: categoryTitle

                    text: __root.hasMessage ? "" : __root.results.category
                    font.bold: true
                }

                PlainText {
                    visible: category.canOpen
                    text: qsTr("Show all")
                    color: Theme.secondary
                    font.pixelSize: Theme.smallTextSize
                }

                Icon {
                    Layout.preferredWidth: Theme.textSize
                    Layout.preferredHeight: Theme.textSize
                    visible: category.canOpen
                    source: "assets/ionicons/ios-arrow-forward.svg"
                    color: Theme.secondary
                }

            }

            MouseArea {
                id: categoryArea

                anchors.fill: parent
                enabled: category.canOpen
                onClicked: __root.results.openCategory()
            }

        }

        // The list behind the title above has a switch for it
        PlaceRow {
            objectName: "searchAlong"
            Layout.fillWidth: true
            visible: __root.canBeAlong && __root.results.hasPois && !category.visible && !__root.hasMessage && !__root.driving.reduced
            radius: __root.boxRadius
            index: -1
            name: qsTr("Along the route")
            detail: ""
            distance: ""
            icon: "assets/ionicons/md-git-commit.svg"
            onClicked: __root.alongRequested(__root.results.correctedText !== "" && !__root.results.exact ? __root.results.correctedText : __root.results.searchedText)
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

                // only the corners need it, and there is no space for more than two rows above the keys of a small screen
                margin: __root.boxRadius > 0 ? Theme.spacing : 0
                visible: !__root.hasMessage
                model: __root.results
                reduced: __root.driving.reduced
                header: __root.canUseSteps && __root.otherMapsFirst ? otherMaps : null
                footer: lastRows
                // it comes above the first row, where nobody would see it
                onHeaderItemChanged: Qt.callLater(positionViewAtBeginning)
                // the keyboard would cover most of them
                onMovementStarted: OnScreenKeyboard.hide()

                delegate: PlaceRow {
                    required property int rowId
                    required property bool canNavigate
                    required property var model

                    width: ListView.view.width
                    opening: model.opening
                    openingTone: model.openingTone
                    buttonIcon: canNavigate ? "assets/ionicons/md-arrow-forward.svg" : ""
                    onPressedChanged: __root.results.held = pressed
                    onClicked: __root.results.open(rowId)
                    onButtonClicked: __root.results.navigate(rowId)
                }

            }

            // All of it doesn't always fit above the keyboard
            Flickable {
                id: messageArea

                anchors.fill: parent
                clip: true
                visible: __root.hasMessage
                boundsBehavior: Flickable.StopAtBounds
                contentHeight: message.height
                onMovementStarted: OnScreenKeyboard.hide()

                ColumnLayout {
                    id: message

                    x: Theme.spacing * 2
                    y: Math.max(0, (messageArea.height - height) / 2)
                    width: messageArea.width - x * 2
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

                            return __root.results.complete ? qsTr("Nothing found for \"%1\"").arg(Theme.isolated(__root.results.searchedText.trim())) : qsTr("Not everything could be searched in time");
                        }
                    }

                    Line {
                        horizontalAlignment: Text.AlignHCenter
                        maximumLineCount: 2
                        visible: __root.results.searchedRegions.length > 0
                        text: qsTr("Searched in: %1").arg(Theme.joined(__root.results.searchedRegions, ", "))
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: __root.isNarrow ? 1 : 2
                        columnSpacing: Theme.spacing
                        rowSpacing: Theme.spacing

                        MessageButton {
                            visible: !__root.results.complete || __root.results.failedRegions.length > 0
                            primary: true
                            text: qsTr("Try again")
                            onClicked: __root.results.search()
                        }

                        // The user didn't want this, but there is nothing else. A driver can't type another text.
                        MessageButton {
                            visible: __root.results.exact && __root.results.corrected
                            primary: true
                            text: __root.results.correctionTitle
                            onClicked: {
                                __root.entriesMoved();
                                __root.results.searchCorrected();
                            }
                        }

                        MessageButton {
                            visible: __root.canUseSteps
                            text: qsTr("Search step by step")
                            onClicked: __root.stepsRequested()
                        }

                        MessageButton {
                            visible: __root.hasMap && !__root.driving.reduced
                            text: qsTr("Choose on the map")
                            onClicked: __root.mapRequested()
                        }

                    }

                }

            }

        }

        // The rows are right without these maps, so it isn't in front of them. It stays when the list is moved.
        Line {
            objectName: "failedText"
            Layout.leftMargin: Theme.spacing
            visible: text !== ""
            text: __root.hasMessage ? "" : __root.failedText
        }

    }

    Component {
        id: otherMaps

        PlaceRow {
            objectName: "otherMaps"
            width: list.width
            index: -1
            // the steps are for all maps, but here only some of them were searched
            name: __root.results.otherMaps ? qsTr("Other maps: search step by step") : qsTr("Search step by step")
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
                // without a result it would be the first row, and under the finger that wants the first result
                // the steps don't help to find a kind of place, unless there are more of them in the other maps
                active: __root.canUseSteps && !__root.otherMapsFirst && list.count > 0 && (__root.results.otherMaps || __root.results.category === "")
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
