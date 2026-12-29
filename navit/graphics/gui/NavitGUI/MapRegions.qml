import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

/**
 * The page with the maps: what is installed, and what can be loaded. See NavitRegionsModel for its rows.
 *
 * It can be left while a map is loaded, that goes on. Nothing of it can be used while driving.
 */
Item {
    id: __root

    required property MapsController maps
    required property DrivingState driving
    property bool searching: false
    //* What the user wants to do with a map, if something is lost then. He is asked before.
    property string pendingAction: ""
    property var confirmation: ({
    })

    signal backRequested()
    signal closeRequested()
    //* Something else may be at the place where a finger is about to touch the page, also after its first tap
    signal entriesMoved()

    function startSearch() {
        searching = true;
        field.start();
    }

    function endSearch() {
        field.release();
        searching = false;
        regions.search = "";
    }

    function run(action, region) {
        // "Update" becomes "Pause" at the same place
        entriesMoved();
        pendingAction = action;
        confirmation = maps.confirmation(action, region);
        if (confirmation.title === undefined)
            maps.run(action, region);

    }

    onSearchingChanged: list.positionViewAtBeginning()
    Component.onCompleted: maps.seen()
    StackView.onDeactivating: maps.seen()

    NavitRegionsModel {
        id: regions

        maps: __root.maps
        onEntriesMoved: __root.entriesMoved()
    }

    Connections {
        function onReducedChanged() {
            // the driver has something else to do
            __root.endSearch();
            __root.confirmation = {
            };
        }

        target: __root.driving
    }

    PageHeader {
        id: header

        anchors.left: parent.left
        anchors.right: parent.right
        visible: !__root.searching
        title: qsTr("Maps")
        onBackRequested: __root.backRequested()
        onCloseRequested: __root.closeRequested()
    }

    SearchField {
        id: field

        anchors.left: parent.left
        anchors.right: parent.right
        visible: __root.searching
        driving: __root.driving
        open: true
        oneField: true
        hint: qsTr("Name of a region")
        text: regions.search
        onEdited: (text) => {
            regions.search = text;
        }
        onAccepted: OnScreenKeyboard.hide()
        onBackRequested: __root.endSearch()
        onCloseRequested: __root.closeRequested()
    }

    EntryList {
        id: list

        objectName: "mapRegions"
        anchors.top: header.bottom
        anchors.topMargin: Theme.spacing
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: !__root.driving.reduced
        model: regions
        searchRow: regions.searchRow
        onRunRequested: (action, region) => {
            __root.run(action, region);
        }
        onSearchRequested: __root.startSearch()
    }

    DrivingNotice {
        anchors.fill: list
        visible: __root.driving.reduced
        large: true
        driving: __root.driving
        text: qsTr("Available when parked")
    }

    // The way back stays free: somebody may want to ask the maker of the maps before he answers
    MapsQuestion {
        anchors.fill: list
        visible: active && !__root.driving.reduced
        question: __root.maps.question
        onLeaveRequested: __root.backRequested()
        onAnswered: (key, accepted) => {
            // the list is there again
            __root.entriesMoved();
            __root.maps.answer(key, accepted);
        }
    }

    MapsQuestion {
        objectName: "confirmation"
        anchors.fill: list
        visible: active && !__root.driving.reduced
        question: __root.confirmation
        onLeaveRequested: answered("", false)
        onAnswered: (key, accepted) => {
            __root.entriesMoved();
            __root.confirmation = {
            };
            if (accepted)
                __root.maps.run(__root.pendingAction, key);

        }
    }

}
