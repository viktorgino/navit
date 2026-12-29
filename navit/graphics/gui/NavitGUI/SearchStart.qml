import NavitGUI
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

/**
 * What there is before somebody types: home and work, kinds of places, the last destinations and the favourites
 *
 * Home and work are above the other buttons with their address. If there isn't enough space they are the first two of
 * the round ones. While the user looks for one of them this only has what helps him with that.
 */
Item {
    id: __root

    property int boxRadius: 10
    required property SearchController controller
    required property SavedPlaces places
    required property DrivingState driving
    //* "home" or "work" while the user looks for it
    property string choosing: ""
    //* The map can be used to choose a place
    property bool hasMap: true
    //* In the order of the buttons. A driver can't look for one that isn't there.
    readonly property var ownPlaces: choosing !== "" ? [] : ["home", "work"].filter((kind) => {
        return places[kind].isSet || !driving.reduced;
    })
    //* The list has to have at least four rows then
    readonly property bool isFull: height - Theme.touchSize * 3 - Theme.spacing * 4 >= Theme.touchSize * 4

    //* The user wants to tell where it is
    signal choiceRequested(string kind)
    signal removeRequested(string kind)
    //* An empty id is for all places
    signal categoryRequested(string id)
    //* The user wants to see all buttons
    signal categoriesRequested()
    signal positionRequested()
    signal mapRequested()
    //* The user wants to look for an address step by step
    signal stepsRequested()
    //* A menu has closed, something else is under the finger now
    signal menuClosed()

    function use(kind) {
        const place = places[kind];
        if (place.saving)
            return ;

        if (place.isSet)
            place.setAsDestination();
        else
            choiceRequested(kind);
    }

    function titleOf(kind) {
        if (places[kind].isSet)
            return kind === "home" ? qsTr("Home") : qsTr("Work");

        return kind === "home" ? qsTr("Set home") : qsTr("Set work");
    }

    function iconOf(kind) {
        return kind === "home" ? "assets/ionicons/md-home.svg" : "assets/ionicons/md-briefcase.svg";
    }

    Component.onCompleted: controller.categories.update()
    onVisibleChanged: {
        if (visible)
            controller.categories.update();

    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: false
            Layout.bottomMargin: Theme.spacing
            visible: __root.isFull && __root.ownPlaces.length > 0
            spacing: Theme.spacing

            Repeater {
                model: __root.ownPlaces

                PlaceRow {
                    id: tile

                    required property string modelData
                    readonly property OwnPlace place: __root.places[modelData]

                    objectName: modelData + "Tile"
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    radius: __root.boxRadius
                    name: __root.titleOf(modelData)
                    fitsName: true
                    detail: place.saving ? qsTr("Saving...") : place.label
                    distance: ""
                    icon: __root.iconOf(modelData)
                    hasMenu: place.isSet && !place.saving && !__root.driving.reduced
                    selected: menu.visible && menu.kind === modelData
                    onClicked: __root.use(modelData)
                    onMenuRequested: (position) => {
                        menu.openAt(tile, position.x, position.y);
                    }
                }

            }

        }

        RowLayout {
            id: buttons

            readonly property int cells: Math.floor((width + Theme.spacing) / (Theme.touchSize + Theme.spacing))
            //* The field itself opens the steps if there is no other search, and a driver can't type the next step. On a
            //* small screen the categories are more useful, the steps are also below the results.
            readonly property bool hasSteps: __root.controller.results.available && !__root.driving.reduced && cells - own.length >= 4
            //* The last ones open a page with all of them, and the search step by step
            readonly property int space: cells - (hasSteps ? 2 : 1)
            readonly property var own: __root.isFull ? [] : __root.ownPlaces
            readonly property var categories: __root.controller.categories.list

            Layout.fillWidth: true
            // a layout takes all the space otherwise
            Layout.fillHeight: false
            Layout.preferredHeight: Theme.touchSize
            Layout.bottomMargin: Theme.spacing
            visible: __root.choosing === ""
            spacing: 0

            Repeater {
                model: buttons.own

                Cell {
                    id: ownCell

                    required property string modelData
                    readonly property OwnPlace place: __root.places[modelData]

                    ThemeButton {
                        id: ownButton

                        objectName: ownCell.modelData + "Button"
                        anchors.centerIn: parent
                        icon: __root.iconOf(ownCell.modelData)
                        enabled: !ownCell.place.saving
                        hasMenu: ownCell.place.isSet && !__root.driving.reduced
                        onClicked: __root.use(ownCell.modelData)
                        onMenuRequested: (position) => {
                            menu.openAt(ownCell, ownButton.x + position.x, ownButton.y + position.y);
                        }

                        // it does something else as long as there is no place
                        Icon {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            visible: !ownCell.place.isSet
                            width: parent.width * 0.35
                            height: width
                            source: "assets/ionicons/md-add-circle.svg"
                            color: Theme.accent
                        }

                    }

                }

            }

            Repeater {
                // a number, so that the same buttons get the colours of the night
                model: Math.min(6, buttons.categories.length, Math.max(0, buttons.space - buttons.own.length))

                Cell {
                    id: categoryCell

                    required property int index

                    ThemeButton {
                        anchors.centerIn: parent
                        // there may be fewer of them now
                        icon: categoryCell.index < buttons.categories.length ? buttons.categories[categoryCell.index].icon : ""
                        onClicked: __root.categoryRequested(buttons.categories[categoryCell.index].id)
                    }

                }

            }

            Cell {
                visible: buttons.categories.length > 0

                ThemeButton {
                    objectName: "allCategories"
                    anchors.centerIn: parent
                    icon: "assets/ionicons/md-more.svg"
                    onClicked: __root.categoriesRequested()
                }

            }

            Cell {
                visible: buttons.hasSteps

                ThemeButton {
                    objectName: "searchSteps"
                    anchors.centerIn: parent
                    icon: "assets/ionicons/md-list.svg"
                    onClicked: __root.stepsRequested()
                }

            }

        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: false
            Layout.bottomMargin: Theme.spacing
            visible: __root.choosing !== ""
            spacing: Theme.spacing

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: qsTr("My position")
                onClicked: __root.positionRequested()
            }

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                visible: __root.hasMap
                text: qsTr("Choose on the map")
                onClicked: __root.mapRequested()
            }

        }

        TabBar {
            id: tabBar

            Layout.fillWidth: true
            Layout.preferredHeight: Theme.touchSize
            // above the keys of a small screen a place is more useful, they come back without the keys
            visible: !OnScreenKeyboard.shown || __root.height >= Theme.touchSize * 3.5

            Tab {
                text: qsTr("Recent")
            }

            Tab {
                text: qsTr("Favourites")
            }

            background: Item {
            }

        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            Rectangle {
                color: Theme.surface
                radius: __root.boxRadius
                anchors.fill: parent

                Rectangle {
                    x: (tabBar.currentIndex === 1) !== Theme.mirrored ? width : 0
                    width: parent.width / 2
                    color: Theme.surface
                    anchors.bottomMargin: parent.radius
                    anchors.bottom: parent.bottom
                    anchors.top: parent.top
                }

            }

            SearchPlacesList {
                readonly property bool showsFavourites: tabBar.currentIndex === 1

                margin: Theme.spacing
                model: showsFavourites ? __root.controller.favourites : __root.controller.recents
                icon: showsFavourites ? "assets/ionicons/md-bookmark.svg" : "assets/ionicons/md-time.svg"
                canAddBookmark: !showsFavourites
                hasMenus: __root.choosing === ""
                reduced: __root.driving.reduced
                onMenuClosed: __root.menuClosed()
            }

        }

    }

    SearchDrawerContextMenu {
        id: menu

        property string kind: "home"
        readonly property OwnPlace place: __root.places[kind]

        function openAt(item, x, y) {
            kind = item.modelData;
            popupAt(__root, __root.mapFromItem(item, x, y));
        }

        addBookmark: false
        view: false
        reduced: __root.driving.reduced
        onAboutToHide: __root.menuClosed()
        onItemClicked: (action) => {
            switch (action) {
            case "setPosition":
                place.setAsPosition();
                break;
            case "addStop":
                place.addStop();
                break;
            case "setDestination":
                place.setAsDestination();
                break;
            }
        }

        SearchDrawerContextMenu.Entry {
            text: menu.kind === "home" ? qsTr("Change home") : qsTr("Change work")
            onTriggered: __root.choiceRequested(menu.kind)
        }

        SearchDrawerContextMenu.Entry {
            text: qsTr("Delete")
            onTriggered: __root.removeRequested(menu.kind)
        }

    }

    component Cell: Item {
        Layout.fillHeight: true
        Layout.fillWidth: true
    }

    component Tab: TabButton {
        id: tab

        anchors.top: parent.top
        anchors.bottom: parent.bottom

        contentItem: PlainText {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: tab.text
            color: tab.checked ? Theme.accent : Theme.foreground
            font.pixelSize: Theme.textSize
            font.bold: tab.checked
        }

        // the lower corners are behind the list
        background: Rectangle {
            color: tab.checked ? Theme.surface : Theme.panel
            radius: __root.boxRadius
            anchors.left: parent.left
            anchors.right: parent.right
            height: parent.height + radius
        }

    }

}
