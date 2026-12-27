import QtQuick

/**
 * The sign and the lanes of the next junction, below the instruction that they belong to
 *
 * The lanes come and go while the vehicle gets closer to a junction. They are the last thing here and always have their
 * place if the route has some, so that nothing else moves.
 */
Item {
    id: __root

    //* See NavigationState
    property alias sign: roadSign.sign
    property alias lanes: laneBar.lanes
    property alias lanesLeft: laneBar.before
    property alias lanesRight: laneBar.after
    property bool hasLanes: false
    property real maximumWidth: 1000
    property real maximumHeight: 1000
    //* On this side of its place
    property bool atLeft: false
    //* There isn't always enough space for it
    readonly property bool signShown: visible && roadSign.visible
    readonly property real laneSpace: hasLanes ? laneBar.height + Theme.spacing : 0
    readonly property real signSpace: roadSign.visible ? roadSign.height + Theme.spacing : 0

    width: maximumWidth
    height: signSpace + laneSpace

    RoadSign {
        id: roadSign

        x: __root.atLeft ? 0 : parent.width - width
        y: Theme.spacing
        maximumWidth: __root.maximumWidth
        maximumHeight: __root.maximumHeight - __root.laneSpace - Theme.spacing
    }

    LaneBar {
        id: laneBar

        visible: lanes.length > 0
        x: __root.atLeft ? 0 : parent.width - width
        y: __root.signSpace + Theme.spacing
        width: implicitWidth
        height: implicitHeight
        maximumWidth: __root.maximumWidth
    }

}
