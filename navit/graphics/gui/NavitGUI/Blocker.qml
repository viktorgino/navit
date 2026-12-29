import QtQuick

//* Swallows the touches that aren't for what is behind it. It can't have the focus of the keys, see KeyNavigator.
MouseArea {
    //* It is only there for a moment, because something else is below the finger now
    property bool momentary: false

    anchors.fill: parent
    // a list that is at its end doesn't zoom the map
    onWheel: (wheel) => {
        wheel.accepted = !momentary;
    }
}
