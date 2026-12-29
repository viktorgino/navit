import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Menu {
    id: __root

    property alias setDestination: setDestination.visible
    property alias addStop: addStop.visible
    readonly property alias setPosition: setPosition.visible
    property alias addBookmark: addBookmark.visible
    property alias view: view.visible
    //* See DrivingState
    property bool reduced: false

    signal itemClicked(var action)

    //* It opens in the direction in which one reads
    function popupAt(item, position) {
        popup(item, Theme.mirrored ? position.x - width : position.x, position.y);
    }

    implicitWidth: Theme.textSize * 14
    // a tap beside it only closes it
    modal: true
    dim: false
    // The driver doesn't have to close it. It would also be at the wrong place, the drawer has another size then.
    onReducedChanged: close()
    // The keys can't be used now. They don't come back after it, or everything behind it would move twice.
    onAboutToShow: {
        if (OnScreenKeyboard.shown)
            OnScreenKeyboard.hide();

    }

    Entry {
        id: setDestination

        text: qsTr("Set as destination")
        onClicked: __root.itemClicked("setDestination")
    }

    Entry {
        id: addStop

        text: qsTr("Add a stop")
        onClicked: __root.itemClicked("addStop")
    }

    Entry {
        id: setPosition

        visible: NavitController.developer
        text: qsTr("Set as position")
        onClicked: __root.itemClicked("setPosition")
    }

    Entry {
        id: addBookmark

        text: qsTr("Add as bookmark")
        onClicked: __root.itemClicked("addBookmark")
    }

    Entry {
        id: view

        text: qsTr("View on Map")
        onClicked: __root.itemClicked("view")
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
        leftPadding: Theme.spacing * (Theme.mirrored ? 1 : 2)
        rightPadding: Theme.spacing * (Theme.mirrored ? 2 : 1)

        contentItem: PlainText {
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
