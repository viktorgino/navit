import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: __root

    //* Where the instructions come from
    required property NavigationState route

    signal closeMenu()
    signal routeOverview()
    signal cancelRoute()

    function close() {
        while (menuStack.depth > 1)menuStack.pop()
    }

    function isAvailable(action) {
        switch (action) {
        case "":
            // there is nothing behind some entries yet
            return false;
        case "routeOverview":
            return route.status !== NavigationState.Idle;
        case "routeDetails":
            return route.distance !== "";
        default:
            return true;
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
        case "mapRules":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": mapRules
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
                "model": menuSettingsModel
            });
            break;
        case "layouts":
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
                "model": layersModel
            });
            break;
        case "vehicleProfiles":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": vehicleProfilesModel
            });
            break;
        case "vehicles":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": vehiclesModel
            });
            break;
        case "maps":
            menuStack.push(menuListView, {
                "menuName": name,
                "model": mapsModel
            });
            break;
        }
    }

    clip: true
    onCloseMenu: {
        close();
    }

    Component {
        id: menuListView

        Item {
            id: menuListViewComponent

            property alias model: listView.model
            property string menuName: ""

            PageHeader {
                id: header

                title: menuListViewComponent.menuName
                hasBack: menuListViewComponent.StackView.index > 0
            }

            ListView {
                id: listView

                clip: true
                anchors.topMargin: Theme.spacing
                anchors.top: header.bottom
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                model: menuModel

                delegate: Rectangle {
                    id: item1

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
                        source: imageUrl
                        color: item1.enabled ? Theme.foreground : Theme.disabled
                    }

                    Text {
                        text: name
                        color: item1.enabled ? Theme.foreground : Theme.disabled
                        font.pixelSize: Theme.textSize
                        font.bold: true
                        elide: Text.ElideRight
                        anchors.left: itemImage.right
                        anchors.leftMargin: Theme.spacing * 2
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.spacing
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    MouseArea {
                        id: mouseArea

                        anchors.fill: parent
                        onClicked: __root.menuItemClicked(name, action, listView.model, index)
                    }

                }

            }

        }

    }

    Component {
        id: routeDetailsView

        Item {
            id: routeDetails

            property var directions: []

            PageHeader {
                id: routeHeader

                title: qsTr("Route Details")
                hasBack: true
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
                model: routeDetails.directions

                delegate: Rectangle {
                    required property string modelData

                    width: directionsList.width
                    height: direction.height + Theme.spacing * 2
                    color: Theme.surface

                    Text {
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

        }

    }

    ListModel {
        //        ListElement {
        //            name: "Height Profile"
        //            action: "heightProfile"
        //            imageUrl: ""
        //        }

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
            name: qsTr("Display Settings")
            action: "display"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-desktop.svg"
        }

        ListElement {
            name: qsTr("Settings")
            action: "settings"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-settings.svg"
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
        id: menuSettingsModel

        ListElement {
            name: qsTr("Maps")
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

    }

    ListModel {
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

    component PageHeader: Item {
        property alias title: titleText.text
        property alias hasBack: backButton.visible

        height: Theme.touchSize
        anchors.left: parent.left
        anchors.right: parent.right

        ThemeButton {
            id: backButton

            anchors.left: parent.left
            icon: "assets/ionicons/md-arrow-back.svg"
            onClicked: menuStack.pop()
        }

        Text {
            id: titleText

            color: Theme.foreground
            font.pixelSize: Theme.largeTextSize
            elide: Text.ElideRight
            anchors.leftMargin: Theme.spacing * 2
            anchors.left: backButton.right
            anchors.rightMargin: Theme.spacing
            anchors.right: closeButton.left
            anchors.verticalCenter: parent.verticalCenter
        }

        ThemeButton {
            id: closeButton

            anchors.right: parent.right
            icon: "assets/ionicons/md-close.svg"
            onClicked: __root.closeMenu()
        }

    }

}
