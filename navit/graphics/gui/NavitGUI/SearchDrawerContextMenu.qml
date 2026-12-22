import QtQuick
import QtQuick.Controls.Basic

Menu {
    id: __root

    property alias setDestination: setDestination.visible
    property alias addStop: addStop.visible
    property alias setPosition: setPosition.visible
    property alias addBookmark: addBookmark.visible
    property alias pois: pois.visible
    property alias view: view.visible
    property alias showResults: showResults.visible

    signal itemClicked(var action)

    implicitWidth: Theme.textSize * 14

    Entry {
        id: setDestination

        text: "Set as destination"
        onClicked: __root.itemClicked("setDestination")
    }

    Entry {
        id: addStop

        text: "Add a stop"
        onClicked: __root.itemClicked("addStop")
    }

    Entry {
        id: setPosition

        text: "Set as position"
        onClicked: __root.itemClicked("setPosition")
    }

    Entry {
        id: addBookmark

        text: "Add as bookmark"
        onClicked: __root.itemClicked("addBookmark")
    }

    Entry {
        id: pois

        text: "POIs"
        onClicked: __root.itemClicked("pois")
    }

    Entry {
        id: view

        text: "View on Map"
        onClicked: __root.itemClicked("view")
    }

    Entry {
        id: showResults

        text: "Show results on Map"
        onClicked: __root.itemClicked("showResults")
    }

    background: Rectangle {
        color: Theme.surface
        border.color: Theme.border
        border.width: 1
    }

    component Entry: MenuItem {
        id: entry

        implicitHeight: Theme.touchSize
        // an entry that isn't visible would leave a gap
        height: visible ? implicitHeight : 0
        leftPadding: Theme.spacing * 2
        rightPadding: Theme.spacing

        contentItem: Text {
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: entry.text
            color: entry.enabled ? Theme.foreground : Theme.disabled
            font.pixelSize: Theme.textSize
        }

        background: Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            color: entry.highlighted || entry.down ? Theme.highlight : Theme.surface
        }

    }

}
