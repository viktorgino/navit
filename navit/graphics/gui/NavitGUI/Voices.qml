import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

/**
 * The page with the voices: who speaks, and what can be loaded. See NavitVoicesModel for its rows.
 *
 * It can be left while a voice is loaded, that goes on. Nothing of it can be used while driving.
 */
Item {
    id: __root

    required property DrivingState driving
    //* What the user wants to do, if something is lost then or if he has to trust somebody. He is asked before.
    property string pendingAction: ""
    property var confirmation: ({
    })

    signal backRequested()
    signal closeRequested()
    //* Something else may be at the place where a finger is about to touch the page, also after its first tap
    signal entriesMoved()

    function run(action, id) {
        // "Download" becomes "Pause" at the same place
        entriesMoved();
        pendingAction = action;
        confirmation = voices.confirmation(action, id);
        if (confirmation.title === undefined)
            voices.run(action, id);

    }

    NavitVoicesModel {
        id: voices

        navit: NavitController
        onEntriesMoved: __root.entriesMoved()
    }

    Connections {
        function onReducedChanged() {
            // the driver has something else to do
            __root.confirmation = {
            };
        }

        target: __root.driving
    }

    PageHeader {
        id: header

        anchors.left: parent.left
        anchors.right: parent.right
        title: qsTr("Voice")
        onBackRequested: __root.backRequested()
        onCloseRequested: __root.closeRequested()
    }

    EntryList {
        id: list

        objectName: "voices"
        anchors.top: header.bottom
        anchors.topMargin: Theme.spacing
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        visible: !__root.driving.reduced
        model: voices
        onRunRequested: (action, region) => {
            __root.run(action, region);
        }
    }

    DrivingNotice {
        anchors.fill: list
        visible: __root.driving.reduced
        large: true
        driving: __root.driving
        text: qsTr("Available when parked")
    }

    // The way back stays free: somebody may want to ask the maker of the voices before he answers
    MapsQuestion {
        anchors.fill: list
        visible: active && !__root.driving.reduced
        question: voices.question
        onLeaveRequested: __root.backRequested()
        onAnswered: (key, accepted) => {
            // the list is there again
            __root.entriesMoved();
            voices.answer(key, accepted);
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
                voices.run(__root.pendingAction, key);

        }
    }

}
