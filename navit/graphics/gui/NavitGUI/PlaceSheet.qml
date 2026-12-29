import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * What can be done with the place that is selected
 *
 * There is always enough space for the address, so that the buttons don't move when it is found.
 *
 * A place near the route becomes a stop with one tap: it is known between which others it has to be, and the button
 * tells how much longer the trip takes. For the other ones there is a page with the position among the others. It is
 * also behind "More", for somebody who wants to go somewhere else first.
 *
 * If the map has details like the opening hours, the most important ones are below the address: whether it is open now
 * comes first. Only for a charging station or a car park that never closes the plugs and the price are before that. All
 * of them are shown after a tap on the text. They are often found after the sheet has opened, and then they get a line
 * that was already there. If also the address comes later, it is shortened until the user opens the sheet, so that it
 * never grows by itself. It grows to the top, so the buttons below stay where they are.
 *
 * While driving there is only what can be used at a glance. What is needed less often is on a page of its own.
 */
Rectangle {
    id: __root

    required property PlaceController place
    required property RouteController route
    required property DrivingState driving
    required property SavedPlaces places
    //* The user looks for "home" or "work" on the map, then nothing else can be done with the place. Empty otherwise.
    property string choosing: ""
    //* For the opened form, there may be more details than space
    property real maximumHeight: Infinity
    //* What to do as soon as the name of the place is known, empty if there is nothing
    property string action: ""
    property bool saved: false
    property bool copied: false
    property bool choosingStop: false
    property bool showingMore: false
    //* The user wants to see all details
    property bool opened: false
    //* The whole address of a website, while the user decides if he wants to open it
    property string website: ""
    readonly property bool hasDetails: place.details.length > 0 && !driving.reduced
    readonly property bool showsDetails: opened && hasDetails && !choosingStop
    //* The texts have to fit into the space that there was before they were known
    readonly property bool compact: place.describedLater && !showsDetails
    //* The place was found in a list, and there is a button to go back to it
    property bool canGoBack: false
    //* It is a street of the results, and its house numbers can be shown instead of the card
    readonly property bool hasNumbers: place.hasNumbers && canGoBack && !driving.reduced && !choosingStop
    //* Index of the new stop among the destinations
    property int stopPosition: 0
    //* The destinations that the index is for
    property var stops: []
    readonly property var destinations: route.destinations

    //* The user doesn't need the place any more
    signal closed()
    //* The user wants to look at the other results
    signal backRequested()
    //* The user wants to choose a house of the street
    signal numbersRequested()
    //* The place is about to become a destination or a stop
    signal aboutToNavigate()
    //* The place belongs to the route now
    signal navigated()
    //* The place is the "home" or the "work" of the user
    signal ownPlaceRequested(string kind, string label, point coordinate)

    function reset() {
        action = "";
        saved = false;
        copied = false;
        choosingStop = false;
        showingMore = false;
        closeDetails();
    }

    function closeDetails() {
        opened = false;
        website = "";
    }

    //* What is left between the texts at the top and the buttons, as long as it can be used
    function middleHeight(wanted) {
        const page = showingMore ? moreActions : actions;
        const buttons = website === "" ? page.implicitHeight : Theme.touchSize;
        const others = header.implicitHeight + buttons + Theme.spacing * 6 + 2;
        return Math.min(wanted, Math.max(Theme.touchSize, maximumHeight - others));
    }

    function suggestStop() {
        // a copy: until Qt 6.8 the list of a property changes with it, also in a variable
        stops = route.destinations.slice();
        stopPosition = suggestion.position >= 0 ? suggestion.position : route.bestStopPosition(place.coordinate);
    }

    function chooseStop() {
        suggestStop();
        showingMore = false;
        choosingStop = true;
    }

    function start(name) {
        action = name;
        place.requestLabel();
    }

    function finish() {
        const name = action;
        action = "";
        switch (name) {
        case "navigate":
            aboutToNavigate();
            route.setDestination(place.label, place.coordinate);
            navigated();
            break;
        case "look":
            // a tap on the map can be a mistake
            aboutToNavigate();
            route.lookAtDestination(place.label, place.coordinate);
            navigated();
            break;
        case "addStop":
            aboutToNavigate();
            route.addStop(place.label, place.coordinate, stopPosition);
            navigated();
            break;
        case "addBestStop":
            aboutToNavigate();
            // the vehicle may have reached another stop since the place was opened
            route.addStop(place.label, place.coordinate, -1);
            navigated();
            break;
        case "save":
            route.addBookmark(place.label, place.coordinate);
            saved = true;
            break;
        case "home":
        case "work":
            showingMore = false;
            ownPlaceRequested(name, place.label, place.coordinate);
            break;
        }
    }

    // The second tap of a double tap doesn't call the number that has come under the finger
    onOpenedChanged: settling.restart()
    onWebsiteChanged: settling.restart()
    onShowingMoreChanged: settling.restart()
    implicitWidth: Theme.touchSize * 6
    implicitHeight: content.implicitHeight + Theme.spacing * 2
    color: Theme.panel
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1

    Connections {
        function onPlaceChanged() {
            __root.reset();
        }

        function onLabelReady() {
            __root.finish();
        }

        target: __root.place
    }

    Connections {
        // a stop was reached, or the navigation has ended
        function onDestinationsChanged() {
            const left = __root.route.destinations;
            const passed = __root.stops.length - left.length;
            if (passed >= 0 && left.every((name, i) => {
                return name === __root.stops[i + passed];
            })) {
                // the new stop stays between the same ones
                __root.stops = left.slice();
                __root.stopPosition = Math.max(0, __root.stopPosition - passed);
            } else {
                __root.suggestStop();
            }
            if (left.length === 0)
                __root.choosingStop = false;

        }

        target: __root.route
    }

    Connections {
        function onReducedChanged() {
            __root.closeDetails();
            __root.showingMore = false;
            if (["home", "work"].includes(__root.action))
                __root.action = "";

            settling.restart();
        }

        target: __root.driving
    }

    KeyScope {
        page: [__root.website !== "", __root.showingMore, __root.choosingStop].join()
        onBackRequested: {
            if (__root.website !== "")
                __root.website = "";
            else if (__root.choosingStop)
                __root.choosingStop = false;
            else if (__root.showingMore)
                __root.showingMore = false;
            else if (__root.opened)
                __root.closeDetails();
            else if (__root.canGoBack)
                __root.backRequested();
            else
                __root.closed();
        }
    }

    Timer {
        id: settling

        interval: 400
    }

    StopSuggestion {
        id: suggestion

        navit: NavitController
        place: __root.place.coordinate
        active: __root.visible && __root.destinations.length > 0 && __root.choosing === ""
    }

    // Nothing gets to the map behind it
    Blocker {
    }

    ColumnLayout {
        id: content

        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        RowLayout {
            id: header

            spacing: Theme.spacing

            ThemeButton {
                id: backButton

                objectName: "placeBack"
                Layout.alignment: Qt.AlignTop
                // the second page has its own button for the first one
                visible: __root.canGoBack && !__root.choosingStop && __root.website === ""
                icon: "assets/ionicons/md-arrow-back.svg"
                onClicked: __root.backRequested()
            }

            PlaceIcon {
                id: placeIcon

                objectName: "placeIcon"
                Layout.alignment: Qt.AlignTop
                Layout.leftMargin: backButton.visible ? 0 : Theme.spacing
                Layout.preferredWidth: size
                Layout.preferredHeight: size
                visible: source.toString() !== ""
                source: __root.place.icon
            }

            Column {
                id: texts

                objectName: "placeTexts"
                Layout.fillWidth: true
                Layout.leftMargin: placeIcon.visible ? 0 : Theme.spacing
                Layout.minimumHeight: Math.ceil(metrics.lineSpacing) * 2 + kindLine.implicitHeight * 2
                // some fonts have higher lines
                Layout.maximumHeight: __root.compact ? Layout.minimumHeight : Infinity

                Line {
                    readonly property string stop: __root.destinations[__root.stopPosition - 1] ?? ""

                    visible: __root.choosingStop
                    text: stop ? qsTr("After %1").arg(Theme.isolated(stop)) : qsTr("First stop")
                }

                PlainText {
                    id: titleLine

                    // One of the two lines below it can be seen. They can't be asked: which one it is depends on the number
                    // of lines here, and that on the height.
                    readonly property bool isDescribed: !__root.choosingStop && (__root.place.kind !== "" || kindLine.distance !== "" || (__root.place.where !== "" && !__root.driving.reduced))

                    width: parent.width
                    // Each line needs whole pixels. It is only as high as it has to be if more is known.
                    height: isDescribed ? undefined : Math.ceil(metrics.lineSpacing) * 2
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    text: __root.place.title || __root.place.label
                    color: Theme.foreground
                    font.pixelSize: Theme.textSize
                    font.bold: true

                    FontMetrics {
                        id: metrics

                        font.pixelSize: Theme.textSize
                        font.bold: true
                    }

                }

                Line {
                    readonly property string stop: __root.destinations[__root.stopPosition] ?? ""

                    visible: __root.choosingStop
                    text: stop ? qsTr("Before %1").arg(Theme.isolated(stop)) : qsTr("New destination")
                }

                Line {
                    id: kindLine

                    // a point on the map is only its address
                    // Near the route it is the way there, like in the list where the place was found
                    readonly property string distance: __root.place.title || __root.driving.reduced ? suggestion.distance || __root.place.distance : ""
                    // there is no line for the address if the title or one of the texts below it needs two of them
                    readonly property bool hasWhere: (__root.compact && (titleLine.lineCount > 1 || __root.place.withoutNumbers) || details.wraps) && !__root.driving.reduced

                    objectName: "kindLine"
                    visible: !__root.choosingStop && text !== ""
                    text: Theme.joined([__root.place.kind, distance, hasWhere ? __root.place.where : ""])
                }

                Line {
                    id: whereLine

                    visible: !__root.choosingStop && !__root.driving.reduced && !kindLine.hasWhere && text !== ""
                    wrapMode: Text.Wrap
                    // the second one is instead of the second one of the title, all of it is only there if it is open
                    maximumLineCount: __root.showsDetails ? 3 : (__root.compact || titleLine.lineCount > 1 ? 1 : 2)
                    text: __root.place.where
                }

                Item {
                    id: details

                    readonly property bool hasOpening: __root.place.opening !== "" && !__root.hasNumbers && !__root.place.withoutNumbers
                    //* Nobody wonders about it, so it is behind the summary, and only a word if there is no space for more
                    readonly property bool opensLast: hasOpening && __root.place.openingExpected && positionLine.isSummary && __root.place.summary !== "" && !__root.driving.reduced
                    readonly property bool isLong: hasOpening && !opensLast && openingMetrics.advanceWidth > openingLine.space
                    //* The state has two lines, the one of the address is left out for it
                    readonly property bool wraps: isLong && titleLine.lineCount === 1 && !__root.showsDetails

                    width: parent.width
                    height: Math.max(positionLine.implicitHeight, openingLine.implicitHeight)
                    // a driver only sees whether it is open
                    visible: !__root.choosingStop && (!__root.driving.reduced || hasOpening)

                    TextMetrics {
                        id: openingMetrics

                        font: openingLine.font
                        text: details.opensLast ? Theme.following(__root.place.opening) : __root.place.opening
                    }

                    TextMetrics {
                        id: summaryMetrics

                        font: positionLine.font
                        text: __root.place.summary
                    }

                    Line {
                        id: openingLine

                        readonly property real space: parent.width - (arrow.visible ? arrow.width : 0)
                        readonly property real start: details.opensLast ? positionLine.width : 0

                        objectName: "openingLine"
                        x: Theme.placed(start, width, parent.width)
                        width: details.isLong ? space : Math.min(implicitWidth, space)
                        visible: details.hasOpening
                        wrapMode: details.isLong ? Text.Wrap : Text.NoWrap
                        maximumLineCount: details.wraps || __root.showsDetails ? 2 : 1
                        text: {
                            if (details.opensLast)
                                return positionLine.fullWidth + Math.ceil(openingMetrics.advanceWidth) <= space ? openingMetrics.text : Theme.following(__root.place.openingBrief);

                            return details.isLong && maximumLineCount === 1 ? __root.place.openingBrief : __root.place.opening;
                        }
                        color: Theme.openingColor(__root.place.openingTone)
                        font.bold: true
                    }

                    Line {
                        id: positionLine

                        // the details are more useful, and the position is there if they are open
                        readonly property bool isSummary: __root.hasDetails && !__root.opened
                        // it is already the label as long as there is no better one
                        readonly property string rest: isSummary ? __root.place.summary : (__root.place.label === __root.place.position ? "" : __root.place.position)
                        readonly property bool isAfterState: openingLine.visible && !details.opensLast
                        //* Of the summary, if nothing is cut
                        readonly property real fullWidth: Math.ceil(summaryMetrics.advanceWidth) + 1
                        readonly property real start: isAfterState ? openingLine.width : 0

                        objectName: "summaryLine"
                        x: Theme.placed(start, width, parent.width)
                        width: details.opensLast ? Math.min(fullWidth, openingLine.space - openingLine.width) : openingLine.space - start
                        // A few letters behind the state are of no use, half of a position even less. A driver has no time for them.
                        visible: !isAfterState || (!__root.driving.reduced && rest !== "" && width >= (isSummary ? Theme.smallTextSize * 4 : implicitWidth))
                        wrapMode: Text.Wrap
                        maximumLineCount: __root.place.withoutNumbers && titleLine.lineCount === 1 ? 2 : 1
                        text: {
                            if (__root.hasNumbers)
                                return qsTr("House number...");

                            // the position doesn't help somebody who looks for a house
                            if (__root.place.withoutNumbers)
                                return qsTr("No house numbers in the map");

                            return isAfterState && rest !== "" ? Theme.following(rest) : rest;
                        }
                        color: __root.hasNumbers ? Theme.accent : isSummary ? Theme.foreground : Theme.secondary
                    }

                    Icon {
                        id: arrow

                        objectName: "detailsArrow"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        visible: __root.hasDetails || __root.hasNumbers
                        // it is higher than its line, but not by so much that it covers the one above
                        width: Math.round(Theme.smallTextSize * 2.2)
                        height: width
                        source: __root.hasNumbers ? "assets/ionicons/ios-arrow-forward.svg" : __root.opened ? "assets/ionicons/md-arrow-dropdown-circle.svg" : "assets/ionicons/md-arrow-dropup-circle.svg"
                        color: Theme.accent
                    }

                }

            }

            ThemeButton {
                Layout.alignment: Qt.AlignTop
                icon: "assets/ionicons/md-close.svg"
                onClicked: __root.closed()
            }

        }

        Separator {
        }

        PlaceDetails {
            objectName: "placeDetails"
            Layout.fillWidth: true
            Layout.preferredHeight: __root.middleHeight(implicitHeight)
            visible: __root.showsDetails && __root.website === ""
            lines: __root.place.details
            hours: __root.place.hoursTable
            canCall: __root.place.canCall
            canBrowse: __root.place.canBrowse
            onCallRequested: (target) => {
                __root.place.open(target);
            }
            onWebsiteRequested: (target) => {
                __root.website = target;
            }
        }

        // The name of a website can be made to look like another one, so the user sees all of it before it is opened
        Flickable {
            id: websitePage

            objectName: "websitePage"
            Layout.fillWidth: true
            Layout.preferredHeight: __root.middleHeight(address.height)
            visible: __root.showsDetails && __root.website !== ""
            contentHeight: address.height
            boundsBehavior: Flickable.StopAtBounds
            clip: true

            PlaceDetails.ScrollMark {
                objectName: "websiteScroll"
                view: websitePage
            }

            PlainText {
                id: address

                x: Theme.spacing
                width: parent.width - 2 * Theme.spacing
                wrapMode: Text.WrapAnywhere
                text: __root.website
                color: Theme.foreground
                font.pixelSize: Theme.textSize
            }

        }

        Separator {
        }

        GridLayout {
            Layout.fillWidth: true
            visible: __root.showsDetails && __root.website !== ""
            columns: 2
            columnSpacing: Theme.spacing

            SheetButton {
                text: qsTr("Back")
                onClicked: __root.website = ""
            }

            SheetButton {
                primary: true
                text: qsTr("Open website")
                onClicked: {
                    __root.place.open(__root.website);
                    __root.website = "";
                }
            }

        }

        GridLayout {
            id: actions

            Layout.fillWidth: true
            visible: !__root.choosingStop && !__root.showingMore && __root.website === ""
            columns: 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            SheetButton {
                Layout.columnSpan: 2
                visible: __root.choosing !== ""
                enabled: __root.action === "" && __root.choosing !== "" && !__root.places[__root.choosing].saving
                primary: true
                text: __root.choosing === "work" ? qsTr("Save as work") : qsTr("Save as home")
                onClicked: __root.start(__root.choosing)
            }

            SheetButton {
                Layout.columnSpan: stopButton.visible ? 1 : 2
                visible: __root.choosing === ""
                primary: true
                text: qsTr("Navigate")
                onClicked: __root.start("navigate")
            }

            SheetButton {
                id: stopButton

                visible: __root.destinations.length > 0 && __root.choosing === ""
                enabled: __root.action === "" && suggestion.reachable
                text: qsTr("Add stop")
                note: suggestion.detour
                onClicked: {
                    if (suggestion.position >= 0)
                        __root.start("addBestStop");
                    else
                        __root.chooseStop();
                }
            }

            SheetButton {
                Layout.columnSpan: moreButton.visible ? 1 : 2
                visible: __root.choosing === ""
                enabled: __root.action === "" && !__root.saved
                text: __root.saved ? qsTr("Saved") : qsTr("Save")
                onClicked: __root.start("save")
            }

            SheetButton {
                id: moreButton

                visible: !__root.driving.reduced && __root.choosing === ""
                text: qsTr("More")
                onClicked: __root.showingMore = true
            }

        }

        // The buttons that are always there are as high as the other ones, so that nothing moves
        GridLayout {
            id: moreActions

            Layout.fillWidth: true
            visible: __root.showingMore && !__root.choosingStop && __root.website === ""
            columns: 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            // The first page only asks for it if nobody knows where the stop has to be
            SheetButton {
                Layout.columnSpan: 2
                visible: __root.destinations.length > 0 && suggestion.position >= 0
                enabled: __root.action === "" && suggestion.reachable
                text: qsTr("Choose the order of the stops")
                onClicked: __root.chooseStop()
            }

            SheetButton {
                enabled: __root.action === "" && !__root.places.home.saving
                text: qsTr("Save as home")
                onClicked: __root.start("home")
            }

            SheetButton {
                enabled: __root.action === "" && !__root.places.work.saving
                text: qsTr("Save as work")
                onClicked: __root.start("work")
            }

            SheetButton {
                text: qsTr("Back")
                onClicked: __root.showingMore = false
            }

            SheetButton {
                text: __root.copied ? qsTr("Copied") : qsTr("Copy coordinates")
                onClicked: {
                    __root.place.copyPosition();
                    __root.copied = true;
                }
            }

            SheetButton {
                Layout.columnSpan: 2
                visible: NavitController.developer
                text: qsTr("Set as position")
                onClicked: {
                    __root.route.setPosition(__root.place.coordinate);
                    __root.closed();
                }
            }

        }

        GridLayout {
            Layout.fillWidth: true
            visible: __root.choosingStop
            columns: 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            SheetButton {
                enabled: __root.action === "" && __root.stopPosition > 0
                text: qsTr("Earlier")
                onClicked: __root.stopPosition--
            }

            SheetButton {
                enabled: __root.action === "" && __root.stopPosition < __root.destinations.length
                text: qsTr("Later")
                onClicked: __root.stopPosition++
            }

            SheetButton {
                text: qsTr("Back")
                onClicked: __root.choosingStop = false
            }

            SheetButton {
                primary: true
                text: qsTr("Add stop")
                onClicked: __root.start("addStop")
            }

        }

    }

    // All of the text opens and closes the details or shows the numbers, so the finger doesn't have to find the arrow
    MouseArea {
        objectName: "detailsArea"
        x: content.x + header.x + texts.x
        y: content.y + header.y + texts.y
        width: texts.width
        height: Math.max(texts.height, Theme.touchSize)
        visible: (__root.hasDetails || __root.hasNumbers) && !__root.choosingStop && __root.website === ""
        onClicked: {
            if (__root.hasNumbers)
                __root.numbersRequested();
            else
                __root.opened = !__root.opened;
        }
    }

    Blocker {
        objectName: "placeSettling"
        momentary: true
        visible: settling.running
    }

    component Separator: Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        visible: __root.showsDetails
        color: Theme.border
    }

    component Line: PlainText {
        width: parent.width
        elide: Text.ElideRight
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
    }

    component SheetButton: ThemeButton {
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        enabled: __root.action === ""
    }

}
