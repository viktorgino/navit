import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: __root

    required property DrivingState driving
    //* Why there are no points of interest. Empty while they are searched, or if there are some.
    readonly property string noPOIs: {
        const pois = searchController.pois;
        if (!pois.complete)
            return "";

        if (pois.failedRegion !== "")
            return qsTr("The map of %1 can't be searched").arg(pois.failedRegion);

        if (!pois.hasMap)
            return qsTr("No map of this place can be searched");

        return qsTr("Nothing found within %1").arg(pois.searchedDistance);
    }

    signal openSearch()
    signal closeSearch()
    signal closeDrawer()
    //* Something else may be under a finger now
    signal entriesMoved()
    signal placeRequested(point coordinate, string label)

    function close() {
        stackView.clear();
        stackView.push(mainComponent);
        // somebody who couldn't finish an address while driving goes on with it later
        if (driving.reduced)
            searchController.addresses.goBackToText();
        else
            searchController.addresses.reset();
        searchController.pois.reset();
        // the keyboard would come back when the vehicle stops
        search.focus = false;
        __root.state = "";
    }

    //* There is a destination now, but close() has kept what was typed while driving
    function forgetAddress() {
        if (searchController.addresses.searchQuery !== "" || searchController.addresses.town !== "")
            searchController.addresses.reset();

    }

    function navigateToAddress() {
        searchController.addresses.setAddressAsDestination();
        closeDrawer();
        forgetAddress();
    }

    /**
     * Search points of interest around the center of the map, or around the vehicle while it drives
     *
     * @param type name of the item type, empty for all of them
     * @param title what is searched, for the user
     */
    function searchPOIs(type, title) {
        poisTitle.text = title;
        searchController.pois.search(type, title);
        stackView.push(searchResultsComponents, {
            "results": searchController.pois
        });
        __root.state = "poiView";
    }

    clip: true
    onCloseSearch: {
        close();
    }
    onCloseDrawer: {
        close();
    }
    onStateChanged: {
        if (state == "searchOpen")
            stackView.push(searchResultsComponents);
        else if (state == "")
            stackView.pop();
    }
    states: [
        State {
            name: "searchOpen"

            PropertyChanges {
                target: backButton
                height: Theme.touchSize
            }

            PropertyChanges {
                target: closeButton
                height: Theme.touchSize
            }

            PropertyChanges {
                target: searchBar
                anchors.rightMargin: Theme.spacing
                anchors.leftMargin: Theme.spacing
            }

            PropertyChanges {
                target: pois
                height: 0
                visible: false
            }

            PropertyChanges {
                target: headerContainer
                height: Theme.touchSize * 2 + Theme.spacing
            }

            PropertyChanges {
                target: addressWrapper
                visible: true
            }

        },
        State {
            name: "poiView"

            PropertyChanges {
                target: pois
                height: 0
            }

            PropertyChanges {
                target: poisHeader
                height: headerContainer.height
                width: headerContainer.width
            }

            PropertyChanges {
                target: searchWrapper
                width: 0
                height: 0
            }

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

            NumberAnimation {
                property: "anchors.rightMargin"
                easing.type: Easing.InOutQuad
            }

            NumberAnimation {
                property: "anchors.leftMargin"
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
        function onPlaceRequested(coordinate, label) {
            __root.placeRequested(coordinate, label);
        }

        target: searchController.pois
    }

    Rectangle {
        id: contentRect

        color: Theme.panel
        radius: Theme.radius
        clip: true
        anchors.topMargin: parent.height * 0.02
        anchors.bottomMargin: parent.height * 0.02
        anchors.rightMargin: parent.height * 0.02
        anchors.leftMargin: parent.height * 0.02
        anchors.fill: parent

        Item {
            id: element

            anchors.fill: parent
            anchors.topMargin: parent.radius
            anchors.rightMargin: parent.radius
            anchors.leftMargin: parent.radius
            anchors.bottomMargin: parent.radius

            Item {
                id: contentWrapper

                anchors.topMargin: contentRect.radius
                clip: true
                anchors.top: headerContainer.bottom
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left

                POIs {
                    id: pois

                    height: Theme.touchSize * 1.3
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.left: parent.left
                    anchors.leftMargin: 0
                    onPoiClicked: (type, name) => {
                        __root.searchPOIs(type, name);
                    }
                }

                StackView {
                    id: stackView

                    initialItem: mainComponent
                    anchors.topMargin: pois.height > 0 ? Theme.spacing : 0
                    anchors.top: pois.bottom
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

                // The next step is to type something, so that there is nothing else to do with it while driving
                ThemeButton {
                    readonly property string place: searchController.addresses.street || searchController.addresses.town

                    visible: __root.driving.reduced && __root.state === "searchOpen" && place !== "" && stackView.currentItem !== null && stackView.currentItem.count === 0
                    primary: true
                    text: qsTr("Navigate to %1").arg(place)
                    anchors.top: stackView.top
                    anchors.left: stackView.left
                    anchors.right: stackView.right
                    anchors.margins: Theme.spacing
                    onClicked: __root.navigateToAddress()
                }

                // There is always space for it while driving, so that nothing moves when more is found
                DrivingNotice {
                    id: notice

                    readonly property bool isNeeded: __root.state === "searchOpen" || (stackView.currentItem !== null && stackView.currentItem.isCut === true)

                    height: __root.driving.reduced && __root.state !== "" ? Theme.touchSize : 0
                    visible: height > 0 && isNeeded
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    driving: __root.driving
                    text: __root.state === "searchOpen" ? qsTr("Addresses and more when parked") : qsTr("More when parked")
                }

            }

            Item {
                id: headerContainer

                height: Theme.touchSize
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right

                Item {
                    id: searchWrapper

                    height: Theme.touchSize
                    anchors.top: parent.top
                    anchors.topMargin: 0
                    anchors.horizontalCenter: parent.horizontalCenter
                    clip: true
                    width: parent.width

                    ThemeButton {
                        id: backButton

                        width: height
                        height: 0
                        visible: height > 0
                        anchors.verticalCenter: searchBar.verticalCenter
                        icon: "assets/ionicons/md-arrow-back.svg"
                        onClicked: __root.closeSearch()
                    }

                    Rectangle {
                        id: searchBar

                        visible: !searchNotice.visible
                        height: parent.height
                        color: Theme.surface
                        border.color: Theme.border
                        border.width: 1
                        radius: parent.height / 2
                        anchors.rightMargin: 0
                        anchors.leftMargin: 0
                        anchors.left: backButton.right
                        anchors.right: closeButton.left
                        anchors.top: parent.top
                        anchors.topMargin: 0

                        TextField {
                            id: search

                            // the text stays, and the keys come back with it
                            enabled: !__root.driving.reduced
                            anchors.right: searchIcon.left
                            anchors.rightMargin: 0
                            placeholderText: qsTr("Enter destination")
                            color: enabled ? Theme.foreground : Theme.disabled
                            placeholderTextColor: enabled ? Theme.secondary : Theme.disabled
                            selectionColor: Theme.accent
                            selectedTextColor: Theme.surface
                            font.pixelSize: Theme.textSize
                            anchors.top: parent.top
                            anchors.topMargin: 0
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 0
                            anchors.leftMargin: parent.height / 4
                            anchors.left: parent.left
                            text: searchController.addresses.searchQuery
                            onPressed: {
                                __root.state = "searchOpen";
                                __root.openSearch();
                                stackView.push(searchResultsComponents, {
                                    "results": searchController.addresses
                                });
                            }

                            Binding {
                                target: searchController.addresses
                                property: "searchQuery"
                                value: search.text
                            }

                            background: Item {
                            }

                        }

                        Icon {
                            id: searchIcon

                            width: height
                            height: parent.height * 0.6
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.rightMargin: height / 2
                            anchors.right: parent.right
                            source: "assets/ionicons/md-search.svg"
                            color: search.enabled ? Theme.foreground : Theme.disabled
                        }

                    }

                    DrivingNotice {
                        id: searchNotice

                        visible: __root.driving.reduced && __root.state === ""
                        anchors.fill: searchBar
                        driving: __root.driving
                        text: qsTr("Addresses and more when parked")
                    }

                    ThemeButton {
                        id: closeButton

                        width: height
                        height: 0
                        visible: height > 0
                        anchors.verticalCenter: searchBar.verticalCenter
                        anchors.right: parent.right
                        icon: "assets/ionicons/md-close.svg"
                        onClicked: __root.closeDrawer()
                    }

                }

                Item {
                    id: poisHeader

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
                            id: poisTitle

                            // between the buttons
                            anchors.fill: parent
                            anchors.leftMargin: height + Theme.spacing
                            anchors.rightMargin: height + Theme.spacing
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
                        onClicked: __root.closeSearch()
                    }

                    ThemeButton {
                        width: height
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        icon: "assets/ionicons/md-close.svg"
                        onClicked: __root.closeDrawer()
                    }

                }

                Item {
                    id: addressWrapper

                    width: parent.width
                    height: Theme.touchSize
                    visible: false
                    anchors.topMargin: Theme.spacing
                    anchors.top: searchWrapper.bottom

                    SearchDrawerBreadcrumbs {
                        id: breadcrumbs

                        // the next step is to type something else
                        enabled: !__root.driving.reduced
                        reduced: __root.driving.reduced
                        anchors.rightMargin: Theme.spacing
                        anchors.right: viewAddress.left
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.top: parent.top
                        country: searchController.addresses.country
                        town: searchController.addresses.town
                        street: searchController.addresses.street
                        house: searchController.addresses.house
                        onCountryClicked: {
                            searchController.addresses.currentSearchType = NavitSearchModel.SearchCountry;
                        }
                        onTownClicked: {
                            searchController.addresses.currentSearchType = NavitSearchModel.SearchTown;
                        }
                        onStreetClicked: {
                            searchController.addresses.currentSearchType = NavitSearchModel.SearchStreet;
                        }
                        onHouseClicked: {
                        }
                    }

                    ThemeButton {
                        id: viewAddress

                        anchors.rightMargin: Theme.spacing
                        anchors.right: addressMenu.left
                        visible: searchController.addresses.town
                        icon: "assets/ionicons/md-arrow-forward.svg"
                        onClicked: __root.navigateToAddress()
                    }

                    ThemeButton {
                        id: addressMenu

                        anchors.right: parent.right
                        icon: "assets/ionicons/md-more.svg"
                        // a finger has no cursor
                        onClicked: contextMenu.popup(addressMenu, 0, height)

                        SearchDrawerContextMenu {
                            id: contextMenu

                            reduced: __root.driving.reduced
                            onItemClicked: (action) => {
                                switch (action) {
                                case "addBookmark":
                                    searchController.addresses.addAddressAsBookmark();
                                    break;
                                case "setPosition":
                                    searchController.addresses.setAddressAsPosition();
                                    break;
                                case "addStop":
                                    searchController.addresses.addAddressStop();
                                    break;
                                case "setDestination":
                                    searchController.addresses.setAddressAsDestination();
                                    break;
                                case "view":
                                    // this closes it already
                                    searchController.addresses.viewAddressOnMap();
                                    return ;
                                }
                                __root.closeDrawer();
                                __root.forgetAddress();
                            }
                        }

                    }

                }

            }

        }

    }

    Component {
        id: mainComponent

        SearchDrawerMain {
            width: stackView.width
            height: stackView.height
            boxRadius: contentRect.radius / 2
            controller: searchController
            driving: __root.driving
        }

    }

    Component {
        id: searchResultsComponents

        SearchDrawerSearchResults {
            boxRadius: contentRect.radius / 2
            reduced: __root.driving.reduced
            emptyText: __root.state == "poiView" ? __root.noPOIs : ""
            onItemClicked: (index) => {
                if (__root.state == "poiView") {
                    searchController.pois.setAsDestination(index);
                } else if (__root.state == "searchOpen") {
                    // nothing can be typed for the next step while driving, the route is shown at once then
                    if (!__root.driving.reduced || !searchController.addresses.setAsDestination(index))
                        searchController.addresses.select(index);

                }
            }
            onViewRequested: (index) => {
                if (__root.state == "poiView")
                    searchController.pois.viewOnMap(index);
                else
                    searchController.addresses.viewResultOnMap(index);
            }
        }

    }

}
