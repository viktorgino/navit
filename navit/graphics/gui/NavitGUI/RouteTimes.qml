import NavitGUI
import QtQuick

/**
 * The time of each route, on the map on a part that only this route uses
 *
 * They never cover each other. If there isn't enough space for all of them, the route that is used has one. They don't
 * take the taps, because what can be touched is larger than what is visible and the parts of several ones may overlap:
 * the owner of the map has to ask rowAt().
 */
Item {
    id: root

    //* MapView2D, MapView3D or MapViewGpu, this item has to be at the same place
    property var map
    //* The part of the map that nothing covers, there is no label anywhere else
    property rect area
    //* null to show none
    property NavitAlternativesModel routes: null

    function labels() {
        const ret = [];
        for (let row = 0; row < repeater.count; row++) {
            const label = repeater.itemAt(row);
            if (label)
                ret.push(label);

        }
        return ret;
    }

    function update() {
        if (!map)
            return ;

        const all = labels();
        const placed = [];
        for (const current of [true, false]) {
            for (const label of all) {
                if (label.current !== current)
                    continue;

                label.findPlace(map, area, placed, Theme.spacing / 2);
                if (label.placed)
                    placed.push(label);

            }
        }
    }

    //* The route with the label that is closest to a finger, or -1 if there is none
    function rowAt(position) {
        let row = -1;
        let best = Infinity;
        for (const label of labels()) {
            const x = Math.abs(position.x - label.x - label.width / 2);
            const y = Math.abs(position.y - label.y - label.height / 2);
            if (!label.placed || x > Math.max(label.width, Theme.touchSize) / 2 || y > Math.max(label.height, Theme.touchSize) / 2)
                continue;

            const distance = Math.hypot(Math.max(0, x - label.width / 2), Math.max(0, y - label.height / 2));
            if (distance < best) {
                best = distance;
                row = label.index;
            }
        }
        return row;
    }

    onMapChanged: Qt.callLater(update)
    onAreaChanged: Qt.callLater(update)

    Connections {
        function onViewChanged() {
            root.update();
        }

        target: root.map
    }

    Repeater {
        id: repeater

        model: root.routes
        onItemAdded: Qt.callLater(root.update)
        onItemRemoved: Qt.callLater(root.update)

        delegate: RouteLabel {
            required property int index
            required property var model

            places: model.places
            text: model.time
            current: model.current
            onPlacesChanged: Qt.callLater(root.update)
            onWidthChanged: Qt.callLater(root.update)
            onCurrentChanged: Qt.callLater(root.update)
        }

    }

}
