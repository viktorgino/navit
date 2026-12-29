import NavitGUI
import QtQuick

Item {
    id: __root

    property string prevState: ""
    //* The map, its type depends on the renderer
    readonly property var navit1: mapLoader.item
    readonly property bool mapAway: navit1 !== null && navit1.away
    //* Of the bars at the bottom
    readonly property int barHeight: Math.max(Theme.touchSize, Math.min(Theme.touchSize * 1.3, width > height ? height * 0.15 : width * 0.2))
    //* The map stays where it is while a place is selected, and follows the vehicle again afterwards
    property bool followAfterPlace: false
    //* The user has moved the map while a place was selected
    property bool movedFromPlace: false
    //* M was chosen with its button, and isn't only what Navit starts with
    property bool manualZoom: false
    //* The card or the overview is the one of a result of the search, which are still there to go back to them
    property bool resultsBehind: false
    //* The #prevState of the drawer with the results
    property string stateBehind: ""
    //* The state with this drawer, it can be the one beside the overview
    property string drawerBehind: ""
    //* The user looks for "home" or "work" on the map, empty otherwise. See SearchDrawer.choosing.
    property string choosingOnMap: ""
    //* The part of the window that the keyboard covers, empty if there is none
    property rect keyboard: {
        if (keyPad.visible)
            return Qt.rect(controls.x, controls.y + keyPad.y, keyPad.width, keyPad.height);

        return Qt.inputMethod.visible ? Qt.inputMethod.keyboardRectangle : Qt.rect(0, 0, 0, 0);
    }
    //* The driver looks at the routes to the destination
    readonly property bool overview: state === "routeOverview" || state === "routeOverviewPOIs"
    //* The user looks at a file with places or tracks
    readonly property bool tourOpen: state === "tourOpen"
    readonly property bool portrait: controls.width < controls.height
    readonly property bool menuOpen: state === "menuDrawerOpen"
    readonly property bool drawerOpen: menuOpen || ["searchDrawerOpen", "searchDrawerSearchActive", "routeOverviewPOIs"].includes(state)
    //* Drawers never cover all of the map while driving
    readonly property real drawerWidth: controls.width * (portrait ? 0.9 : 0.5)
    readonly property real drawerHeight: controls.height * (portrait && drivingState.reduced ? 0.6 : 1)
    //* The search needs all of the window, nothing of the map can be seen
    readonly property bool mapCovered: state === "searchDrawerSearchActive" && !drivingState.reduced && searchDrawer.visible && searchDrawer.startX === 0 && searchDrawer.width >= controls.width
    //* The driver still has to see the map
    readonly property color scrim: drivingState.reduced ? "transparent" : Theme.scrim
    //* For the view on another screen, see ClusterView
    readonly property alias navigationState: navigationState
    readonly property alias speedState: speedState
    readonly property alias alertState: alertState
    //* The driver follows the route, and doesn't only look at one
    readonly property bool guiding: routeController.started
    //* How often the map was moved to show the place
    property int placeMoves: 0
    //* The part of the map that isn't covered by the sheet of a place
    readonly property rect placeArea: {
        const left = placeSheet.beside ? placeSheet.startX + placeSheet.width : 0;
        const right = placeSheet.beside ? speedGauge.startX : controls.width;
        const top = instructions.visible ? instructions.usualY + instructions.height + junctionInfo.usedHeight : 0;
        const bottom = placeSheet.beside ? mapNavigationBar.y : placeSheet.y;
        return controls.turned(Qt.rect(controls.startInset + left, controls.y + top, right - left, bottom - top));
    }

    /**
     * Show what can be done with a place on the map
     *
     * @param coordinate map coordinate of the place
     * @param label name of the place, its address is searched if this is empty
     */
    function openPlace(coordinate, label) {
        preparePlace();
        placeController.select(coordinate, label);
        showPlace();
    }

    //* The card of a symbol or a name on the map, see LabelOverlayController::poiAt()
    function openSymbol(poi) {
        preparePlace();
        placeController.selectSymbol(poi.symbol);
        showPlace();
        // the second tap of a double tap isn't for the card
        settlingEverywhere.restart();
    }

    function preparePlace() {
        if (state === "mapControlsVisible")
            state = prevState;

        tourController.close();
        if (!placeSheet.visible)
            followAfterPlace = navit1.followVehicle;

        forgetResults();
        movedFromPlace = false;
        placeMoves = 0;
        navit1.followVehicle = false;
    }

    /**
     * Move the map if the pin would be covered
     *
     * The position on the screen is the one of the last picture of the map, which can be older than the size of the
     * window. That is why this is done again with the next pictures, but not forever if there is no space.
     */
    function showPlace() {
        if (!placeSheet.visible || movedFromPlace || placeMoves >= 5)
            return ;

        const area = placeArea;
        const position = navit1.positionOf(placeController.coordinate);
        if (!position || position.x < area.left + mapPin.width / 2 || position.x > area.right - mapPin.width / 2 || position.y < area.top + mapPin.height || position.y > area.bottom) {
            placeMoves++;
            navit1.showAt(placeController.coordinate, Qt.point(area.x + area.width / 2, area.y + (area.height + mapPin.height) / 2));
        } else if (navit1.hold) {
            // the view may still go back from the free part beside a drawer, NavitMap doesn't do that
            navit1.hold(position);
        }
    }

    //* The place below the cross, for somebody who uses keys
    function openMiddle() {
        if (tourOpen)
            return ;

        const poi = navit1.poiAt ? navit1.poiAt(keys.center) : undefined;
        if (poi && poi.symbol && poi.exact)
            openSymbol(poi);
        else
            openPlace(navit1.coordinateAt(keys.center.x, keys.center.y), "");
    }

    //* The user doesn't need the place any more, and not the list where he has found it
    function leavePlace() {
        closePlace();
        forgetResults();
    }

    function closePlace() {
        if (!placeSheet.visible)
            return ;

        placeController.clear();
        if (followAfterPlace)
            navit1.followVehicle = true;

    }

    //* Show the card of a result, the drawer keeps the others
    function openResult(coordinate, label, place) {
        const before = prevState;
        const drawer = state;
        closeDrawer();
        openPlace(coordinate, label);
        placeController.describe(place);
        stateBehind = before;
        drawerBehind = drawer;
        resultsBehind = true;
        settlingEverywhere.restart();
    }

    //* Something was opened with Navit, so nothing else is in front of it
    function leaveDrawers() {
        if (!drawerOpen)
            return ;

        menuDrawer.close();
        searchDrawer.close();
        closeDrawer();
        settlingEverywhere.restart();
    }

    function backToResults() {
        settling.restart();
        resultsBehind = false;
        prevState = stateBehind;
        state = drawerBehind;
    }

    //* Nobody goes back to them any more. The next search begins from the start.
    function forgetResults() {
        if (!resultsBehind)
            return ;

        resultsBehind = false;
        searchDrawer.close();
        searchDrawer.forgetAddress();
        // it was opened with the button on the map
        if (searchDrawer.visible)
            searchDrawer.chooseSearch();

    }

    function chooseOnMap(kind) {
        closeDrawer();
        choosingOnMap = kind;
        // the buttons for the zoom are useful now
        mapControls.showControls();
    }

    //* "home" or "work" is known now
    function endChoice() {
        if (searchDrawer.choosing !== "") {
            searchDrawer.closeSearch();
        } else if (choosingOnMap !== "") {
            prevState = "";
            state = "searchDrawerOpen";
        }
    }

    //* All zoom modes and the vehicle again
    function returnToVehicle() {
        // the way back also ends a pause of it, but calmly
        if (!manualZoom && !navit1.autoZoom)
            navit1.autoZoom = true;

        navit1.returnToVehicle();
    }

    function openMenu() {
        prevState = state;
        state = "menuDrawerOpen";
    }

    function openSearch() {
        prevState = "";
        state = "searchDrawerOpen";
    }

    //* The page is beside the map, which shows what is in the file
    function openTours() {
        leaveDrawers();
        leavePlace();
        if (navigation.newTrip)
            routeController.restoreTrip();

        prevState = "";
        state = "tourOpen";
    }

    //* Go back to what was there before the drawer
    function closeDrawer() {
        // the buttons on the map were about to disappear
        state = prevState === "mapControlsVisible" ? "" : prevState;
        prevState = "";
        // the last trip is there again, see navigation.backToResults()
        if (state === "routeOverview" && navit1.followVehicle)
            navit1.zoomToRoute();

    }

    height: parent.height
    onStateChanged: {
        if (state != "mapControlsVisible")
            mapControlsTimer.stop();

        if (state !== "" && state !== "mapControlsVisible")
            choosingOnMap = "";

        closePlace();
        if (state !== "routeOverview")
            forgetResults();

        if (state !== "tourOpen")
            tourController.close();

    }
    // also if it has gone back by itself
    onMapAwayChanged: {
        if (!mapAway)
            keys.endPanning();

    }
    // the size of the window or the instructions
    onPlaceAreaChanged: {
        placeMoves = 0;
        showPlace();
    }
    states: [
        State {
            name: "mapControlsVisible"

            PropertyChanges {
                target: mapControls
                startX: (parent.width * 0.025) + (mapNavigationBar.height / 2) - (width / 2)
            }

        },
        State {
            name: "searchDrawerOpen"

            PropertyChanges {
                target: searchDrawer
                startX: 0
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: __root.scrim
                visible: true
            }

        },
        State {
            name: "searchDrawerSearchActive"

            PropertyChanges {
                target: searchDrawer
                startX: 0
                width: drivingState.reduced ? __root.drawerWidth : parent.width
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: __root.scrim
                visible: true
            }

        },
        State {
            name: "routeOverview"

            PropertyChanges {
                target: mapNavigationBar
                width: 0
            }

        },
        State {
            name: "tourOpen"

            PropertyChanges {
                target: mapNavigationBar
                width: 0
            }

        },
        State {
            name: "menuDrawerOpen"

            PropertyChanges {
                target: menuDrawer
                startX: parent.width - width
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: __root.scrim
                visible: true
            }

        },
        State {
            name: "routeOverviewPOIs"

            PropertyChanges {
                target: overlay
                color: "transparent"
                visible: true
            }

            PropertyChanges {
                target: mapNavigationBar
                width: 0
            }

            PropertyChanges {
                target: searchDrawer
                startX: 0
                visible: true
            }

        }
    ]
    transitions: [
        Transition {
            from: ""
            to: "searchDrawerOpen"
            reversible: true

            PropertyAction {
                target: searchDrawer
                property: "visible"
                value: true
            }

            PropertyAction {
                target: overlay
                property: "visible"
                value: true
            }

            ParallelAnimation {
                ColorAnimation {
                    target: overlay
                }

                NumberAnimation {
                    property: "startX"
                    easing.type: Easing.InOutQuad
                }

            }

        },
        Transition {
            to: "menuDrawerOpen"
            reversible: true

            SequentialAnimation {
                PropertyAction {
                    property: "visible"
                    value: true
                }

                ColorAnimation {
                }

            }

            NumberAnimation {
                property: "startX"
                easing.type: Easing.InOutQuad
            }

            PropertyAnimation {
                property: "visible"
            }

        },
        Transition {
            from: "searchDrawerSearchActive"
            to: ""

            NumberAnimation {
                property: "startX"
                easing.type: Easing.InOutQuad
            }

            SequentialAnimation {
                ColorAnimation {
                }

                PropertyAction {
                    property: "visible"
                    value: true
                }

            }

        },
        Transition {
            from: "searchDrawerOpen"
            to: "searchDrawerSearchActive"
            reversible: true

            NumberAnimation {
                property: "width"
                easing.type: Easing.InOutQuad
            }

        },
        Transition {
            from: ""
            to: "mapControlsVisible"
            reversible: true

            NumberAnimation {
                property: "startX"
                easing.type: Easing.InOutQuad
            }

        },
        Transition {
            to: "routeOverview"
            reversible: true

            NumberAnimation {
                properties: "width,startX"
                easing.type: Easing.InOutQuad
            }

        }
    ]

    QtObject {
        id: navigation

        //* The driver has chosen a destination and not started yet
        readonly property bool newTrip: routeController.destinations.length > 0 && !routeController.started
        //* There will be another destination or stop in a moment
        property bool changing: false

        //* The driver may go back to the results, and to the trip that he has now
        function rememberTrip() {
            if (__root.drawerOpen || __root.resultsBehind)
                settlingEverywhere.restart();

            if (changing)
                return ;

            changing = true;
            routeController.rememberDestinations();
        }

        // The map is flat only until the vehicle is followed again, however the overview is left
        function routeOverview() {
            __root.state = "routeOverview";
            __root.prevState = "";
            navit1.zoomToRoute();
        }

        function startNavigation() {
            routeController.startTrip();
            mapNavigationBar.setNavigationState();
            navit1.pitch = 45;
            navit1.orientation = -1;
            // before the state, the routes would be shown once more for the area without the panel otherwise
            navit1.followVehicle = true;
            __root.state = "";
            __root.prevState = "";
            navit1.autoZoom = true;
            __root.manualZoom = false;
            navit1.centerOnPosition();
        }

        //* A trip that has started goes on, also if the driver has looked at the route to another destination since then
        function closeOverview() {
            // before the state, like in startNavigation()
            navit1.followVehicle = true;
            __root.state = "";
            __root.prevState = "";
            if (newTrip)
                routeController.restoreTrip();

        }

        //* The list where the destination or the stop was chosen is still there. Only that is taken back.
        function backToResults() {
            const hasTrip = routeController.restoreDestinations();
            // the map still shows the route if the list is beside the overview
            if (!hasTrip || __root.drawerBehind !== "routeOverviewPOIs")
                navit1.followVehicle = true;

            if (!hasTrip)
                __root.stateBehind = "";

            __root.backToResults();
        }

        //* Another destination may follow at once
        function closeWithoutDestination() {
            if (!changing && __root.overview && routeController.destinations.length === 0)
                closeOverview();

        }

    }

    NavigationState {
        id: navigationState

        navit: NavitController
        dark: Theme.dark
        onStatusChanged: {
            if (status === NavigationState.Navigating)
                mapNavigationBar.setNavigationState();

        }
    }

    SpeedState {
        id: speedState

        navit: NavitController
    }

    BuildingState {
        id: buildingState

        navit: NavitController
    }

    PerformanceState {
        id: performanceState

        navit: NavitController
    }

    VoiceState {
        id: voiceState

        navit: NavitController
    }

    AlertState {
        id: alertState

        navit: NavitController
    }

    DrivingState {
        id: drivingState

        navit: NavitController
        // a finger that is on its way doesn't hit something else than what it was meant for
        onReducedChanged: {
            settling.restart();
            if (reduced && __root.choosingOnMap !== "") {
                __root.choosingOnMap = "";
                __root.closePlace();
            }
        }
    }

    SavedPlaces {
        id: savedPlaces

        navit: NavitController
    }

    MapsController {
        id: mapsController

        navit: NavitController
    }

    LinkController {
        id: linkController

        navit: NavitController
        onPlaceRequested: (coordinate, label, place, isTyped) => {
            if (isTyped && searchDrawer.choosing !== "") {
                searchDrawer.chooseAt(coordinate, label);
                return ;
            }
            __root.leaveDrawers();
            __root.choosingOnMap = "";
            __root.openPlace(coordinate, label);
            placeController.describe(place);
        }
        onSearchRequested: (text, link, isTyped) => {
            if (isTyped && searchDrawer.choosing !== "") {
                searchDrawer.editLink(text, link);
                return ;
            }
            __root.leaveDrawers();
            __root.choosingOnMap = "";
            __root.leavePlace();
            __root.prevState = __root.overview ? "routeOverview" : "";
            __root.state = __root.overview ? "routeOverviewPOIs" : "searchDrawerOpen";
            searchDrawer.openWith(text, link);
        }
        onFileRequested: (path) => {
            if (drivingState.reduced) {
                noRoute.tell(qsTr("The file can be opened when parked"));
                return ;
            }
            __root.openTours();
            tourController.openFile(path);
        }
    }

    TourController {
        id: tourController

        navit: NavitController
        onPageChanged: {
            if (page === TourController.Closed && __root.tourOpen) {
                // before the state, like in navigation.closeOverview()
                navit1.followVehicle = true;
                __root.state = "";
            }
        }
        onRouteRequested: (notice) => {
            navigation.routeOverview();
            if (notice !== "")
                noRoute.tell(notice);

        }
        onPreviewRequested: navit1.zoomToRoute()
    }

    // The driver has something else to do, and he needs the map
    Connections {
        function onReducedChanged() {
            if (drivingState.reduced)
                tourController.close();

        }

        target: drivingState
    }

    Timer {
        id: settling

        interval: 400
    }

    // The same for the map and all that is above it, after the drawer was closed by a tap: a second one isn't for them
    Timer {
        id: settlingEverywhere

        interval: settling.interval
    }

    RouteController {
        id: routeController

        navit: NavitController
        onDestinationAdded: {
            navigation.changing = false;
            if (["searchDrawerOpen", "searchDrawerSearchActive", "routeOverviewPOIs"].includes(__root.state) && ["resultsOpen", "poiView"].includes(searchDrawer.state)) {
                __root.stateBehind = __root.prevState;
                __root.drawerBehind = __root.state;
                __root.resultsBehind = true;
            } else if (searchDrawer.visible && !__root.resultsBehind) {
                // it begins with the last destinations again the next time
                searchDrawer.close();
            }
            if (__root.resultsBehind)
                settlingEverywhere.restart();

            // the search goes on after another stop, like one for fuel
            if (destinations.length === 1 && !__root.resultsBehind)
                searchDrawer.forgetAddress();

            navigation.routeOverview();
        }
        // it goes on, perhaps without a route: only that one would show it otherwise
        onStartedChanged: {
            if (started)
                mapNavigationBar.setNavigationState();

        }
        onNavigationFinished: {
            mapNavigationBar.setNormalState();
            Qt.callLater(navigation.closeWithoutDestination);
        }
    }

    NavitAlternativesModel {
        id: alternatives

        navit: NavitController
    }

    PlaceController {
        id: placeController

        navit: NavitController
    }

    // The map needs some time for another layout, the interface waits for it. NavitMap always changes at once.
    Binding {
        target: Theme
        property: "night"
        value: __root.navit1 ? __root.navit1.night : 0
        when: __root.navit1 !== null && __root.navit1.night !== undefined
    }

    // The next maneuver has to be visible below the instructions. NavitMap doesn't come closer for it.
    Binding {
        target: __root.navit1
        property: "coveredTop"
        value: instructions.visible ? controls.y + instructions.usualY + instructions.height + (__root.portrait ? junctionInfo.usedHeight : 0) : 0
        when: __root.navit1 !== null && __root.navit1.coveredTop !== undefined
    }

    // The routes are beside the panel, or above it if the screen is high. The vehicle is beside a drawer.
    Binding {
        target: __root.navit1
        property: "freeArea"
        value: controls.freeArea
        when: __root.navit1 !== null
    }

    // Only one of them is important while driving
    Binding {
        target: __root.navit1
        property: "showOtherRoutes"
        value: __root.overview
        when: __root.navit1 !== null
    }

    // NavitMap doesn't have them
    Binding {
        target: __root.navit1
        property: "enable3DBuildings"
        value: buildingState.shown
        when: __root.navit1 !== null && __root.navit1.enable3DBuildings !== undefined
    }

    // NavitMap is still drawn then
    Binding {
        target: __root.navit1
        property: "covered"
        value: __root.mapCovered
        when: __root.navit1 !== null && __root.navit1.covered !== undefined
    }

    // The map goes back to the vehicle by itself, but not while something else is open or while the route is shown
    ReturnTimer {
        id: returnTimer

        navit: NavitController
        window: __root.Window.window
        active: __root.navit1 !== null && __root.navit1.away && !placeSheet.visible && __root.choosingOnMap === "" && (__root.state === "" || __root.state === "mapControlsVisible")
        onTimeout: __root.navit1.returnToVehicle()
    }

    // Everything can be done with a knob, or with a keyboard
    KeyNavigator {
        id: keys

        //* The middle of what can be seen of the map
        readonly property point center: {
            const area = controls.freeArea;
            return area.width > 0 ? Qt.point(area.x + area.width / 2, area.y + area.height / 2) : Qt.point(__root.width / 2, __root.height / 2);
        }
        //* The buttons on the map are used
        readonly property bool onButtons: __root.state === "mapControlsVisible"

        navit: NavitController
        window: __root.Window.window
        // like a touch
        onKeyUsed: {
            returnTimer.restart();
            mapControls.restartTimer();
        }
        onZoomRequested: (steps) => {
            if (steps > 0)
                navit1.zoomIn(2);
            else
                navit1.zoomOut(2);
        }
        onPanRequested: (x, y) => {
            const step = Math.min(__root.width, __root.height) / 6;
            navit1.moveBy(x * step, y * step);
        }
        onMapPressed: {
            if (__root.choosingOnMap !== "")
                __root.openMiddle();
            else
                mapControls.showControls();
        }
        onPlaceRequested: __root.openMiddle()
        onBackRequested: {
            if (__root.choosingOnMap !== "")
                __root.choosingOnMap = "";
            else if (navit1.away)
                __root.returnToVehicle();
        }
        onMenuRequested: {
            if (__root.menuOpen) {
                menuDrawer.close();
                __root.closeDrawer();
            } else if (__root.state === "" || onButtons) {
                __root.leavePlace();
                __root.openMenu();
            }
        }
        onSearchRequested: {
            if (__root.state !== "" && !onButtons)
                return ;

            __root.leavePlace();
            __root.openSearch();
        }
        onTyped: {
            if (__root.state !== "" || drivingState.reduced)
                return ;

            __root.openSearch();
            searchDrawer.type();
        }
        onTypingEnded: OnScreenKeyboard.hide()
    }

    FocusFrame {
        keys: keys
        mapCenter: __root.mapToItem(null, keys.center)
        showsCenter: keys.panning || (keys.used && __root.choosingOnMap !== "" && !placeSheet.visible)
    }

    Binding {
        target: OnScreenKeyboard
        property: "window"
        value: __root.Window.window
    }

    WindowInsets {
        id: insets

        window: __root.Window.window
    }

    Loader {
        id: mapLoader

        // left is left on a map
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true
        anchors.fill: parent
        source: {
            switch (NavitController.renderer) {
            case "quick3d":
                return "MapView3D.qml";
            case "gpu":
                return "MapViewGpu.qml";
            default:
                return "MapView2D.qml";
            }
        }
        onLoaded: item.navit = NavitController
    }

    Connections {
        function onLeftButtonClicked(position) {
            if (placeSheet.visible)
                __root.leavePlace();
            else if (__root.tourOpen)
                return ;
            else if (__root.overview)
                controls.chooseRouteAt(position);
            else if (__root.state == "")
                mapControls.showControls();
        }

        function onRightButtonClicked(position) {
            // a tap shows the route while driving, so this is the way to its other buttons
            if (__root.tourOpen)
                return ;

            const poi = navit1.pressedPoi;
            if (drivingState.reduced && poi && poi.exact)
                __root.openSymbol(poi);
            else
                __root.openPlace(navit1.coordinateAt(position.x, position.y), "");
        }

        function onPositionChanged() {
            mapControls.restartTimer();
            __root.followAfterPlace = false;
            __root.movedFromPlace = true;
        }

        function onViewChanged() {
            // after onPositionChanged()
            Qt.callLater(__root.showPlace);
        }

        // MapView2D doesn't know what is selected
        function onPoiClicked(poi, position) {
            if (__root.tourOpen)
                return ;

            // It is behind the label of a route. The routes can be anywhere, so nothing beside a symbol is for it.
            if (__root.overview && (routeTimes.rowAt(position) >= 0 || !poi.exact)) {
                onLeftButtonClicked(position);
                return ;
            }
            __root.openSymbol(poi);
            // Like in the search: the driver doesn't have to read a card. "Cancel" goes back to the trip that he has
            // now, see NavitInterface::restoreTrip().
            if (drivingState.reduced && !__root.overview && __root.choosingOnMap === "")
                placeSheet.start("look");

        }

        target: navit1
        ignoreUnknownSignals: true
    }

    MapPin {
        id: mapPin

        map: __root.navit1
        coordinate: placeController.coordinate
        active: placeSheet.visible
    }

    // The place that the driver is told about, as long as its sign doesn't cover the arrow of the vehicle
    MapPin {
        id: alertPin

        readonly property bool covering: {
            const vehicle = position ? __root.navit1.positionOf(alertState.vehicle) : undefined;
            return vehicle !== undefined && Math.hypot(vehicle.x - position.x, vehicle.y - position.y) < Theme.touchSize * 0.7;
        }

        objectName: "alertPin"
        map: __root.navit1
        coordinate: alertState.coordinate
        active: alertSign.visible
        visible: position !== undefined && !covering
        opacity: alertSign.brightness
        source: alertState.active ? "assets/alert-" + alertState.image + ".svg" : ""
    }

    // The places in a file that the user looks at
    Repeater {
        model: tourController.marks

        delegate: MapPin {
            required property point modelData

            objectName: "tourPin"
            width: Theme.touchSize * 0.5
            map: __root.navit1
            coordinate: modelData
            active: true
        }

    }

    RouteStops {
        anchors.fill: parent
        map: __root.navit1
        places: __root.overview ? routeController.places : []
    }

    RouteTimes {
        id: routeTimes

        anchors.fill: parent
        map: __root.navit1
        area: controls.routeArea
        routes: __root.overview && !placeSheet.visible && alternatives.count > 1 ? alternatives : null
    }

    // Everything but the map keeps away from the edges that can't be used. What moves or has a place of its own says with
    // "startX" how far it is from the edge where the reading begins. That is the right one for languages like Arabic.
    Item {
        id: controls

        //* From the edge of the window
        readonly property real startInset: Theme.mirrored ? __root.width - x - width : x
        //* The part of the map between the panel with the routes and the buttons
        readonly property rect routeArea: {
            const right = startInset + overviewButtons.startX;
            if (routePreview.beside) {
                const left = startInset + routePreview.startX + routePreview.width;
                return turned(Qt.rect(left, y, right - left, height));
            }
            return turned(Qt.rect(startInset, y, right - startInset, routePreview.y));
        }
        //* The same with the page for files
        readonly property rect tourArea: {
            if (!tourSheet.beside)
                return Qt.rect(x, y, width, tourSheet.y);

            const left = tourSheet.startX + tourSheet.width;
            return turned(Qt.rect(startInset + left, y, width - left, height));
        }
        //* The part of the map that isn't covered, empty if that is all of it. There is nothing beside a drawer if the
        //* screen is high, or if the vehicle is parked and the search needs all of the width.
        readonly property rect freeArea: {
            if (!__root.drawerOpen || __root.portrait)
                return __root.overview ? routeArea : __root.tourOpen ? tourArea : Qt.rect(0, 0, 0, 0);

            const all = __root.state === "searchDrawerSearchActive" && !drivingState.reduced;
            const covered = all ? width : __root.drawerWidth;
            const left = __root.menuOpen ? 0 : startInset + covered;
            const right = startInset + (__root.menuOpen ? width - covered : __root.overview ? overviewButtons.startX : width);
            return turned(Qt.rect(left, y, Math.max(0, right - left), height));
        }

        //* The x of an item that is this far from the edge where the reading begins
        function placed(start: real, itemWidth: real) : real {
            return Theme.mirrored ? width - start - itemWidth : start;
        }

        //* A part of the window that was measured from that edge, or the other way round. Empty ones stay as they are.
        function turned(area: rect) : rect {
            return Theme.mirrored && area.width > 0 ? Qt.rect(__root.width - area.x - area.width, area.y, area.width, area.height) : area;
        }

        //* Not only exactly on the line, it is thinner than a finger. A label is what the driver has aimed at.
        function chooseRouteAt(position) {
            const labelRow = routeTimes.rowAt(position);
            if (labelRow >= 0) {
                routePreview.chooseOnMap(labelRow);
                return ;
            }
            const place = navit1.coordinateAt(position.x, position.y);
            const beside = navit1.coordinateAt(position.x + Theme.touchSize / 2, position.y);
            routePreview.chooseOnMap(alternatives.rowAt(place, Math.hypot(beside.x - place.x, beside.y - place.y)));
        }

        anchors.fill: parent
        // the margins change sides together with everything else, but the edges of the screen don't
        anchors.leftMargin: Theme.mirrored ? insets.right : insets.left
        anchors.topMargin: insets.top
        anchors.rightMargin: Theme.mirrored ? insets.left : insets.right
        anchors.bottomMargin: insets.bottom

        // The buttons on the map
        KeyScope {
            active: keys.onButtons && __root.choosingOnMap === ""
            first: mapNavigationBar.searchButton
            onBackRequested: __root.state = __root.prevState
        }

        Loader {
            objectName: "debugTexts"
            anchors.left: parent.left
            active: NavitController.developer

            sourceComponent: DebugTexts {
                map: __root.navit1
            }

        }

        Timer {
            id: mapControlsTimer

            objectName: "mapControlsTimer"
            // somebody who has the frame on one of them would have to begin again
            interval: keys.used ? 30000 : 10000
            running: false
            repeat: false
            onTriggered: {
                __root.state = __root.prevState;
            }
        }

        MapControls {
            id: mapControls

            property real startX: -width

            function showControls() {
                if (__root.state != "mapControlsVisible") {
                    __root.prevState = __root.state;
                    __root.state = "mapControlsVisible";
                }
                mapControlsTimer.restart();
            }

            function restartTimer() {
                if (mapControlsTimer.running)
                    mapControlsTimer.restart();

            }

            x: controls.placed(startX, width)
            anchors.topMargin: parent.height * 0.05
            anchors.top: parent.top
            anchors.bottom: mapNavigationBar.top
            pitch: navit1 ? navit1.pitch : 0
            orientation: navit1 ? navit1.orientation : 0
            autoZoom: navit1 ? navit1.autoZoom : false
            autoZoomPaused: navit1 ? navit1.autoZoom && navit1.away : false
            // the sheet needs the space
            opacity: placeSheet.visible ? 0 : 1
            enabled: !placeSheet.visible
            onDimensionClicked: {
                restartTimer();
                if (navit1.pitch != 0)
                    navit1.pitch = 0;
                else
                    navit1.pitch = 45;
            }
            onZoomInClicked: {
                restartTimer();
                navit1.zoomIn(2);
            }
            onZoomOutClicked: {
                restartTimer();
                navit1.zoomOut(2);
            }
            onZoomModeClicked: {
                restartTimer();
                navit1.autoZoom = !navit1.autoZoom;
                __root.manualZoom = !navit1.autoZoom;
            }
            onCompassClicked: {
                navit1.orientation = -1;
            }
        }

        MapNavigationBar {
            id: mapNavigationBar

            width: parent.width * 0.95
            height: __root.barHeight
            // the buttons aren't cut off by every renderer if there is no width at all
            visible: width > 0
            clip: true
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottomMargin: parent.height * 0.05
            anchors.bottom: parent.bottom
            timeLeft: navigationState.timeLeft
            distanceLeft: navigationState.distance
            arrivalTime: navigationState.arrivalTime
            menuMarked: mapsController.newUpdates && !drivingState.reduced
            onSearchButtonClicked: __root.openSearch()
            onMenuButtonClicked: __root.openMenu()
        }

        // The driver wants it to be quiet at once, so it is always there on the way. The other buttons of the map
        // appear beside the edge of the screen, and this one makes space for them.
        ThemeButton {
            id: muteButton

            readonly property real column: (parent.width * 0.025) + (mapNavigationBar.height / 2) - (width / 2)
            readonly property real startX: Math.max(column, mapControls.startX + mapControls.width + Theme.spacing)

            objectName: "muteButton"
            x: controls.placed(startX, width)
            y: mapNavigationBar.y - height - Theme.spacing
            visible: instructions.driving && voiceState.available && !placeSheet.visible && !__root.drawerOpen
            icon: voiceState.muted ? "assets/ionicons/md-volume-off.svg" : "assets/ionicons/md-volume-high.svg"
            iconColor: voiceState.muted ? Theme.warning : Theme.foreground
            onClicked: voiceState.muted = !voiceState.muted
        }

        // At the edge, where neither the instructions nor the arrow of the vehicle are
        AlertSign {
            id: alertSign

            readonly property real margin: parent.width * 0.025
            readonly property real freeStart: __root.drawerOpen && !__root.portrait ? controls.turned(controls.freeArea).x - controls.startInset : 0
            readonly property real startX: Math.max(freeStart + margin, mapControls.startX + mapControls.width + Theme.spacing)

            objectName: "alertSign"
            x: controls.placed(startX, width)
            y: muteButton.y - height - Theme.spacing
            visible: alertState.active && !placeSheet.visible && !__root.overview && !__root.tourOpen && !(__root.drawerOpen && __root.portrait)
            image: alertState.image
            distance: alertState.distance
            limit: alertState.limit
        }

        StreetLabel {
            id: currentStreet

            // the vehicle is in the middle
            readonly property real startX: onlyNotice ? mapNavigationBar.x : (parent.width - width) / 2

            maximumWidth: mapNavigationBar.freeWidth - Theme.spacing * 2
            anchors.verticalCenter: mapNavigationBar.verticalCenter
            anchors.verticalCenterOffset: onlyNotice ? -(mapNavigationBar.height + height) / 2 - Theme.spacing : 0
            x: controls.placed(startX, width)
            street: navigationState.currentStreet
            estimated: navigationState.positionEstimated
            // a drawer would cover a part of the name
            opacity: instructions.besideDrawer && !__root.portrait ? 0 : 1
        }

        Instructions {
            id: instructions

            readonly property real margin: parent.width * 0.025
            readonly property real usualY: parent.height * 0.025
            //* The driver needs them while something else is open, too. They are next to the drawer, or below it.
            readonly property bool besideDrawer: drivingState.reduced && __root.drawerOpen
            readonly property bool driving: mapNavigationBar.state == "navigationState" && !__root.overview && !__root.tourOpen
            //* The menu is on the other side of the map
            readonly property bool atStart: besideDrawer && (__root.menuOpen || __root.portrait)
            readonly property real startX: atStart ? margin : parent.width - width - margin

            maximumWidth: {
                if (!besideDrawer)
                    return parent.width * (__root.portrait ? 0.8 : 0.6);

                return __root.portrait ? speedGauge.startX - margin - Theme.spacing : parent.width - __root.drawerWidth - 2 * margin;
            }
            visible: driving && !noRoute.lost
            x: controls.placed(startX, width)
            y: besideDrawer && __root.portrait ? __root.drawerHeight + usualY : usualY
            icon: navigationState.nextTurnIcon
            distance: navigationState.nextTurnDistance
            street: junctionInfo.signShown ? navigationState.nextTurnBesideSign : navigationState.nextTurn
        }

        JunctionInfo {
            id: junctionInfo

            // the things below it are in the same place whether there are lanes now or not
            readonly property real usedHeight: visible ? height : 0
            readonly property real startX: instructions.startX + (instructions.atStart ? 0 : instructions.width - width)

            // the sheet of a place and the lower half of a drawer need the space of a high screen
            visible: instructions.visible && !(__root.portrait && (placeSheet.visible || instructions.besideDrawer))
            maximumWidth: Math.min(instructions.maximumWidth, parent.width * (__root.portrait ? 0.8 : 0.45))
            maximumHeight: (recenterButton.startX < parent.width ? recenterButton.y : speedGauge.y) - y - Theme.spacing
            atLeft: instructions.atStart !== Theme.mirrored
            x: controls.placed(startX, width)
            y: instructions.y + instructions.height
            sign: navigationState.sign
            lanes: navigationState.lanes
            lanesLeft: navigationState.lanesLeft
            lanesRight: navigationState.lanesRight
            hasLanes: navigationState.routeHasLanes
        }

        // The driver can go on with the last route after the maps were replaced. If he has left it and there is no other
        // one, he only needs to know why. It also tells for some seconds why there is another route, and that a map is gone.
        Rectangle {
            id: noRoute

            property bool lost: navigationState.routeLost
            property string notice: navigationState.routeNotice
            //* Something that has nothing to do with the route, like a card with maps that was taken out
            property string news: ""
            //* What the driver follows where there is no road
            property string line: navigationState.lineHint
            readonly property real startX: {
                if (__root.overview) {
                    const free = controls.turned(controls.freeArea);
                    return free.x - controls.startInset + free.width - Theme.spacing - width;
                }
                return instructions.startX + (instructions.atStart ? 0 : instructions.width - width);
            }

            function tell(text) {
                news = text;
                newsTimer.restart();
            }

            objectName: "noRoute"
            // the overview has its panel and its buttons beside it
            width: Math.min(Math.ceil(noRouteText.implicitWidth) + 2 * radius, __root.overview ? controls.freeArea.width - 2 * Theme.spacing : instructions.maximumWidth)
            height: noRouteText.implicitHeight + Theme.spacing * 2
            x: controls.placed(startX, width)
            y: instructions.y + (lost || !instructions.driving ? 0 : instructions.height + junctionInfo.usedHeight + Theme.spacing)
            visible: newsTimer.running || instructions.driving && (lost || line !== "" || navigationState.routeOutdated || (notice !== "" && noticeTimer.running))
            color: Theme.surface
            radius: noRouteMetrics.height / 2 + Theme.spacing
            border.color: Theme.warning
            border.width: 1
            onNoticeChanged: noticeTimer.restart()

            PlainText {
                id: noRouteText

                anchors.fill: parent
                anchors.leftMargin: parent.radius
                anchors.rightMargin: parent.radius
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: {
                    if (newsTimer.running)
                        return parent.news;

                    if (parent.lost)
                        return navigationState.routeError || qsTr("No route found");

                    if (parent.line !== "")
                        return parent.line;

                    return navigationState.routeOutdated ? qsTr("No route found on the new maps") : parent.notice;
                }
                color: Theme.foreground
                font: noRouteMetrics.font
                wrapMode: Text.Wrap
                maximumLineCount: 5
                elide: Text.ElideRight
            }

            Timer {
                id: noticeTimer

                interval: 20000
            }

            Timer {
                id: newsTimer

                interval: 20000
            }

            Connections {
                function onNoticed(text) {
                    noRoute.tell(text);
                }

                target: navigationState
            }

            FontMetrics {
                id: noRouteMetrics

                font.pixelSize: Theme.textSize
            }

        }

        RoutePreview {
            id: routePreview

            readonly property bool beside: parent.width > parent.height
            readonly property real margin: parent.width * 0.025
            // the sheet of a place needs the space
            readonly property bool shown: __root.overview && !placeSheet.visible
            readonly property real startX: margin

            x: controls.placed(startX, width)
            y: beside ? (parent.height - height) / 2 : parent.height - height - margin
            width: beside ? Math.min(implicitWidth, parent.width * 0.45) : parent.width - 2 * margin
            height: Math.min(implicitHeight, parent.height - 2 * margin)
            visible: opacity > 0
            opacity: shown ? 1 : 0
            enabled: shown
            routes: alternatives
            route: routeController
            status: navigationState.status
            timeLeft: navigationState.timeLeft
            distanceLeft: navigationState.distance
            arrivalTime: navigationState.arrivalTime
            secondsLeft: navigationState.secondsLeft
            outdated: navigationState.routeOutdated
            lost: navigationState.routeLost && routes.count > 0
            error: navigationState.routeError
            newTrip: navigation.newTrip
            canGoBack: __root.resultsBehind
            onVisibleChanged: choosingOptions = false
            onStarted: navigation.startNavigation()
            onClosed: {
                if (__root.resultsBehind)
                    navigation.backToResults();
                else
                    navigation.closeOverview();
            }
            onPoisRequested: {
                __root.prevState = "routeOverview";
                __root.state = "routeOverviewPOIs";
                searchDrawer.searchPOIs("", qsTr("Points of Interest"));
            }

            Behavior on opacity {
                NumberAnimation {
                    duration: 150
                }

            }

        }

        TourSheet {
            id: tourSheet

            readonly property bool beside: parent.width > parent.height
            readonly property real margin: parent.width * 0.025
            readonly property real startX: margin

            x: controls.placed(startX, width)
            y: parent.height - height - margin
            width: beside ? Math.min(Theme.touchSize * 6.5, parent.width * 0.5) : parent.width - 2 * margin
            height: beside ? parent.height - 2 * margin : parent.height * 0.62
            visible: __root.tourOpen
            tours: tourController
        }

        // Of the overview, the other ones are for a map that follows the vehicle
        Column {
            id: overviewButtons

            readonly property real startX: parent.width - width - routePreview.margin

            x: controls.placed(startX, width)
            y: routePreview.margin
            visible: routePreview.visible

            ThemeButton {
                radius: 0
                icon: "assets/ionicons/md-add.svg"
                onClicked: navit1.zoomIn(2)
            }

            ThemeButton {
                radius: 0
                icon: "assets/ionicons/md-remove.svg"
                onClicked: navit1.zoomOut(2)
            }

            // All of the route, after the user has looked at a part of it
            ThemeButton {
                radius: 0
                icon: "assets/ionicons/md-expand.svg"
                onClicked: navit1.zoomToRoute()
            }

        }

        MapHint {
            id: mapHint

            maximumWidth: parent.width * 0.8
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: instructions.visible ? instructions.usualY + instructions.height + junctionInfo.usedHeight + Theme.spacing : parent.height * 0.05
            text: {
                switch (__root.choosingOnMap) {
                case "home":
                    return keys.used ? qsTr("Move the map to your home and press") : qsTr("Hold a finger on your home on the map");
                case "work":
                    return keys.used ? qsTr("Move the map to your work and press") : qsTr("Hold a finger on your work on the map");
                default:
                    return keys.used ? qsTr("Move the map to the place and press") : qsTr("Hold a finger on the place on the map");
                }
            }
            stays: __root.choosingOnMap !== ""
            onCanceled: __root.choosingOnMap = ""
            covered: placeSheet.visible || __root.overview || __root.tourOpen || __root.drawerOpen
        }

        Rectangle {
            id: routeCalculating

            //* The trip has started without a position, and goes on by itself as soon as there is one
            readonly property bool waiting: routeController.started && navigationState.status === NavigationState.WaitingForPosition

            objectName: "routeCalculating"
            width: calculatingText.width + height
            height: Math.max(parent.height * 0.05, calculatingText.height * 1.2)
            anchors.topMargin: parent.height * 0.05
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            visible: (waiting || navigationState.status === NavigationState.Calculating) && !__root.overview && !__root.tourOpen
            color: Theme.surface
            radius: height / 2
            border.color: Theme.border
            border.width: 1

            PlainText {
                id: calculatingText

                width: Math.min(Math.ceil(implicitWidth), controls.width * 0.9)
                text: parent.waiting ? qsTr("Waiting for the position of the vehicle") : qsTr("Calculating Route...")
                color: Theme.foreground
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: Theme.largeTextSize
            }

        }

        ThemeButton {
            id: recenterButton

            // closing the sheet of a place does the same
            property real startX: placeSheet.visible || __root.overview || __root.tourOpen || (navit1 && !navit1.away) ? parent.width : parent.width - ((parent.width * 0.025) + (mapNavigationBar.height / 2)) - (width / 2)

            x: controls.placed(startX, width)
            anchors.verticalCenter: parent.verticalCenter
            icon: "assets/ionicons/md-locate.svg"
            onClicked: {
                __root.returnToVehicle();
            }

            // How much time is left until the map goes back by itself
            Canvas {
                readonly property real part: returnTimer.remaining
                readonly property color ringColor: Theme.accent
                readonly property real ringWidth: Theme.focusWidth * 1.5

                anchors.fill: parent
                visible: part < 1
                onPartChanged: requestPaint()
                onRingColorChanged: requestPaint()
                onPaint: {
                    const context = getContext("2d");
                    context.reset();
                    context.lineWidth = ringWidth;
                    context.strokeStyle = ringColor;
                    context.arc(width / 2, height / 2, (width - ringWidth) / 2, -Math.PI / 2, (2 * part - 0.5) * Math.PI);
                    context.stroke();
                }
            }

            Behavior on startX {
                NumberAnimation {
                    duration: 200
                }

            }

        }

        SpeedGauge {
            id: speedGauge

            readonly property real normalY: parent.height * 3 / 4 - height
            readonly property real startX: Math.min(parent.width - ((parent.width * 0.025) + (mapNavigationBar.height / 2)) - (width / 2), parent.width - width - overhang - 1)

            x: controls.placed(startX, width)
            y: {
                if (placeSheet.beside || (!placeSheet.visible && !__root.overview && !__root.tourOpen))
                    return normalY;

                const sheet = placeSheet.visible ? placeSheet : __root.tourOpen ? tourSheet : routePreview;
                return Math.min(normalY, sheet.y - height - Theme.spacing);
            }
            speed: speedState.speed
            speedKnown: speedState.speedKnown
            speedLimit: speedState.limit
            speedUnit: speedState.unit
            tooFast: speedState.tooFast
        }

        // Next to the place if the screen is wide, otherwise below it
        PlaceSheet {
            id: placeSheet

            readonly property bool beside: parent.width > parent.height
            readonly property real margin: parent.width * 0.025
            readonly property real startX: margin

            x: controls.placed(startX, width)
            y: mapNavigationBar.y - height - Theme.spacing
            width: beside ? Math.min(implicitWidth, parent.width * 0.45) : parent.width - 2 * margin
            height: implicitHeight
            visible: placeController.position !== ""
            maximumHeight: {
                // the instructions, and the speed if it is above the card
                const top = instructions.visible ? instructions.usualY + instructions.height : 0;
                const height = mapNavigationBar.y - top - Theme.spacing * 2;
                return beside ? height : Math.min(parent.height * 0.6, height - speedGauge.height - Theme.spacing);
            }
            place: placeController
            route: routeController
            driving: drivingState
            places: savedPlaces
            choosing: __root.choosingOnMap
            canGoBack: __root.resultsBehind
            onOwnPlaceRequested: (kind, label, coordinate) => {
                savePlace.save(kind, label, coordinate);
            }
            onClosed: __root.leavePlace()
            onBackRequested: {
                __root.closePlace();
                __root.backToResults();
            }
            onNumbersRequested: {
                const street = placeController.found();
                __root.closePlace();
                __root.backToResults();
                searchDrawer.showNumbers(street);
            }
            onAboutToNavigate: navigation.rememberTrip()
            onNavigated: {
                // the route is shown now
                __root.followAfterPlace = false;
                __root.closePlace();
            }
        }

        NoMapHint {
            anchors.centerIn: parent
            maximumWidth: parent.width - 2 * (Theme.touchSize + 2 * instructions.margin)
            maximumHeight: mapNavigationBar.y - 2 * instructions.usualY
            visible: mapsController.noMaps && !placeSheet.visible && !__root.overview && !__root.tourOpen && __root.choosingOnMap === ""
            maps: mapsController
            driving: drivingState
            onMapsRequested: {
                __root.prevState = "";
                __root.state = "menuDrawerOpen";
                menuDrawer.openMaps();
            }
        }

        Rectangle {
            id: overlay

            objectName: "overlay"
            color: "transparent"
            visible: false
            anchors.fill: parent

            Blocker {
                preventStealing: true
                onClicked: {
                    // it is about to disappear, together with the drawer
                    if (!__root.drawerOpen)
                        return ;

                    menuDrawer.close();
                    searchDrawer.close();
                    __root.closeDrawer();
                }
            }

        }

        // The search has round corners, and can be beside a camera or above the keyboard. The map stands still there.
        Rectangle {
            x: -controls.x
            y: -controls.y
            width: __root.width
            height: __root.height
            visible: __root.mapCovered
            color: Theme.surface
        }

        SearchDrawer {
            id: searchDrawer

            property real startX: -width

            x: controls.placed(startX, width)
            y: 0
            width: __root.drawerWidth
            // the last rows would be below the keyboard
            height: (oneField || compact) && __root.keyboard.height > 0 ? Math.min(__root.drawerHeight, Math.max(Theme.touchSize * 3, __root.keyboard.y - controls.y)) : __root.drawerHeight
            visible: false
            compact: keyPad.visible
            driving: drivingState
            links: linkController
            places: savedPlaces
            // the map shows the route then
            hasMap: __root.prevState !== "routeOverview"
            onPlaceChosen: (label, coordinate) => {
                savePlace.save(choosing, label, coordinate);
            }
            onRemoveRequested: (kind) => {
                savedPlaces[kind].clear();
            }
            onOpenSearch: {
                __root.state = "searchDrawerSearchActive";
            }
            onCloseSearch: {
                __root.state = "searchDrawerOpen";
            }
            fromOverview: __root.state === "routeOverviewPOIs"
            onCloseDrawer: {
                // the panel of the overview is where the drawer was
                if (fromOverview)
                    settlingEverywhere.restart();

                __root.closeDrawer();
            }
            onEntriesMoved: settling.restart()
            onPlaceRequested: (coordinate, label) => {
                closeDrawer();
                __root.openPlace(coordinate, label);
            }
            onResultRequested: (coordinate, label, place) => {
                __root.openResult(coordinate, label, place);
            }
            onAboutToNavigate: navigation.rememberTrip()
            onMapRequested: {
                const kind = choosing;
                closeDrawer();
                if (kind !== "")
                    __root.chooseOnMap(kind);
                else
                    mapHint.show();
            }
        }

        MenuDrawer {
            id: menuDrawer

            property real startX: parent.width

            x: controls.placed(startX, width)
            y: 0
            width: __root.drawerWidth
            // a region can be searched, the last rows would be below the keyboard
            height: __root.keyboard.height > 0 ? Math.min(__root.drawerHeight, Math.max(Theme.touchSize * 3, __root.keyboard.y - controls.y)) : __root.drawerHeight
            visible: false
            route: navigationState
            maps: mapsController
            onEntriesMoved: settling.restart()
            driving: drivingState
            places: savedPlaces
            voice: voiceState
            buildings: buildingState
            performance: performanceState
            hasBuildings: __root.navit1 !== null && __root.navit1.enable3DBuildings !== undefined
            hasDetails: __root.navit1 !== null && __root.navit1.performance !== undefined
            alerts: alertState
            onChoiceRequested: (kind) => {
                close();
                __root.state = "searchDrawerOpen";
                searchDrawer.choose(kind);
            }
            onRemoveRequested: (kind) => {
                savedPlaces[kind].clear();
            }
            onCloseMenu: __root.closeDrawer()
            onToursRequested: {
                __root.openTours();
                tourController.showFiles();
            }
            onRouteOverview: {
                navigation.routeOverview();
            }
            onCancelRoute: {
                __root.state = "";
                mapNavigationBar.setNormalState();
                routeController.cancelNavigation();
            }
        }

        SavePlace {
            id: savePlace

            anchors.fill: parent
            barHeight: __root.drawerOpen ? 0 : __root.barHeight
            places: savedPlaces
            driving: drivingState
            onAccepted: __root.endChoice()
        }

        LinkQuestion {
            anchors.fill: parent
            links: linkController
        }

        // Usually only in front of the drawers, nothing else changes
        Blocker {
            objectName: "settling"
            momentary: true
            visible: settlingEverywhere.running || (settling.running && __root.drawerOpen)
        }

        // Above everything, somebody who types fast doesn't have to wait
        KeyPad {
            id: keyPad

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            maximumHeight: parent.height * 0.55
            onClosed: settling.restart()
        }

    }

}
