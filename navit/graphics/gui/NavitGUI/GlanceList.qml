import NavitGUI
import QtQuick

/**
 * A list that fills its parent, and is short while the vehicle drives
 *
 * There are at most as many entries as can be read at a glance then, only complete ones, and it can't be scrolled. The
 * most useful ones have to be the first in the model.
 */
ListView {
    id: root

    //* See DrivingState
    property bool reduced: false
    //* Around the list
    property real margin: 0
    readonly property real space: parent ? parent.height - 2 * margin : 0
    //* How many entries there are while driving
    readonly property int shortCount: Math.max(1, Math.min(6, Math.floor(space / Theme.touchSize)))
    //* Some entries aren't shown because the vehicle is driving
    readonly property bool isCut: reduced && count > shortCount

    clip: true
    anchors.fill: parent
    anchors.margins: margin
    anchors.bottomMargin: margin + (reduced ? Math.max(0, space - shortCount * Theme.touchSize) : 0)
    interactive: !reduced
    // the keys of Navit would cover most of the entries, the lists themselves decide about the keyboard of the system
    onMovementStarted: {
        if (OnScreenKeyboard.shown)
            OnScreenKeyboard.hide();

    }
    onReducedChanged: {
        if (reduced)
            positionViewAtBeginning();

    }
}
