import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: __root

    required property DrivingState driving
    required property SavedPlaces places
    required property LinkController links
    //* The user tells where "home" or "work" is, empty otherwise. No place can become a destination then.
    property string choosing: ""
    //* A place can also be chosen on the map
    property bool hasMap: true
    //* The maps nearby that can't be searched for points of interest
    readonly property string failedPOIs: searchController.pois.failedRegion === "" ? "" : qsTr("The map of %1 can't be searched").arg(Theme.isolated(searchController.pois.failedRegion))
    //* Why there are no points of interest. Empty while they are searched, or if there are some.
    readonly property string noPOIs: {
        const pois = searchController.pois;
        if (!pois.complete)
            return "";

        if (failedPOIs !== "")
            return failedPOIs;

        if (!pois.hasMap)
            return qsTr("No map of this place can be searched");

        if (pois.openOnly)
            return qsTr("Nothing is open nearby");

        return qsTr("Nothing found within %1").arg(Theme.isolated(pois.searchedDistance));
    }
    //* There is a route, so that the places along it can be searched
    readonly property bool canUseAlong: searchController.along.available && choosing === ""
    //* The list has the places along the route, and not the ones nearby
    property bool along: false
    //* What the user has chosen the last time on this trip
    property bool prefersAlong: true
    //* The categories of the list, if it can be switched between both
    property var alongIds: []
    //* Searches the places nearby for the list, and returns its title
    property var searchNearby: () => {
        return "";
    }
    readonly property string failedAlong: {
        const places = searchController.along;
        if (places.failedRegion !== "")
            return qsTr("The map of %1 can't be searched").arg(Theme.isolated(places.failedRegion));

        return places.partial ? qsTr("Not everything could be searched in time") : "";
    }
    //* Why there is nothing along the route, see noPOIs
    readonly property string nothingAlong: searchController.along.complete ? failedAlong || qsTr("Nothing found along the route") : ""
    //* There is one field for everything, because there is a map that can be searched like this. It is decided while there
    //* is no text, so that it never changes while somebody types. The search goes step by step otherwise.
    property bool oneField: false
    //* See SearchResults
    property bool otherMapsFirst: false
    //* The list was opened with the button of the overview of the route, and its arrow leads back there
    property bool fromOverview: false
    //* Most of the screen is needed for the keys, so there is no space for a frame
    property bool compact: false

    signal openSearch()
    signal closeSearch()
    signal closeDrawer()
    //* Something else may be under a finger now
    signal entriesMoved()
    signal placeRequested(point coordinate, string label)
    //* The user opens a result of the one field, or a point of interest. The other ones stay for the case that he comes
    //* back. PlaceController.describe() needs the place.
    signal resultRequested(point coordinate, string label, var place)
    //* A result is about to become a destination or a stop
    signal aboutToNavigate()
    //* The user wants to look for a place on the map
    signal mapRequested()
    //* This is the place for what #choosing says. closeSearch() ends it, the user may want another one until then.
    signal placeChosen(string label, point coordinate)
    //* The user doesn't want to have "home" or "work" any more
    signal removeRequested(string kind)

    function close() {
        const wasChoosing = choosing !== "";
        choosing = "";
        vehiclePlace.clear();
        stackView.clear();
        stackView.push(mainComponent);
        // somebody who couldn't finish an address while driving goes on with it later
        if (driving.reduced && !wasChoosing) {
            if (!oneField) {
                searchController.addresses.goBackToText();
            } else {
                searchController.addresses.reset();
                if (searchController.results.text === "")
                    searchController.results.reset();

            }
        } else {
            searchController.addresses.reset();
            searchController.results.reset();
        }
        searchController.houses.reset();
        forgetList();
        // the keyboard would come back when the vehicle stops
        field.release();
        __root.state = "";
    }

    function forgetList() {
        searchController.pois.reset();
        searchController.along.reset();
        along = false;
        alongIds = [];
    }

    //* There is a destination now, but close() has kept what was typed while driving
    function forgetAddress() {
        if (searchController.addresses.searchQuery !== "" || searchController.addresses.town !== "")
            searchController.addresses.reset();

        searchController.results.reset();
    }

    //* What can be searched is only known when there are maps, and the vehicle may be somewhere else the next time
    function chooseSearch() {
        const results = searchController.results;
        if (state === "searchOpen" || results.text !== "" || searchController.addresses.searchQuery !== "")
            return ;

        oneField = results.available;
        otherMapsFirst = results.otherMaps && results.isElsewhere();
        if (state === "textOpen" && !oneField && choosing === "")
            state = "searchOpen";
        else if (visible && oneField)
            results.prepare();
    }

    //* The user wants to tell where "home" or "work" is
    function choose(kind) {
        close();
        choosing = kind;
        chooseSearch();
        state = "textOpen";
        // a second tap isn't for what is there now
        entriesMoved();
        openSearch();
    }

    //* The vehicle has started. A finger that is on a place now would make it a destination.
    function leaveChoice() {
        stackView.enabled = false;
        stackView.enabled = true;
        closeSearch();
    }

    function chooseVehiclePlace() {
        const position = searchController.vehiclePosition();
        if (position === undefined) {
            positionHint.show();
            return ;
        }
        vehiclePlace.select(position, "");
        vehiclePlace.requestLabel();
    }

    //* The user has typed a link, and its place is the one that #choosing asks for
    function chooseAt(coordinate, label) {
        vehiclePlace.select(coordinate, label);
        vehiclePlace.requestLabel();
    }

    //* Somebody wants to type
    function open() {
        vehiclePlace.clear();
        chooseSearch();
        if (!oneField)
            state = "searchOpen";
        else if (state === "")
            state = searchController.results.text === "" ? "textOpen" : "resultsOpen";
        openSearch();
    }

    //* Search for the text of a link that was opened from outside, see LinkController.searchRequested()
    function openWith(text, link) {
        open();
        editLink(text, link);
    }

    //* The search step by step only knows words
    function editLink(text, link) {
        edit(oneField && link !== "" ? link : text);
    }

    function edit(text) {
        vehiclePlace.clear();
        if (!oneField || state === "searchOpen") {
            searchController.addresses.searchQuery = text;
            return ;
        }
        if (state === "numbersOpen") {
            searchController.houses.filter = text;
            return ;
        }
        const results = searchController.results;
        results.text = text;
        if (state === "") {
            // it was closed with a text while driving
            open();
        } else if (text === "") {
            state = "textOpen";
            chooseSearch();
        } else {
            showResults();
        }
    }

    //* The start page stays for a single letter, usually nothing is found for it. In some languages it can be a name.
    function showResults() {
        const results = searchController.results;
        if (state === "textOpen" && (results.text.trim().length > 1 || results.rowCount() > 0))
            state = "resultsOpen";

    }

    //* The search step by step is also for the maps that have no other one. It begins with the same text.
    function openSteps() {
        searchController.results.forgetBest();
        searchController.addresses.reset();
        searchController.addresses.searchQuery = searchController.results.text;
        const wasClosed = state === "";
        state = "searchOpen";
        if (wasClosed)
            openSearch();

    }

    //* The house numbers of a street. The results stay below them.
    function openNumbers(street) {
        searchController.houses.open(street);
        if (state === "textOpen")
            state = "resultsOpen";

        state = "numbersOpen";
        // it would be in front of the numbers, and comes back when the field is touched
        OnScreenKeyboard.hide();
        // a second tap isn't for the number that is there now
        entriesMoved();
    }

    //* The same for a street whose card was open. It is the page behind the card if the user comes from there.
    function showNumbers(street) {
        if (state !== "numbersOpen")
            openNumbers(street);

    }

    //* Only somebody who stands still chooses a number
    function leaveNumbers() {
        if (state !== "numbersOpen")
            return ;

        entriesMoved();
        state = "resultsOpen";
    }

    function goBack() {
        if (state === "numbersOpen") {
            leaveNumbers();
        } else if (state === "searchOpen" && oneField) {
            searchController.addresses.reset();
            state = searchController.results.text === "" ? "textOpen" : "resultsOpen";
        } else if (state === "poiView" && stackView.depth > 2 && stackView.get(stackView.depth - 2, StackView.DontLoad) instanceof SearchCategories) {
            entriesMoved();
            state = "categories";
            forgetList();
        } else if (state === "poiView" && stackView.depth > 2) {
            // the results for the text are below it, a second tap would close them
            entriesMoved();
            state = "resultsOpen";
            forgetList();
        } else if (fromOverview) {
            closeDrawer();
        } else {
            closeSearch();
        }
    }

    /**
     * Search points of interest around the center of the map, or around the vehicle while it drives
     *
     * @param type name of the item type, empty for all of them
     * @param title what is searched, for the user
     */
    function searchPOIs(type, title) {
        alongIds = [];
        along = false;
        searchController.pois.search(type, title);
        showPOIs(title);
    }

    //* The places of a category around the vehicle, or around what the user looks at. All of them if the id is empty.
    function openNearby(id) {
        // nobody looks for places of any kind along a whole route
        openList(id === "" ? [] : [id], id !== "", () => {
            return searchController.pois.searchNearby(id === "" ? [] : [id]);
        });
    }

    function openCategories() {
        field.release();
        entriesMoved();
        headerTitle.text = qsTr("Places nearby");
        state = "categories";
    }

    //* All places of the category that somebody has typed, see NavitResultsModel::categoryRequested()
    function openCategory(ids, center, title) {
        // "restaurant open now" is also for the list with all of them
        const filter = searchController.results.openFilter;
        openList(ids, searchController.results.categoryNearby, () => {
            searchController.pois.searchCategories(ids, center, filter);
            return title;
        });
    }

    /**
     * Open the list of the places of some categories. If there is a route it is the one of the places along it: these
     * are of more use for somebody who is on the way. He can switch to the ones around him.
     *
     * @param searchOthers Searches the other places, and returns the title for them
     */
    function openList(ids, canBeAlong, searchOthers) {
        alongIds = canBeAlong ? ids : [];
        searchNearby = searchOthers;
        along = canUseAlong && prefersAlong;
        showPOIs(search());
    }

    //* What was typed, if it isn't a kind of place. The others are in the list behind this one.
    function openAlong(text) {
        alongIds = [];
        along = true;
        searchController.along.searchText(text);
        showPOIs(searchController.along.title);
    }

    //* Search the places for the current list, and return its title
    function search() {
        if (!along)
            return searchNearby();

        searchController.along.searchCategories(alongIds);
        return searchController.along.title;
    }

    function switchAlong(wanted) {
        // something else is under the finger now
        entriesMoved();
        searchController.pois.reset();
        searchController.along.reset();
        prefersAlong = wanted;
        along = wanted;
        headerTitle.text = search();
    }

    //* The route has ended, but the driver may still want what he was looking for
    function leaveAlong() {
        if (alongIds.length > 0) {
            entriesMoved();
            searchController.along.reset();
            along = false;
            headerTitle.text = search();
        } else if (along) {
            goBack();
        }
    }

    function showPOIs(title) {
        // there is no field
        field.release();
        searchController.results.forgetBest();
        // a second tap isn't for the rows of the list
        entriesMoved();
        headerTitle.text = title;
        stackView.push(searchResultsComponents);
        __root.state = "poiView";
    }

    //* Somebody has a keyboard, and types without a tap on the field before
    function type() {
        open();
        field.input.forceActiveFocus();
    }

    clip: true
    Component.onCompleted: chooseSearch()
    onVisibleChanged: {
        const results = searchController.results;
        if (!visible) {
            results.release();
            return ;
        }
        chooseSearch();
        // it doesn't do this for somebody who comes back
        if (results.text !== "")
            results.prepare();

    }
    onCloseSearch: {
        close();
        chooseSearch();
    }
    onCloseDrawer: {
        close();
    }
    onStateChanged: {
        switch (state) {
        case "searchOpen":
            stackView.push(stepsComponent);
            break;
        case "resultsOpen":
            // below the steps
            if (stackView.depth > 1)
                stackView.pop();
            else
                stackView.push(resultsComponent);
            break;
        case "categories":
            // below the list of one of them
            if (stackView.depth > 1)
                stackView.pop();
            else
                stackView.push(categoriesComponent);
            break;
        case "numbersOpen":
            stackView.push(numbersComponent);
            break;
        case "poiView":
            break;
        default:
            stackView.pop(null);
        }
    }
    // The next trip begins with the usual list
    onCanUseAlongChanged: {
        if (canUseAlong)
            prefersAlong = true;
        else if (state === "poiView" && along)
            leaveAlong();
        // there is a switch above the rows, or none any more
        if (state === "poiView")
            entriesMoved();

    }
    states: [
        State {
            name: "searchOpen"

            PropertyChanges {
                target: contentWrapper
                anchors.topMargin: Theme.spacing
            }

        },
        // Everything is still like before, but there is more space
        State {
            name: "textOpen"
        },
        State {
            name: "resultsOpen"

            PropertyChanges {
                target: contentWrapper
                anchors.topMargin: Theme.spacing
            }

        },
        State {
            name: "numbersOpen"
            extend: "resultsOpen"
        },
        State {
            name: "poiView"

            PropertyChanges {
                target: pageHeader
                height: headerContainer.height
                width: headerContainer.width
            }

            PropertyChanges {
                target: field
                width: 0
                height: 0
            }

        },
        State {
            name: "categories"
            extend: "poiView"
        }
    ]
    transitions: [
        Transition {
            NumberAnimation {
                property: "height"
                easing.type: Easing.InOutQuad
            }

            NumberAnimation {
                property: "width"
                easing.type: Easing.InOutQuad
            }

        }
    ]

    SearchController {
        id: searchController

        navit: NavitController
        // only a few are shown, and there is no way to the others
        addresses.bestFirst: __root.driving.reduced
        // the driver may have moved the map, or looks at the route
        pois.aroundVehicle: __root.driving.reduced
        along.reduced: __root.driving.reduced
        along.active: __root.visible && __root.along
        results.reduced: __root.driving.reduced
        // the title is above the rows, and opens the list with all of them
        results.categoryRow: false
        choosing: __root.choosing !== ""
        onPlaceChosen: (label, coordinate) => {
            field.release();
            vehiclePlace.clear();
            __root.entriesMoved();
            __root.placeChosen(label, coordinate);
        }
    }

    KeyScope {
        page: stackView.currentItem
        first: ["", "textOpen"].includes(__root.state) ? field.input : null
        remembers: true
        onBackRequested: {
            if (__root.state === "")
                __root.closeDrawer();
            else
                __root.goBack();
        }
    }

    // The address of the vehicle, for somebody who is at home. It can take a moment, and is cleared if he does something
    // else until then.
    PlaceController {
        id: vehiclePlace

        navit: NavitController
        onLabelReady: __root.placeChosen(label, coordinate)
    }

    Connections {
        function onReducedChanged() {
            if (__root.driving.reduced && __root.choosing !== "")
                __root.leaveChoice();
            else if (__root.driving.reduced)
                __root.leaveNumbers();
        }

        target: __root.driving
    }

    Connections {
        function onPlaceRequested(coordinate, label) {
            __root.placeRequested(coordinate, label);
            __root.forgetAddress();
        }

        function onSorted() {
            __root.entriesMoved();
        }

        target: searchController.addresses
    }

    Connections {
        function onPlaceRequested(coordinate, label, place) {
            __root.resultRequested(coordinate, label, place);
        }

        function onAboutToNavigate() {
            __root.aboutToNavigate();
        }

        function onRowsMoved() {
            __root.entriesMoved();
        }

        target: searchController.pois
    }

    Connections {
        function onPlaceRequested(coordinate, label, place) {
            __root.resultRequested(coordinate, label, place);
        }

        function onAboutToNavigate() {
            __root.aboutToNavigate();
        }

        function onRowsMoved() {
            __root.entriesMoved();
        }

        target: searchController.along
    }

    Connections {
        function onAvailableChanged() {
            __root.chooseSearch();
        }

        function onResultsChanged() {
            __root.showResults();
        }

        function onCorrectionShown() {
            // The keyboard of the system would cover them. Enter opens the first one now, so the field keeps the focus.
            // Our own keys stay, there are results above them, and a second tap on Enter would be on one of the others.
            Qt.inputMethod.hide();
        }

        function onPlaceRequested(coordinate, label, place) {
            field.release();
            __root.resultRequested(coordinate, label, place);
        }

        function onNumbersRequested(street) {
            __root.openNumbers(street);
        }

        function onCategoryRequested(ids, center, title) {
            __root.openCategory(ids, center, title);
        }

        function onAboutToNavigate() {
            // the keyboard would be in front of the route
            field.release();
            __root.aboutToNavigate();
        }

        target: searchController.results
    }

    Connections {
        function onPlaceRequested(coordinate, label, place) {
            field.release();
            __root.resultRequested(coordinate, label, place);
        }

        target: searchController.houses
    }

    Rectangle {
        id: contentRect

        color: Theme.panel
        radius: __root.compact ? 0 : Theme.radius
        clip: true
        anchors.margins: __root.compact ? 0 : parent.height * 0.02
        anchors.fill: parent

        // A tap beside a button would close the drawer
        Blocker {
        }

        Item {
            id: element

            anchors.fill: parent
            anchors.topMargin: parent.radius
            anchors.rightMargin: __root.compact ? Theme.spacing : parent.radius
            anchors.leftMargin: __root.compact ? Theme.spacing : parent.radius
            anchors.bottomMargin: parent.radius

            Item {
                id: contentWrapper

                anchors.topMargin: __root.compact ? Theme.spacing : contentRect.radius
                clip: true
                anchors.top: headerContainer.bottom
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left

                // On all pages, so that nobody expects a route
                Item {
                    id: choiceTitle

                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.left: parent.left
                    height: __root.choosing !== "" ? choiceText.implicitHeight : 0
                    visible: height > 0

                    PlainText {
                        id: choiceText

                        objectName: "choiceTitle"
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: __root.choosing === "work" ? qsTr("Choose where you work") : qsTr("Choose your home")
                        color: Theme.foreground
                        font.pixelSize: Theme.textSize
                        font.bold: true
                    }

                }

                StackView {
                    id: stackView

                    initialItem: mainComponent
                    anchors.topMargin: choiceTitle.visible ? Theme.spacing : 0
                    anchors.top: choiceTitle.bottom
                    anchors.bottom: notice.top
                    anchors.bottomMargin: notice.height > 0 ? Theme.spacing : 0
                    anchors.left: parent.left
                    anchors.right: parent.right

                    pushEnter: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 0
                            to: 1
                            duration: 200
                        }

                    }

                    pushExit: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 1
                            to: 0
                            duration: 200
                        }

                    }

                    popEnter: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 0
                            to: 1
                            duration: 200
                        }

                    }

                    popExit: Transition {
                        PropertyAnimation {
                            property: "opacity"
                            from: 1
                            to: 0
                            duration: 200
                        }

                    }

                }

                // There is always space for it while driving, so that nothing moves when more is found
                DrivingNotice {
                    id: notice

                    readonly property bool noText: __root.state === "searchOpen" || __root.state === "resultsOpen"
                    readonly property bool isNeeded: noText || (stackView.currentItem !== null && stackView.currentItem.isCut === true)

                    height: __root.driving.reduced && __root.state !== "" ? Theme.touchSize : 0
                    visible: height > 0 && isNeeded
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    driving: __root.driving
                    text: noText ? qsTr("Addresses and more when parked") : qsTr("More when parked")
                }

            }

            Item {
                id: headerContainer

                height: Theme.touchSize
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right

                SearchField {
                    id: field

                    readonly property bool isSteps: !__root.oneField || __root.state === "searchOpen"
                    readonly property bool isNumber: __root.state === "numbersOpen"

                    height: Theme.touchSize
                    anchors.top: parent.top
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: parent.width
                    driving: __root.driving
                    text: {
                        if (isSteps)
                            return searchController.addresses.searchQuery;

                        return isNumber ? searchController.houses.filter : searchController.results.text;
                    }
                    prefix: isNumber ? searchController.houses.title : ""
                    oneField: !isSteps
                    numbers: isNumber || (isSteps && searchController.addresses.currentSearchType === NavitSearchModel.SearchHouse)
                    hint: {
                        if (isNumber)
                            return qsTr("House number");

                        if (isSteps && __root.state === "searchOpen")
                            return [qsTr("Country"), qsTr("Town"), qsTr("Street"), qsTr("House number")][searchController.addresses.currentSearchType];

                        if (__root.choosing === "")
                            return "";

                        return __root.choosing === "work" ? qsTr("Address of your work") : qsTr("Address of your home");
                    }
                    // the driver sees why there is no field if it is empty, that needs the space of the buttons
                    open: ["searchOpen", "resultsOpen", "numbersOpen"].includes(__root.state) || (__root.state === "textOpen" && !(__root.driving.reduced && text === ""))
                    onOpened: __root.open()
                    onEdited: (text) => {
                        __root.edit(text);
                    }
                    onAccepted: {
                        if (isNumber)
                            searchController.houses.chooseTyped();
                        else if (oneField)
                            searchController.results.openBest();
                    }
                    onBackRequested: __root.goBack()
                    onCloseRequested: __root.closeDrawer()
                }

                // The search takes longer than usual. It doesn't need any space, so nothing moves.
                Item {
                    objectName: "searchingLine"
                    anchors.top: parent.bottom
                    anchors.topMargin: (Theme.spacing - height) / 2
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: Theme.focusWidth
                    clip: true
                    visible: field.oneField && (field.isNumber ? searchController.houses.searching : searchController.results.searching)

                    Rectangle {
                        id: runner

                        width: parent.width / 4
                        height: parent.height
                        color: Theme.accent

                        NumberAnimation on x {
                            running: runner.visible
                            loops: Animation.Infinite
                            from: Theme.placed(-runner.width, runner.width, field.width)
                            to: Theme.placed(field.width, runner.width, field.width)
                            duration: 1200
                        }

                    }

                }

                Item {
                    id: pageHeader

                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.verticalCenter: parent.verticalCenter
                    clip: true
                    visible: true

                    Rectangle {
                        color: Theme.surface
                        border.color: Theme.border
                        border.width: 1
                        radius: height / 2
                        anchors.fill: parent

                        PlainText {
                            id: headerTitle

                            // between the buttons
                            anchors.fill: parent
                            anchors.leftMargin: height + Theme.spacing
                            anchors.rightMargin: height * (toField.visible ? 2 : 1) + Theme.spacing
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                            color: Theme.foreground
                            font.pixelSize: Theme.largeTextSize
                            fontSizeMode: Text.HorizontalFit
                            minimumPixelSize: Theme.textSize
                        }

                    }

                    ThemeButton {
                        width: height
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        icon: "assets/ionicons/md-arrow-back.svg"
                        onClicked: __root.goBack()
                    }

                    // Somebody who plans a trip may also want to type the name of a stop
                    ThemeButton {
                        id: toField

                        objectName: "toField"
                        width: height
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: closeList.left
                        visible: __root.fromOverview
                        icon: "assets/ionicons/md-search.svg"
                        onClicked: {
                            __root.entriesMoved();
                            __root.closeSearch();
                        }
                    }

                    ThemeButton {
                        id: closeList

                        width: height
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        icon: "assets/ionicons/md-close.svg"
                        onClicked: __root.closeDrawer()
                    }

                }

            }

        }

    }

    MapHint {
        id: positionHint

        objectName: "positionHint"
        maximumWidth: parent.width * 0.9
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: parent.height * 0.05
        warning: true
        covered: __root.choosing === ""
        text: qsTr("The position isn't known")
    }

    Component {
        id: mainComponent

        SearchStart {
            width: stackView.width
            height: stackView.height
            boxRadius: contentRect.radius / 2
            controller: searchController
            places: __root.places
            driving: __root.driving
            choosing: __root.choosing
            hasMap: __root.hasMap
            onChoiceRequested: (kind) => {
                __root.choose(kind);
            }
            onRemoveRequested: (kind) => {
                __root.removeRequested(kind);
            }
            onCategoryRequested: (id) => {
                __root.openNearby(id);
            }
            onCategoriesRequested: __root.openCategories()
            onStepsRequested: __root.openSteps()
            onPositionRequested: __root.chooseVehiclePlace()
            onMapRequested: __root.mapRequested()
            onMenuClosed: __root.entriesMoved()
        }

    }

    Component {
        id: categoriesComponent

        SearchCategories {
            controller: searchController
            driving: __root.driving
            onCategoryRequested: (id) => {
                __root.openNearby(id);
            }
        }

    }

    Component {
        id: stepsComponent

        SearchSteps {
            boxRadius: contentRect.radius / 2
            addresses: searchController.addresses
            driving: __root.driving
            links: __root.links
            choosing: __root.choosing !== ""
            onFinished: {
                __root.closeDrawer();
                __root.forgetAddress();
            }
        }

    }

    Component {
        id: resultsComponent

        SearchResults {
            boxRadius: contentRect.radius / 2
            results: searchController.results
            driving: __root.driving
            otherMapsFirst: __root.otherMapsFirst
            hasMap: __root.hasMap || __root.choosing === ""
            canBeAlong: __root.canUseAlong
            links: __root.links
            onAlongRequested: (text) => {
                __root.openAlong(text);
            }
            onStepsRequested: __root.openSteps()
            onMapRequested: __root.mapRequested()
            onEntriesMoved: __root.entriesMoved()
        }

    }

    Component {
        id: numbersComponent

        SearchNumbers {
            houses: searchController.houses
        }

    }

    Component {
        id: searchResultsComponents

        SearchDrawerSearchResults {
            boxRadius: contentRect.radius / 2
            results: __root.along ? searchController.along : searchController.pois
            along: __root.along
            canBeAlong: __root.canUseAlong && __root.alongIds.length > 0
            onAlongRequested: (along) => {
                __root.switchAlong(along);
            }
            reduced: __root.driving.reduced
            emptyText: __root.state == "poiView" ? (__root.along ? __root.nothingAlong : __root.noPOIs) : ""
            failedText: __root.state == "poiView" ? (__root.along ? __root.failedAlong : __root.failedPOIs) : ""
            hasRoutes: true
            hasOpenOnly: __root.state == "poiView" && searchController.pois.hasHours
            openOnly: searchController.pois.openOnly
            alwaysOpen: searchController.pois.alwaysOpen
            onOpenOnlyRequested: (openOnly) => {
                // something else is under the finger now
                __root.entriesMoved();
                searchController.pois.openOnly = openOnly;
            }
            canView: __root.choosing === ""
            onItemClicked: (index) => {
                if (__root.driving.reduced)
                    routeRequested(index);
                else
                    results.viewOnMap(index);
            }
            onRouteRequested: (index) => {
                if (along)
                    searchController.along.addStop(index);
                else
                    searchController.pois.setAsDestination(index);
            }
            onViewRequested: (index) => {
                results.viewOnMap(index);
            }
        }

    }

}
