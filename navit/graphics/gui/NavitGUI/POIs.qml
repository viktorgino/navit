import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    signal poiClicked(var action)

    QtObject {
        id: navitPOIs

        property var poiTypeList: [{
            "name": "Petrol Station",
            "icon": "qrc:/NavitGUI/assets/osmic/transport/fuel-14.svg",
            "action": "poi_fuel"
        }, {
            "name": "Car Park",
            "icon": "qrc:/NavitGUI/assets/osmic/transport/parking-car-14.svg",
            "action": "poi_car_parking"
        }, {
            "name": "Hotel",
            "icon": "qrc:/NavitGUI/assets/osmic/accommodation/hotel-14.svg",
            "action": "poi_hotel"
        }, {
            "name": "Restaurant",
            "icon": "qrc:/NavitGUI/assets/osmic/eat-drink/restaurant-14.svg",
            "action": "poi_restaurant"
        }, {
            "name": "Others",
            "icon": "qrc:/NavitGUI/assets/ionicons/md-more.svg",
            "action": "others"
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
                    onClicked: __root.poiClicked(modelData.action)
                }

            }

        }

    }

}
