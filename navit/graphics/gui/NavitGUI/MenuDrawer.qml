import NavitGUI
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: __root

    signal closeMenu()
    signal routeOverview()
    signal cancelRoute()

    function close() {
        while (menuStack.depth > 1)menuStack.pop()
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

            Item {
                id: header

                height: parent.height * 0.15
                anchors.left: parent.left
                anchors.leftMargin: 0
                anchors.right: parent.right

                Image {
                    id: backButton

                    visible: menuListViewComponent.StackView.index
                    width: height
                    height: parent.height * 0.8
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    source: "qrc:/NavitGUI/assets/ionicons/md-arrow-back.svg"
                    mipmap: true

                    MouseArea {
                        anchors.fill: parent
                        onClicked: menuStack.pop()
                    }

                }

                Text {
                    text: qsTr(menuListViewComponent.menuName)
                    anchors.leftMargin: backButton.width / 2
                    anchors.left: backButton.right
                    anchors.rightMargin: closeButton.width / 2
                    anchors.right: closeButton.left
                    anchors.verticalCenter: parent.verticalCenter
                    font.pixelSize: Theme.textSize
                }

                Image {
                    id: closeButton

                    width: height
                    height: parent.height * 0.8
                    anchors.right: parent.right
                    source: "qrc:/NavitGUI/assets/ionicons/md-close.svg"
                    anchors.verticalCenter: parent.verticalCenter
                    mipmap: true

                    MouseArea {
                        anchors.fill: parent
                        onClicked: __root.closeMenu()
                    }

                }

            }

            ListView {
                id: listView

                anchors.topMargin: 1
                anchors.top: header.bottom
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                model: menuModel

                delegate: Item {
                    id: item1

                    width: listView.width
                    height: Theme.rowHeight

                    Text {
                        y: 0
                        color: Theme.foreground
                        text: name
                        font.pixelSize: Theme.textSize
                        anchors.leftMargin: itemImage.width / 2
                        anchors.left: itemImage.right
                        font.bold: true
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    Image {
                        id: itemImage

                        width: height
                        height: parent.height * 0.6
                        anchors.left: parent.left
                        anchors.leftMargin: 0
                        anchors.verticalCenter: parent.verticalCenter
                        source: imageUrl
                        mipmap: true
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

    ListModel {
        //        ListElement {
        //            name: "Height Profile"
        //            action: "heightProfile"
        //            imageUrl: ""
        //        }

        id: menuModel

        ListElement {
            name: "Cancel Route"
            action: "cancelRoute"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-close-circle-outline.svg"
        }

        ListElement {
            name: "Show Route"
            action: "routeOverview"
            imageUrl: ""
        }

        ListElement {
            name: "Route Details"
            action: "routeDetails"
            imageUrl: ""
        }

        ListElement {
            name: "Map Rules"
            action: "mapRules"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-map.svg"
        }

        ListElement {
            name: "Display Settings"
            action: "display"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-desktop.svg"
        }

        ListElement {
            name: "Settings"
            action: "settings"
            imageUrl: "qrc:/NavitGUI/assets/ionicons/md-settings.svg"
        }

    }

    ListModel {
        id: mapRules

        ListElement {
            name: "Lock on Road"
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: "Map follows Vehicle"
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: "Plan with Waypoints"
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
            name: "Maps"
            action: "maps"
            imageUrl: ""
        }

        ListElement {
            name: "Vehicle"
            action: "vehicleProfiles"
            imageUrl: ""
        }

        ListElement {
            name: "Position Source"
            action: "vehicles"
            imageUrl: ""
        }

    }

    ListModel {
        id: menuDisplaySettingsModel

        ListElement {
            name: "Layout"
            action: "layouts"
            imageUrl: ""
        }

        ListElement {
            name: "Fullscreen"
            action: ""
            imageUrl: ""
        }

        ListElement {
            name: "Layers"
            action: "layers"
            imageUrl: ""
        }

    }

    Rectangle {
        id: rectangle

        color: Theme.surface
        radius: 20
        anchors.fill: parent
    }

    Rectangle {
        id: contentRect

        color: Theme.panel
        radius: 15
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
