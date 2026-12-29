import NavitGUI
import QtQuick

//* Large buttons for all kinds of places that the maps have, with their names. The last one is for places of any kind.
Item {
    id: __root

    required property SearchController controller
    required property DrivingState driving
    //* Two columns fit beside the map
    readonly property int columns: Math.max(1, Math.floor(width / (Theme.touchSize * 2.5)))
    readonly property int count: controller.categories.list.length + 1
    readonly property int shortCount: Math.floor((height + Theme.spacing) / (Theme.touchSize + Theme.spacing)) * columns
    //* A driver can't scroll. He keeps the last button, and what is missing before it is less useful than the others.
    readonly property bool isCut: driving.reduced && count > shortCount

    //* An empty id is for all places
    signal categoryRequested(string id)

    GridView {
        id: grid

        // the space between the buttons is behind and below them
        x: Theme.placed(0, width, parent.width)
        width: parent.width + Theme.spacing
        height: parent.height
        clip: true
        interactive: !__root.driving.reduced
        cellWidth: Math.floor(width / __root.columns)
        cellHeight: Theme.touchSize + Theme.spacing
        // a number, so that the list stays where it is when the colours change
        model: __root.isCut ? Math.max(1, __root.shortCount) : __root.count

        delegate: Item {
            id: cell

            required property int index
            readonly property var category: (index < grid.count - 1 && __root.controller.categories.list[index]) || {
                "id": "",
                "name": qsTr("Points of Interest"),
                "icon": "assets/ionicons/md-more.svg"
            }

            width: grid.cellWidth
            height: grid.cellHeight

            PlaceRow {
                index: -1
                anchors.left: parent.left
                width: parent.width - Theme.spacing
                radius: Theme.radius / 2
                name: cell.category.name
                fitsName: true
                detail: ""
                distance: ""
                icon: cell.category.icon
                onClicked: __root.categoryRequested(cell.category.id)
            }

        }

    }

}
