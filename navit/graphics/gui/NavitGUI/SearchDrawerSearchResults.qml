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
    //* Which maps can't be searched. The entries are right without them, so it is below the list.
    property string failedText
    //* There is an arrow in each row that shows the route at once. A driver doesn't need it, a tap does the same.
    property bool hasRoutes: false
    //* A place can be shown on the map, see viewRequested()
    property bool canView: true
    //* There is a switch for the places that are open now. It is of no use if nobody knows that of any place.
    property bool hasOpenOnly: false
    property bool openOnly: false
    //* The switch is for the places that never close
    property bool alwaysOpen: false
    //* There is a route, and the list can be the one of the places along it
    property bool canBeAlong: false
    //* It is that list. A tap on the button of a row makes a stop of the place then, and routeRequested() is for that.
    property bool along: false

    signal openOnlyRequested(bool openOnly)
    signal alongRequested(bool along)
    signal itemClicked(var index)
    signal routeRequested(var index)
    //* The user wants to see it on the map, with the right button of the mouse
    signal viewRequested(var index)

    clip: true

    // Also for a driver: it is one large button, and he needs nothing as often as this
    SwitchRow {
        id: alongSwitch

        objectName: "alongRoute"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.touchSize
        visible: __root.canBeAlong
        radius: __root.boxRadius
        last: true
        name: qsTr("Along the route")
        active: __root.along
        onClicked: __root.alongRequested(!__root.along)
    }

    SwitchRow {
        id: openSwitch

        objectName: "openOnly"
        anchors.top: alongSwitch.visible ? alongSwitch.bottom : parent.top
        anchors.topMargin: alongSwitch.visible ? Theme.spacing : 0
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.touchSize
        // a driver has no time for it, but he has to see why something is missing
        visible: __root.hasOpenOnly && !__root.along && (!__root.reduced || __root.openOnly)
        radius: __root.boxRadius
        last: true
        name: __root.alwaysOpen ? qsTr("Open 24 hours") : qsTr("Open now")
        active: __root.openOnly
        onClicked: __root.openOnlyRequested(!__root.openOnly)
    }

    Item {
        anchors.top: openSwitch.visible ? openSwitch.bottom : alongSwitch.visible ? alongSwitch.bottom : parent.top
        anchors.topMargin: openSwitch.visible || alongSwitch.visible ? Theme.spacing : 0
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: failedLine.visible ? failedLine.top : parent.bottom
        anchors.bottomMargin: failedLine.visible ? failedLine.anchors.margins : 0

        Rectangle {
            color: Theme.surface
            anchors.fill: parent
            radius: __root.boxRadius
        }

        GlanceList {
            id: listView

            // see SearchResults
            margin: __root.boxRadius > 0 ? Theme.spacing : 0

            delegate: PlaceRow {
                id: row

                required property var model

                width: ListView.view.width
                // the parts of an address don't have it
                opening: model.opening ?? ""
                openingTone: model.openingTone ?? ""
                isStop: __root.along
                detour: model.detour ?? ""
                hasButton: model.reachable ?? true
                // a driver can only add it as a stop, and a tap that does nothing would make him look again
                enabled: hasButton || !listView.reduced
                hasMenu: __root.canView && !listView.reduced
                buttonIcon: __root.hasRoutes && !listView.reduced ? (__root.along ? "assets/ionicons/md-add.svg" : "assets/ionicons/md-arrow-forward.svg") : ""
                // nothing tells the user about it, and a slow tap is still a tap
                menuOnHold: false
                onClicked: __root.itemClicked(index)
                onMenuRequested: __root.viewRequested(index)
                onButtonClicked: __root.routeRequested(index)
            }

        }

    }

    // It stays when the list is moved
    PlainText {
        id: failedLine

        objectName: "failedText"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacing / 2
        anchors.leftMargin: Theme.spacing
        visible: text !== "" && listView.count > 0
        maximumLineCount: 2
        wrapMode: Text.Wrap
        elide: Text.ElideRight
        text: __root.failedText
        color: Theme.foreground
        font.pixelSize: Theme.textSize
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
