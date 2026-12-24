import QtQuick

//* The time that a route needs, RouteTimes finds a place for it on the map
Rectangle {
    id: root

    //* Map coordinates on a part that only this route uses, the best one first
    property var places: []
    property alias text: label.text
    property bool current: false
    //* There is a place where it can be seen
    property bool placed: false
    //* Index of the one that is used, it stays there as long as possible
    property int used: 0

    function bounded(value, minimum, size, available) {
        return Math.max(minimum, Math.min(minimum + available - size, value - size / 2));
    }

    /**
     * Go to the first place that can be seen and is free
     *
     * @param area the part of the map that nothing covers
     * @param others labels that are at their places already
     * @param space to the other ones
     */
    function findPlace(map, area, others, space) {
        for (let i = -1; i < places.length; i++) {
            const index = i < 0 ? used : i;
            const position = index < places.length ? map.positionOf(places[index]) : undefined;
            if (!position || position.x < area.left || position.x > area.right || position.y < area.top || position.y > area.bottom)
                continue;

            const left = bounded(position.x, area.x, width, area.width);
            const top = bounded(position.y, area.y, height, area.height);
            if (others.some((other) => {
                return left < other.x + other.width + space && other.x < left + width + space && top < other.y + other.height + space && other.y < top + height + space;
            }))
                continue;

            used = index;
            x = left;
            y = top;
            placed = true;
            return ;
        }
        placed = false;
    }

    width: label.implicitWidth + Theme.spacing * 2
    height: label.implicitHeight + Theme.spacing
    radius: height / 2
    visible: placed
    color: current ? Theme.accent : Theme.surface
    border.color: Theme.border
    border.width: 1

    PlainText {
        id: label

        anchors.centerIn: parent
        color: root.current ? Theme.surface : Theme.foreground
        font.pixelSize: Theme.textSize
        font.bold: root.current
    }

}
