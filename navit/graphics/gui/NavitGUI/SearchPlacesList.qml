import NavitGUI
import QtQuick

//* The recent places or the favourites. A tap shows the route, everything else is in the menu.
GlanceList {
    id: __root

    //* Of all entries
    property url icon
    property alias canAddBookmark: menu.addBookmark
    //* Nothing else can be done with a place if the user looks for his home
    property bool hasMenus: true

    //* Something else is under the finger now
    signal menuClosed()

    // the other places have the distances from when they were shown the last time
    onModelChanged: {
        if (model)
            model.updateDistances();

    }

    // The vehicle moves. Every few seconds is enough, and it costs nothing as long as nobody sees it.
    Timer {
        interval: 5000
        repeat: true
        triggeredOnStart: true
        running: __root.visible
        onTriggered: __root.model.updateDistances()
    }

    Connections {
        // the entry of the menu may be another place now
        function onModelReset() {
            menu.close();
        }

        function onRowsRemoved() {
            menu.close();
        }

        target: __root.model
    }

    SearchDrawerContextMenu {
        id: menu

        property int entry: -1

        function openAt(row, x, y) {
            entry = row.index;
            popup(__root, __root.mapFromItem(row, x, y));
        }

        // it does nothing here
        view: false
        reduced: __root.reduced
        onAboutToHide: __root.menuClosed()
        onItemClicked: (action) => {
            switch (action) {
            case "addBookmark":
                __root.model.addAsBookmark(entry);
                break;
            case "setPosition":
                __root.model.setAsPosition(entry);
                break;
            case "addStop":
                __root.model.addStop(entry);
                break;
            case "setDestination":
                __root.model.setAsDestination(entry);
                break;
            }
        }

        SearchDrawerContextMenu.Entry {
            text: qsTr("Delete")
            onTriggered: __root.model.remove(menu.entry)
        }

    }

    delegate: PlaceRow {
        id: row

        width: ListView.view.width
        icon: __root.icon
        hasMenu: __root.hasMenus && !__root.reduced
        selected: menu.visible && menu.entry === index
        buttonIcon: hasMenu ? "assets/ionicons/md-more.svg" : ""
        onClicked: __root.model.setAsDestination(index)
        onMenuRequested: (position) => {
            menu.openAt(row, position.x, position.y);
        }
        // beside the button, so that a second tap doesn't choose something
        onButtonClicked: {
            const isFree = mapToItem(null, width + menu.width, 0).x <= Window.width;
            menu.openAt(row, isFree ? width : width - Theme.touchSize - menu.width, 0);
        }
    }

}
