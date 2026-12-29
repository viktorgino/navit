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

    // the ones of a file are below its name
    section.property: "folder"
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
        //* The entry came with others from a file
        property string folder: ""

        function openAt(row, x, y) {
            entry = row.index;
            folder = row.folder;
            popupAt(__root, __root.mapFromItem(row, x, y));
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

        SearchDrawerContextMenu.Entry {
            visible: menu.folder !== ""
            text: qsTr("Delete all of \"%1\"").arg(Theme.isolated(menu.folder))
            onTriggered: __root.model.removeFolder(menu.entry)
        }

    }

    section.delegate: PlainText {
        required property string section

        objectName: "placeFolder"
        width: __root.width
        // the ones without a folder come first
        height: section === "" ? 0 : implicitHeight
        visible: section !== ""
        topPadding: Theme.spacing
        bottomPadding: Theme.spacing / 2
        leftPadding: Theme.mirrored ? 0 : Theme.spacing
        rightPadding: Theme.mirrored ? Theme.spacing : 0
        elide: Text.ElideRight
        text: section
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
        font.bold: true
    }

    delegate: PlaceRow {
        id: row

        required property string folder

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
            const end = mapToItem(null, Theme.placed(width + menu.width, 0, width), 0).x;
            const isFree = end >= 0 && end <= Window.width;
            menu.openAt(row, Theme.placed(isFree ? width : width - Theme.touchSize - menu.width, 0, width), 0);
        }
    }

}
