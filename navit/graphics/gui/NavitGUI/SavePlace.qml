import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * Saves a place as home or work, in front of everything else
 *
 * It asks before another place is replaced, and tells when it is saved, or that it couldn't be saved.
 */
Item {
    id: __root

    required property SavedPlaces places
    required property DrivingState driving
    //* Of the buttons and the name of the street at the bottom of the map
    property real barHeight: 0
    //* The place that the user has to say yes to, null if there is no question
    property var waiting: null
    readonly property var texts: ({
        "home": {
            "replace": qsTr("Replace home, %1?"),
            "saved": qsTr("Home is saved"),
            "removed": qsTr("Home is deleted"),
            "failed": qsTr("Home couldn't be saved"),
            "notRemoved": qsTr("Home couldn't be deleted")
        },
        "work": {
            "replace": qsTr("Replace work, %1?"),
            "saved": qsTr("Work is saved"),
            "removed": qsTr("Work is deleted"),
            "failed": qsTr("Work couldn't be saved"),
            "notRemoved": qsTr("Work couldn't be deleted")
        }
    })

    //* The user has nothing more to choose, the place is written now
    signal accepted()

    //* @param kind "home" or "work"
    function save(kind, label, coordinate) {
        // the question only has the name of the old place, nobody would see that it is about another new one now
        if (waiting !== null)
            return ;

        const place = places[kind];
        waiting = {
            "kind": kind,
            "label": label,
            "coordinate": coordinate
        };
        if (!place.isSet || place.isAt(coordinate)) {
            accept();
            return ;
        }
        question.forceActiveFocus();
    }

    function accept() {
        const place = waiting;
        waiting = null;
        places[place.kind].set(place.label, place.coordinate);
        accepted();
    }

    function cancel() {
        waiting = null;
    }

    function tell(kind, what, isProblem) {
        message.text = texts[kind][what];
        message.warning = isProblem;
        message.show();
    }

    // The question comes or goes, or the place is saved and the page with it is closed. The second tap of a double tap
    // isn't for what is there now.
    onWaitingChanged: settling.restart()

    Connections {
        function onSaved() {
            __root.tell("home", "saved", false);
        }

        function onRemoved() {
            __root.tell("home", "removed", false);
        }

        function onFailed(removing) {
            __root.tell("home", removing ? "notRemoved" : "failed", true);
        }

        target: __root.places.home
    }

    Connections {
        function onSaved() {
            __root.tell("work", "saved", false);
        }

        function onRemoved() {
            __root.tell("work", "removed", false);
        }

        function onFailed(removing) {
            __root.tell("work", removing ? "notRemoved" : "failed", true);
        }

        target: __root.places.work
    }

    Connections {
        // the driver has something else to do
        function onReducedChanged() {
            __root.cancel();
        }

        target: __root.driving
    }

    MapHint {
        id: message

        objectName: "placeMessage"
        maximumWidth: parent.width * 0.9
        // a problem needs more time to be read
        interval: warning ? 8000 : 4000
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: parent.height * 0.05 + __root.barHeight + Theme.spacing
    }

    Rectangle {
        id: question

        objectName: "placeQuestion"
        anchors.fill: parent
        visible: __root.waiting !== null
        color: Theme.scrim
        Keys.onEscapePressed: __root.cancel()
        Keys.onBackPressed: __root.cancel()

        // Nothing gets to what is behind it. A tap beside the question is a no.
        MouseArea {
            anchors.fill: parent
            onClicked: __root.cancel()
            onWheel: {
            }
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.9, Theme.touchSize * 7)
            height: content.implicitHeight + Theme.spacing * 4
            color: Theme.panel
            radius: Theme.radius
            border.color: Theme.border
            border.width: 1

            MouseArea {
                anchors.fill: parent
            }

            ColumnLayout {
                id: content

                anchors.fill: parent
                anchors.margins: Theme.spacing * 2
                spacing: Theme.spacing * 2

                PlainText {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 5
                    elide: Text.ElideRight
                    text: __root.waiting ? __root.texts[__root.waiting.kind].replace.arg(__root.places[__root.waiting.kind].label) : ""
                    color: Theme.foreground
                    font.pixelSize: Theme.textSize
                    font.bold: true
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing

                    ThemeButton {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        text: qsTr("Cancel")
                        onClicked: __root.cancel()
                    }

                    ThemeButton {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        primary: true
                        text: qsTr("Replace")
                        onClicked: __root.accept()
                    }

                }

            }

        }

    }

    MouseArea {
        objectName: "questionSettling"
        anchors.fill: parent
        visible: settling.running
    }

    Timer {
        id: settling

        interval: 400
    }

}
