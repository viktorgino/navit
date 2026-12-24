import QtQuick

// The state of the map, some of it can be changed with a click. Only for developers, see "developer" in navit.json.
Column {
    id: __root

    //* NavitMap or one of the others
    required property var map

    PlainText {
        text: "Zoom Level : " + (__root.map ? __root.map.zoomLevel : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize
    }

    PlainText {
        text: "Pitch : " + (__root.map ? __root.map.pitch : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize
    }

    PlainText {
        text: "Orientation : " + (__root.map ? __root.map.orientation : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize

        MouseArea {
            anchors.fill: parent
            onClicked: __root.map.orientation = __root.map.orientation === -1 ? 0 : -1
        }

    }

    PlainText {
        text: "Follow Vehicle : " + (__root.map ? __root.map.followVehicle : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize

        MouseArea {
            anchors.fill: parent
            onClicked: __root.map.followVehicle = !__root.map.followVehicle
        }

    }

    PlainText {
        text: "Tracking : " + (__root.map ? __root.map.tracking : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize

        MouseArea {
            anchors.fill: parent
            onClicked: __root.map.tracking = !__root.map.tracking
        }

    }

    PlainText {
        text: "Auto Zoom : " + (__root.map ? __root.map.autoZoom : "")
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize

        MouseArea {
            anchors.fill: parent
            onClicked: __root.map.autoZoom = !__root.map.autoZoom
        }

    }

}
