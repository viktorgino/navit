import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: __root

    //* Where the instructions come from
    required property NavigationState route
    required property DrivingState driving
    required property SavedPlaces places
    required property MapsController maps
    required property VoiceState voice
    required property BuildingState buildings
    required property PerformanceState performance
    //* Whether the map can show buildings with their height
    required property bool hasBuildings
    //* Whether there is something to choose with "Map Details"
    required property bool hasDetails
    required property AlertState alerts

    signal closeMenu()
    signal routeOverview()
    signal cancelRoute()
    //* The user wants to tell where "home" or "work" is
    signal choiceRequested(string kind)
    signal removeRequested(string kind)
    //* Something else may be at the place where a finger is about to touch the page
    signal entriesMoved()
    //* The user wants to open or write a file with places or tracks
    signal toursRequested()

    function close() {
        while (menuStack.depth > 1)menuStack.pop()
    }

    //* One page, or out of the menu
    function goBack() {
        const page = menuStack.currentItem;
        if (page.searching)
            page.endSearch();
        else if (menuStack.depth > 1)
            menuStack.pop();
        else
            closeMenu();
    }

    //* The page where maps can be installed
    function openMaps() {
        close();
        menuStack.push(regionsView);
    }

    function isAvailable(action) {
        switch (action) {
        case "":
            // there is nothing behind some entries yet
            return false;
        case "routeOverview":
            return route.status !== NavigationState.Idle;
        case "routeDetails":
            return route.distance !== "" && !driving.reduced;
        case "mapRules":
        case "settings":
        case "layers":
        case "regions":
        case "voices":
        case "tours":
            return !driving.reduced;
        case "deleteHome":
            return places.home.isSet && !places.home.saving;
        case "deleteWork":
            return places.work.isSet && !places.work.saving;
        default:
            return true;
        }
    }

    //* An entry of the display settings is only there if it changes something. The map of the processor has none of them.
    function showEntry(row, name, action, icon, wanted) {
        let there = -1;
        for (let i = 0; i < menuDisplaySettingsModel.count; i++) {
            if (menuDisplaySettingsModel.get(i).action === action)
                there = i;

        }
        if (wanted && there < 0)
            menuDisplaySettingsModel.insert(row, {
            "name": name,
            "action": action,
            "imageUrl": "qrc:/NavitGUI/assets/ionicons/" + icon
        });
        else if (!wanted && there >= 0)
            menuDisplaySettingsModel.remove(there);
    }

    function updateDisplaySettings() {
        showEntry(1, qsTr("Map Details"), "mapDetails", "md-map.svg", hasDetails);
        showEntry(menuDisplaySettingsModel.count, qsTr("3D Buildings"), "buildings", "md-business.svg", hasBuildings);
    }

    //* A device without a voice can get one while Navit runs
    function updateVoice() {
        const isThere = menuModel.get(3).action === "voice";
        if (voice.available && !isThere)
            menuModel.insert(3, {
            "name": qsTr("Voice"),
            "action": "voice",
            "imageUrl": "qrc:/NavitGUI/assets/ionicons/md-volume-high.svg"
        });
        else if (!voice.available && isThere)
            menuModel.remove(3);
    }

    //* @param details See PerformanceState::details
    function nameOfDetails(details) {
        switch (details) {
        case "less":
            return qsTr("Less");
        case "more":
            return qsTr("More");
        default:
            return qsTr("Automatic");
        }
    }

    //* The one of several entries that is used has a mark
    function iconOf(action, url) {
        if (action === "voice" && voice.muted)
            return "assets/ionicons/md-volume-off.svg";

        return action === performance.details + "Details" ? "qrc:/NavitGUI/assets/ionicons/md-checkmark-circle-outline.svg" : url;
    }

    //* What is below the name of an entry
    function statusOf(action) {
        switch (action) {
        case "regions":
            // a map can be loaded while nobody looks at the page for it
            return maps.status;
        case "voice":
            return voice.muted ? qsTr("Muted") : qsTr("On");
        case "voices":
            return voice.name;
        case "buildings":
            return buildings.shown ? qsTr("On") : qsTr("Off");
        case "mapDetails":
            return nameOfDetails(performance.details);
        case "automaticDetails":
            switch (performance.automatic) {
            case "low":
                return qsTr("This device gets fewer of them");
            case "medium":
                return qsTr("This device gets most of them");
            default:
                return qsTr("This device gets all of them");
            }
        case "lessDetails":
            return qsTr("Moves smoothly on small devices");
        case "moreDetails":
            return qsTr("Needs a fast device");
        default:
            return "";
        }
    }

    //* @param model the list that has the item at `index`
    function menuItemClicked(name, action, model, index) {
        switch (action) {
        case "":
            break;
        case "cancelRoute":
            __root.cancelRoute();
            break;
        case "routeOverview":
            __root.routeOverview();
            break;
        case "routeDetails":
            // the page stays as it is while somebody reads it
            menuStack.push(routeDetailsView, {
                "directions": __root.route.directions()
            });
            break;
        case "heightProfile":
            break;
        case "regions":
            __root.openMaps();
            break;
        case "tours":
            __root.toursRequested();
            break;
        case "voice":
            __root.voice.muted = !__root.voice.muted;
            break;
        case "voices":
            menuStack.push(voicesView);
            break;
        case "buildings":
            __root.buildings.shown = !__root.buildings.shown;
            break;
        case "mapDetails":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": detailsModel
            });
            break;
        case "automaticDetails":
        case "lessDetails":
        case "moreDetails":
            // the map changes at once, it can be seen beside the page
            __root.performance.details = action.replace("Details", "");
            break;
        case "mapRules":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": mapRules,
                "onlyParked": true
            });
            break;
        case "display":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": menuDisplaySettingsModel
            });
            break;
        case "settings":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": menuSettingsModel,
                "onlyParked": true
            });
            break;
        case "alerts":
            menuStack.push(alertsView);
            break;
        case "ownPlaces":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": ownPlacesModel,
                "onlyParked": true
            });
            break;
        case "chooseHome":
            __root.choiceRequested("home");
            break;
        case "chooseWork":
            __root.choiceRequested("work");
            break;
        case "deleteHome":
            __root.removeRequested("home");
            break;
        case "deleteWork":
            __root.removeRequested("work");
            break;
        case "layouts":
            layoutsModel.sort();
            menuStack.push(menuListView, {
                "menuName": name,
                "model": layoutsModel
            });
            break;
        case "select":
            model.select(index);
            if (model.exclusive)
                menuStack.pop();

            break;
        case "layers":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": layersModel,
                "onlyParked": true
            });
            break;
        case "vehicleProfiles":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": vehicleProfilesModel,
                "onlyParked": true
            });
            break;
        case "vehicles":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": vehiclesModel,
                "onlyParked": true
            });
            break;
        case "maps":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": mapsModel,
                "onlyParked": true
            });
            break;
        }
    }

    clip: true
    onHasBuildingsChanged: updateDisplaySettings()
    onHasDetailsChanged: updateDisplaySettings()
    onCloseMenu: {
        close();
    }
    Component.onCompleted: {
        for (let i = menuModel.count - 1; i >= 0; i--) {
            if (menuModel.get(i).action === "regions" && !maps.available)
                menuModel.remove(i);

        }
        updateVoice();
        if (!voice.choosable)
            menuSettingsModel.remove(menuSettingsModel.count - 1);

        updateDisplaySettings();
    }

    KeyScope {
        page: menuStack.currentItem
        onBackRequested: __root.goBack()
    }

    Connections {
        function onChanged() {
            __root.updateVoice();
        }

        target: __root.voice
    }

    Component {
        id: menuListView

        Item {
            id: menuListViewComponent

            property alias model: listView.model
            property string menuName: ""
            //* Nothing of it can be used while driving
            property bool onlyParked: false

            PageHeader {
                id: header

                title: menuListViewComponent.menuName
                hasBack: menuListViewComponent.StackView.index > 0
                anchors.left: parent.left
                anchors.right: parent.right
                onBackRequested: menuStack.pop()
                onCloseRequested: __root.closeMenu()
            }

            Item {
                anchors.topMargin: Theme.spacing
                anchors.top: header.bottom
                anchors.right: parent.right
                anchors.bottom: notice.reserved ? notice.top : parent.bottom
                anchors.bottomMargin: notice.reserved ? Theme.spacing : 0
                anchors.left: parent.left
                visible: !notice.large

                GlanceList {
                    id: listView

                    reduced: __root.driving.reduced
                    model: menuModel

                    // if only complete entries are visible, nobody would know that there are more
                    PlaceDetails.ScrollMark {
                        objectName: "scrollMark"
                        view: listView
                        visible: !listView.reduced && listView.contentHeight > listView.height + 1
                    }

                    delegate: Rectangle {
                        id: item1

                        //* For KeyNavigator, nobody wants this with a press too much
                        readonly property bool deliberate: action === "cancelRoute"

                        width: listView.width
                        height: Theme.touchSize
                        radius: Theme.radius / 2
                        color: mouseArea.pressed ? Theme.highlight : Theme.panel
                        enabled: __root.isAvailable(action)

                        Icon {
                            id: itemImage

                            width: height
                            height: parent.height * 0.5
                            anchors.left: parent.left
                            anchors.leftMargin: (parent.height - height) / 2
                            anchors.verticalCenter: parent.verticalCenter
                            source: __root.iconOf(action, imageUrl || "")
                            color: item1.enabled ? Theme.foreground : Theme.disabled
                        }

                        PlainText {
                            id: itemName

                            text: name
                            color: item1.enabled ? Theme.foreground : Theme.disabled
                            font.pixelSize: Theme.textSize
                            font.bold: true
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            anchors.left: itemImage.right
                            anchors.leftMargin: Theme.spacing * 2
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.spacing
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.verticalCenterOffset: itemStatus.visible ? -itemStatus.height / 2 : 0
                        }

                        PlainText {
                            id: itemStatus

                            objectName: "itemStatus"
                            visible: text !== ""
                            text: __root.statusOf(action)
                            color: !item1.enabled ? Theme.disabled : action === "regions" && __root.maps.statusIsProblem ? Theme.warning : Theme.secondary
                            font.pixelSize: Theme.smallTextSize
                            elide: Text.ElideRight
                            anchors.left: itemName.left
                            anchors.right: itemName.right
                            anchors.top: itemName.bottom
                        }

                        MouseArea {
                            id: mouseArea

                            anchors.fill: parent
                            onClicked: __root.menuItemClicked(name, action, listView.model, index)
                        }

                    }

                }

            }

            DrivingNotice {
                id: notice

                //* There is space for it below the list
                readonly property bool reserved: __root.driving.reduced && !menuListViewComponent.onlyParked

                large: __root.driving.reduced && menuListViewComponent.onlyParked
                // all layouts can be used
                visible: large || (reserved && (listView.isCut || listView.model !== layoutsModel))
                height: large ? parent.height - header.height - Theme.spacing : Theme.touchSize
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                driving: __root.driving
                text: large ? qsTr("Available when parked") : qsTr("More when parked")
            }

        }

    }

    Component {
        id: routeDetailsView

        Item {
            id: routeDetails

            property var directions: []
            readonly property bool reduced: __root.driving.reduced

            // the vehicle has moved on
            onReducedChanged: {
                if (!reduced)
                    directions = __root.route.directions();

            }

            PageHeader {
                id: routeHeader

                title: qsTr("Route Details")
                anchors.left: parent.left
                anchors.right: parent.right
                onBackRequested: menuStack.pop()
                onCloseRequested: __root.closeMenu()
            }

            ListView {
                id: directionsList

                clip: true
                anchors.topMargin: Theme.spacing
                anchors.top: routeHeader.bottom
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                spacing: 1
                visible: !routeDetails.reduced
                model: routeDetails.directions

                PlaceDetails.ScrollMark {
                    objectName: "scrollMark"
                    view: directionsList
                }

                delegate: Rectangle {
                    required property string modelData

                    width: directionsList.width
                    height: direction.height + Theme.spacing * 2
                    color: Theme.surface

                    PlainText {
                        id: direction

                        text: parent.modelData
                        wrapMode: Text.Wrap
                        color: Theme.foreground
                        font.pixelSize: Theme.textSize
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.margins: Theme.spacing
                        anchors.verticalCenter: parent.verticalCenter
                    }

                }

            }

            // the next instructions are on the map
            DrivingNotice {
                visible: routeDetails.reduced
                large: true
                anchors.fill: directionsList
                driving: __root.driving
            }

        }

    }

    Component {
        id: alertsView

        AlertsPage {
            alerts: __root.alerts
            driving: __root.driving
            hasVoice: __root.voice.available
            onBackRequested: menuStack.pop()
            onCloseRequested: __root.closeMenu()
        }

    }

    Component {
        id: regionsView

        MapRegions {
            maps: __root.maps
            driving: __root.driving
            onBackRequested: menuStack.pop()
            onCloseRequested: __root.closeMenu()
            onEntriesMoved: __root.entriesMoved()
        }

    }

    Component {
        id: voicesView

        Voices {
            driving: __root.driving
            onBackRequested: menuStack.pop()
            onCloseRequested: __root.closeMenu()
            onEntriesMoved: __root.entriesMoved()
        }

    }

    ListModel {
        //        ListElement {
        //            name: "Height Profile"
        //            action: "heightProfile"
        //            imageUrl: ""
        //        }

        // What can be used while driving is at the top, so that nothing has to move then. See also updateVoice().
        id: menuModel

        ListElement {
            name: qsTr("Cancel Route")
            action: "cancelRoute"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-close-circle-outline.svg"
        }

        ListElement {
            name: qsTr("Show Route")
            action: "routeOverview"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Display Settings")
            action: "display"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-desktop.svg"
        }

        ListElement {
            name: qsTr("Voice")
            action: "voice"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-volume-high.svg"
        }

        ListElement {
            name: qsTr("Route Details")
            action: "routeDetails"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Map Rules")
            action: "mapRules"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-map.svg"
        }

        ListElement {
            name: qsTr("Maps")
            action: "regions"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-cloud-download.svg"
        }

        ListElement {
            name: qsTr("Settings")
            action: "settings"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-settings.svg"
        }

        ListElement {
            name: qsTr("Routes and Tracks")
            action: "tours"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-walk.svg"
        }

    }

    ListModel {
        id: mapRules

        ListElement {
            name: qsTr("Lock on Road")
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Map follows Vehicle")
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Plan with Waypoints")
            action: ""
            imageUrl: ""
        }

    }

    NavitLayoutsModel {
        id: layoutsModel

        navit: NavitController
    }

    NavitLayersModel {
        id: layersModel

        navit: NavitController
    }

    NavitVehicleProfilesModel {
        id: vehicleProfilesModel

        navit: NavitController
    }

    NavitVehiclesModel {
        id: vehiclesModel

        navit: NavitController
    }

    NavitMapsModel {
        id: mapsModel

        navit: NavitController
    }

    ListModel {
        // the voice stays the last one, it is removed if none can be chosen
        id: menuSettingsModel

        ListElement {
            name: qsTr("Maps in use")
            action: "maps"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Vehicle")
            action: "vehicleProfiles"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Position Source")
            action: "vehicles"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Alerts")
            action: "alerts"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-warning.svg"
        }

        ListElement {
            name: qsTr("Home and Work")
            action: "ownPlaces"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-home.svg"
        }

        ListElement {
            name: qsTr("Voice")
            action: "voices"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-volume-high.svg"
        }

    }

    ListModel {
        id: ownPlacesModel

        ListElement {
            name: qsTr("Choose home")
            action: "chooseHome"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-home.svg"
        }

        ListElement {
            name: qsTr("Choose work")
            action: "chooseWork"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-briefcase.svg"
        }

        ListElement {
            name: qsTr("Delete home")
            action: "deleteHome"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-trash.svg"
        }

        ListElement {
            name: qsTr("Delete work")
            action: "deleteWork"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-trash.svg"
        }

    }

    ListModel {
        id: detailsModel

        ListElement {
            name: qsTr("Automatic")
            action: "automaticDetails"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Less")
            action: "lessDetails"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("More")
            action: "moreDetails"
            imageUrl: ""
        }

    }

    ListModel {
        // and what this map can do, see updateDisplaySettings()
        id: menuDisplaySettingsModel

        ListElement {
            name: qsTr("Layout")
            action: "layouts"
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Fullscreen")
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: qsTr("Layers")
            action: "layers"
            imageUrl: ""
        }

    }

    Rectangle {
        id: rectangle

        color: Theme.surface
        radius: Theme.radius
        anchors.fill: parent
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
            id: contentWrapper

            clip: true
            anchors.rightMargin: parent.radius
            anchors.leftMargin: parent.radius
            anchors.bottomMargin: parent.radius
            anchors.topMargin: parent.radius
            anchors.fill: parent

            StackView {
                id: menuStack

                anchors.fill: parent
                initialItem: menuListView
            }

        }

    }

}
