import NavitGUI
import QtQuick

Item {
    id: __root

    property string prevState: ""
    //* The map, its type depends on the renderer
    readonly property var navit1: mapLoader.item
    //* Of the bars at the bottom
    readonly property int barHeight: Math.max(Theme.touchSize, Math.min(Theme.touchSize * 1.3, width > height ? height * 0.15 : width * 0.2))

    /**
     * Show what can be done with a place on the map
     *
     * @param position where the place is on the screen
     * @param coordinate map coordinate of the place
     * @param label name of the place, its address is searched if this is empty
     */
    function openPinpoint(position, coordinate, label) {
        pinpointPopup.mouseY = position.y - insets.top;
        pinpointPopup.mouseX = position.x - insets.left;
        placeController.select(coordinate, label);
        pinpointPopup.open();
    }

    height: parent.height
    onStateChanged: {
        if (state != "mapControlsVisible")
            mapControlsTimer.stop();

    }
    states: [
        State {
            name: "mapControlsVisible"

            PropertyChanges {
                target: mapControls
                x: (parent.width * 0.025) + (mapNavigationBar.height / 2) - (width / 2)
            }

        },
        State {
            name: "searchDrawerOpen"

            PropertyChanges {
                target: searchDrawer
                x: 0
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: Theme.scrim
                visible: true
            }

        },
        State {
            name: "searchDrawerSearchActive"

            PropertyChanges {
                target: searchDrawer
                x: 0
                width: parent.width
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: Theme.scrim
                visible: true
            }

        },
        State {
            name: "routeOverview"

            PropertyChanges {
                target: overlay
                color: "transparent"
                visible: false
            }

            PropertyChanges {
                target: destinationBar
                width: parent.width > parent.height ? parent.height : parent.width
                visible: true
            }

            PropertyChanges {
                target: mapNavigationBar
                width: 0
            }

            PropertyChanges {
                target: mapControls
                x: (parent.width * 0.025) + (mapNavigationBar.height / 2) - (width / 2)
                state: "routeOverview"
            }

            PropertyChanges {
                target: destinationDetailsBar
                width: parent.width > parent.height ? parent.height : parent.width
                visible: true
            }

        },
        State {
            name: "menuDrawerOpen"

            PropertyChanges {
                target: menuDrawer
                x: parent.width - width
                visible: true
            }

            PropertyChanges {
                target: overlay
                color: Theme.scrim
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
                target: destinationBar
                width: parent.width > parent.height ? parent.height : parent.width
                visible: true
            }

            PropertyChanges {
                target: mapNavigationBar
                width: 0
            }

            PropertyChanges {
                target: mapControls
                x: (parent.width * 0.025) + (mapNavigationBar.height / 2) - (width / 2)
                state: "routeOverview"
            }

            PropertyChanges {
                target: destinationDetailsBar
                width: parent.width > parent.height ? parent.height : parent.width
                visible: true
            }

            PropertyChanges {
                target: searchDrawer
                x: 0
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
                    property: "x"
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
                property: "x"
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
                property: "x"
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
                property: "x"
                easing.type: Easing.InOutQuad
            }

        },
        Transition {
            to: "routeOverview"
            reversible: true

            SequentialAnimation {
                PropertyAction {
                    property: "visible"
                    value: true
                }

                ParallelAnimation {
                    ColorAnimation {
                    }

                    NumberAnimation {
                        property: "width"
                        easing.type: Easing.InOutQuad
                    }

                    NumberAnimation {
                        property: "x"
                        easing.type: Easing.InOutQuad
                    }

                }

                PropertyAction {
                    property: "visible"
                    value: false
                }

            }

        }
    ]

    QtObject {
        id: navigation

        property int previous_pitch: 0
        property int previous_zoom: 0

        function routeOverview() {
            previous_pitch = navit1.pitch;
            __root.state = "routeOverview";
            navit1.pitch = 0;
            navit1.followVehicle = false;
            navit1.zoomToRoute();
            navit1.zoomOut(2);
        }

        function startNavigation() {
            __root.state = "";
            __root.prevState = "";
            mapNavigationBar.setNavigationState();
            navit1.pitch = 45;
            navit1.orientation = -1;
            navit1.followVehicle = true;
            navit1.autoZoom = true;
            navit1.centerOnPosition();
        }

        function cancelNavigation() {
            __root.state = __root.prevState;
            __root.prevState = "";
            navit1.followVehicle = true;
            navit1.pitch = 0;
        }

    }

    NavigationState {
        id: navigationState

        navit: NavitController
        onStatusChanged: {
            if (status === NavigationState.Navigating)
                mapNavigationBar.setNavigationState();

        }
    }

    SpeedState {
        id: speedState

        navit: NavitController
    }

    RouteController {
        id: routeController

        navit: NavitController
        onDestinationAdded: (destination) => {
            navigation.routeOverview();
            destinationDetailsBar.address = destination;
        }
        onNavigationFinished: mapNavigationBar.setNormalState()
    }

    PlaceController {
        id: placeController

        navit: NavitController
    }

    WindowInsets {
        id: insets

        window: __root.Window.window
    }

    Loader {
        id: mapLoader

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
            if (__root.state == "")
                mapControls.showControls();

        }

        function onRightButtonClicked(position) {
            navit1.followVehicle = false;
            __root.openPinpoint(position, navit1.coordinateAt(position.x, position.y), "");
        }

        function onPositionChanged() {
            mapControls.restartTimer();
        }

        // only the 3D map knows what is selected
        function onPoiClicked(label, coordinate, position) {
            __root.openPinpoint(position, coordinate, label);
        }

        target: navit1
        ignoreUnknownSignals: true
    }

    // Everything but the map keeps away from the edges that can't be used
    Item {
        id: controls

        anchors.fill: parent
        anchors.leftMargin: insets.left
        anchors.topMargin: insets.top
        anchors.rightMargin: insets.right
        anchors.bottomMargin: insets.bottom

        // Only for developers
        Column {
            objectName: "debugTexts"

            Text {
                text: "Zoom Level : " + (navit1 ? navit1.zoomLevel : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize
            }

            Text {
                text: "Pitch : " + (navit1 ? navit1.pitch : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize
            }

            Text {
                text: "Orientation : " + (navit1 ? navit1.orientation : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize

                MouseArea {
                    anchors.fill: parent
                    onClicked: navit1.orientation = navit1.orientation === -1 ? 0 : -1
                }

            }

            Text {
                text: "Follow Vehicle : " + (navit1 ? navit1.followVehicle : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize

                MouseArea {
                    anchors.fill: parent
                    onClicked: navit1.followVehicle = !navit1.followVehicle
                }

            }

            Text {
                text: "Tracking : " + (navit1 ? navit1.tracking : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize

                MouseArea {
                    anchors.fill: parent
                    onClicked: navit1.tracking = !navit1.tracking
                }

            }

            Text {
                text: "Auto Zoom : " + (navit1 ? navit1.autoZoom : "")
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize

                MouseArea {
                    anchors.fill: parent
                    onClicked: navit1.autoZoom = !navit1.autoZoom
                }

            }

        }

        Timer {
            id: mapControlsTimer

            interval: 10000
            running: false
            repeat: false
            onTriggered: {
                __root.state = __root.prevState;
            }
        }

        MapControls {
            id: mapControls

            function showControls() {
                if (__root.state != "mapControlsVisible") {
                    __root.prevState = __root.state;
                    __root.state = "mapControlsVisible";
                }
                mapControlsTimer.restart();
            }

            function restartTimer() {
                mapControlsTimer.restart();
            }

            x: -width
            anchors.topMargin: parent.height * 0.05
            anchors.top: parent.top
            anchors.bottom: mapNavigationBar.top
            pitch: navit1 ? navit1.pitch : 0
            orientation: navit1 ? navit1.orientation : 0
            autoZoom: navit1 ? navit1.autoZoom : false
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
            }
            onCompassClicked: {
                navit1.orientation = -1;
            }
        }

        MapNavigationBar {
            id: mapNavigationBar

            width: parent.width * 0.95
            height: __root.barHeight
            clip: true
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottomMargin: parent.height * 0.05
            anchors.bottom: parent.bottom
            timeLeft: navigationState.timeLeft
            distanceLeft: navigationState.distance
            arrivalTime: navigationState.arrivalTime
            onSearchButtonClicked: {
                __root.state = "searchDrawerOpen";
            }
            onMenuButtonClicked: {
                __root.prevState = __root.state;
                __root.state = "menuDrawerOpen";
            }
        }

        Rectangle {
            id: currentStreet

            // rounded up, the text would be cut if it had a tiny bit less than it needs
            width: Math.min(Math.ceil(currenStreetText.implicitWidth + height), mapNavigationBar.freeWidth - Theme.spacing * 2)
            // not if there is only space for a few letters
            visible: navigationState.currentStreet !== "" && width >= Math.min(currenStreetText.implicitWidth + height, height * 4)
            height: Math.max(parent.height * 0.05, currenStreetText.height * 1.2)
            color: Theme.surface
            radius: height / 2
            anchors.verticalCenter: destinationBar.verticalCenter
            anchors.horizontalCenter: parent.horizontalCenter
            border.color: Theme.border
            border.width: 1

            Text {
                id: currenStreetText

                text: navigationState.currentStreet
                color: Theme.foreground
                width: parent.width - parent.height
                elide: Text.ElideRight
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                anchors.verticalCenter: parent.verticalCenter
                font.pixelSize: Theme.largeTextSize
            }

        }

        Instructions {
            id: instructions

            maximumWidth: parent.width * 0.6
            visible: mapNavigationBar.state == "navigationState" && !destinationDetailsBar.visible
            anchors.rightMargin: parent.width * 0.025
            anchors.right: parent.right
            anchors.topMargin: parent.height * 0.025
            anchors.top: parent.top
            icon: navigationState.nextTurnIcon
            distance: navigationState.nextTurnDistance
            street: navigationState.nextTurn
        }

        DestinationBar {
            id: destinationBar

            height: __root.barHeight
            visible: false
            clip: true
            anchors.bottomMargin: parent.height * 0.05
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            timeLeft: navigationState.timeLeft
            distanceLeft: navigationState.distance
            arrivalTime: navigationState.arrivalTime
            onCancelButtonClicked: {
                navigation.cancelNavigation();
            }
            onRouteDetailsClicked: {
            }
            onStartButtonClicked: {
                navigation.startNavigation();
            }
        }

        DestinationDetailsBar {
            id: destinationDetailsBar

            height: implicitHeight
            anchors.topMargin: parent.height * 0.05
            clip: true
            anchors.top: routeCalculating.visible ? routeCalculating.bottom : parent.top
            anchors.horizontalCenter: parent.horizontalCenter
            width: 0
            visible: false
            onPoisClicked: {
                __root.state = "routeOverviewPOIs";
                searchDrawer.searchPOIs("");
            }
        }

        Rectangle {
            id: routeCalculating

            width: calculatingText.width + height
            height: Math.max(parent.height * 0.05, calculatingText.height * 1.2)
            anchors.topMargin: parent.height * 0.05
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            visible: navigationState.status === NavigationState.Calculating
            color: Theme.surface
            radius: height / 2
            border.color: Theme.border
            border.width: 1

            Text {
                id: calculatingText

                text: qsTr("Calculating Route...")
                color: Theme.foreground
                anchors.verticalCenter: parent.verticalCenter
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: Theme.largeTextSize
            }

        }

        ThemeButton {
            id: recenterButton

            x: navit1 && navit1.followVehicle ? parent.width : parent.width - ((parent.width * 0.025) + (mapNavigationBar.height / 2)) - (width / 2)
            anchors.verticalCenter: parent.verticalCenter
            icon: "assets/ionicons/md-locate.svg"
            onClicked: {
                navit1.followVehicle = true;
                navit1.autoZoom = true;
                navit1.orientation = -1;
                navit1.centerOnPosition();
            }

            Behavior on x {
                NumberAnimation {
                    duration: 200
                }

            }

        }

        SpeedGauge {
            id: speedGauge

            x: Math.min(parent.width - ((parent.width * 0.025) + (mapNavigationBar.height / 2)) - (width / 2), parent.width - width - overhang - 1)
            anchors.verticalCenterOffset: parent.height / 4 - height / 2
            anchors.verticalCenter: parent.verticalCenter
            speed: speedState.speed
            speedLimit: speedState.limit
            speedUnit: speedState.unit
            tooFast: speedState.tooFast
        }

        Rectangle {
            id: overlay

            color: "transparent"
            visible: false
            anchors.fill: parent

            MouseArea {
                id: mouseArea

                anchors.fill: parent
                preventStealing: true
                onClicked: {
                    menuDrawer.close();
                    searchDrawer.close();
                    __root.state = "";
                }
            }

        }

        MapPinpointPopup {
            id: pinpointPopup

            property real mouseX: 0
            property real mouseY: 0

            label: placeController.label
            position: placeController.position
            width: Math.min(implicitWidth, parent.width)
            horizontalPosition: mouseX + width > parent.width ? "right" : "left"
            verticalPosition: mouseY + height > parent.height ? "bottom" : "top"
            x: horizontalPosition == "right" ? Math.max(0, mouseX - width) : mouseX
            y: verticalPosition == "bottom" ? Math.max(0, mouseY - height) : mouseY
            onClosed: placeController.clear()
            onMenuItemClicked: (action) => {
                switch (action) {
                case "setDestination":
                    routeController.setDestination(placeController.label, placeController.coordinate);
                    break;
                case "addStop":
                    routeController.addStop(placeController.label, placeController.coordinate, 0);
                    break;
                case "setPosition":
                    routeController.setPosition(placeController.coordinate);
                    break;
                case "bookmark":
                    routeController.addBookmark(placeController.label, placeController.coordinate);
                    break;
                case "pois":
                    break;
                }
                pinpointPopup.close();
            }
        }

        SearchDrawer {
            id: searchDrawer

            x: -width
            y: 0
            width: parent.width < parent.height ? parent.width * 0.9 : parent.width / 2
            height: parent.height
            visible: false
            onOpenSearch: {
                __root.state = "searchDrawerSearchActive";
            }
            onCloseSearch: {
                __root.state = "searchDrawerOpen";
            }
            onCloseDrawer: {
                __root.state = "";
                __root.prevState = "";
            }
            onPlaceRequested: (coordinate, label) => {
                navit1.centerOn(coordinate);
                __root.openPinpoint(Qt.point(__root.width / 2, __root.height / 2), coordinate, label);
            }
        }

        MenuDrawer {
            id: menuDrawer

            x: parent.width
            y: 0
            width: parent.width < parent.height ? parent.width * 0.9 : parent.width / 2
            height: parent.height
            visible: false
            onCloseMenu: {
                navigation.cancelNavigation();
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

    }

}
