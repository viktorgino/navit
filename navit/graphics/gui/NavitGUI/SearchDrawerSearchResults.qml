import QtQuick

Item {
    id: __root

    property alias results: listView.model
    property int boxRadius: 10
    property alias reduced: listView.reduced
    readonly property alias isCut: listView.isCut
    readonly property alias count: listView.count
    //* Shown instead of an empty list
    property string emptyText

    signal itemClicked(var index)
    //* The user wants to see it on the map, with the right button of the mouse
    signal viewRequested(var index)

    clip: true

    Rectangle {
        color: Theme.surface
        anchors.fill: parent
        radius: __root.boxRadius
    }

    GlanceList {
        id: listView

        margin: Theme.spacing

        delegate: PlaceRow {
            width: ListView.view.width
            iconColor: "transparent"
            hasMenu: !listView.reduced
            // nothing tells the user about it, and a slow tap is still a tap
            menuOnHold: false
            onClicked: __root.itemClicked(index)
            onMenuRequested: __root.viewRequested(index)
        }

    }

    PlainText {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.spacing * 2
        anchors.verticalCenter: parent.verticalCenter
        visible: listView.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: __root.emptyText
        color: Theme.foreground
        font.pixelSize: Theme.largeTextSize
    }

}
