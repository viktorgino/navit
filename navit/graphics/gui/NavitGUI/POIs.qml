import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    //* @param type name of the item type, empty for all points of interest
    signal poiClicked(string type, string name)

    QtObject {
        id: navitPOIs

        property var poiTypeList: [{
            "name": qsTr("Petrol Station"),
            "icon": "qrc:/NavitGUI/assets/osmic/transport/fuel-14.svg",
            "action": "poi_fuel"
        }, {
            "name": qsTr("Car Park"),
            "icon": "qrc:/NavitGUI/assets/osmic/transport/parking-car-14.svg",
            "action": "poi_car_parking"
        }, {
            "name": qsTr("Hotel"),
            "icon": "qrc:/NavitGUI/assets/osmic/accommodation/hotel-14.svg",
            "action": "poi_hotel"
        }, {
            "name": qsTr("Restaurant"),
            "icon": "qrc:/NavitGUI/assets/osmic/eat-drink/restaurant-14.svg",
            "action": "poi_restaurant"
        }, {
            "name": qsTr("Points of Interest"),
            "icon": "qrc:/NavitGUI/assets/ionicons/md-more.svg",
            "action": ""
        }]
    }

    RowLayout {
        id: pois

        anchors.fill: parent
        spacing: 0
        clip: true

        Repeater {
            model: navitPOIs.poiTypeList

            Item {
                Layout.fillHeight: true
                Layout.fillWidth: true

                ThemeButton {
                    anchors.centerIn: parent
                    width: Math.max(Theme.touchSize, Math.min(parent.width - Theme.spacing, parent.height))
                    height: width
                    icon: modelData.icon
                    onClicked: __root.poiClicked(modelData.action, modelData.name)
                }

            }

        }

    }

}
