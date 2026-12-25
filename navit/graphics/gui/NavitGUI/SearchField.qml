import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

/**
 * The field of the search, with the buttons beside it while it is open
 *
 * It only shows the text of a model, which changes it after edited(). There is one field for both searches, so that the
 * keyboard stays when one goes on in the other one.
 */
Item {
    id: __root

    required property DrivingState driving
    property string text
    //* It finds everything, and not only the next step of an address
    property bool oneField: false
    //* There are buttons to go back and to close the drawer
    property bool open: false
    //* What to type, if it isn't the usual thing
    property string hint: ""
    //* The driver sees why there is no field, unless there is a text that he can go on with later
    readonly property bool hasNotice: driving.reduced && !open

    //* Somebody wants to type
    signal opened()
    signal edited(string text)
    //* The best result is the right one
    signal accepted()
    signal backRequested()
    signal closeRequested()

    //* The keyboard isn't needed any more, and doesn't come back when the vehicle stops
    function release() {
        field.focus = false;
    }

    //* The key to go back does the same as the button. The steps never had one.
    function leave(event) {
        event.accepted = oneField && open;
        if (event.accepted)
            backRequested();

    }

    implicitHeight: Theme.touchSize
    clip: true

    ThemeButton {
        id: backButton

        width: height
        height: 0
        visible: height > 0
        anchors.verticalCenter: parent.verticalCenter
        icon: "assets/ionicons/md-arrow-back.svg"
        onClicked: __root.backRequested()
    }

    Rectangle {
        id: bar

        visible: !notice.visible
        height: parent.height
        color: Theme.surface
        border.color: Theme.border
        border.width: 1
        radius: height / 2
        anchors.left: backButton.right
        anchors.right: closeButton.left
        anchors.top: parent.top

        TextField {
            id: field

            // the text stays, and the keys come back with it
            enabled: !__root.driving.reduced
            anchors.right: clearButton.visible ? clearButton.left : searchIcon.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.leftMargin: parent.height / 4
            placeholderText: __root.hint !== "" ? __root.hint : __root.oneField ? qsTr("Address, place or postcode") : qsTr("Enter destination")
            color: enabled ? Theme.foreground : Theme.disabled
            placeholderTextColor: enabled ? Theme.secondary : Theme.disabled
            selectionColor: Theme.accent
            selectedTextColor: Theme.surface
            font.pixelSize: Theme.textSize
            // Each letter is searched, and no keyboard should learn where somebody lives. The steps have the keyboard
            // that they always had.
            inputMethodHints: __root.oneField ? Qt.ImhNoPredictiveText | Qt.ImhSensitiveData : Qt.ImhNone
            EnterKey.type: __root.oneField ? Qt.EnterKeySearch : Qt.EnterKeyDefault
            text: __root.text
            onPressed: __root.opened()
            onTextChanged: {
                if (text !== __root.text)
                    __root.edited(text);

            }
            onAccepted: __root.accepted()
            Keys.onEscapePressed: (event) => {
                return __root.leave(event);
            }
            Keys.onBackPressed: (event) => {
                return __root.leave(event);
            }

            background: Item {
            }

        }

        Icon {
            id: searchIcon

            width: height
            height: parent.height * 0.6
            anchors.verticalCenter: parent.verticalCenter
            anchors.rightMargin: height / 2
            anchors.right: parent.right
            visible: !clearButton.visible
            source: "assets/ionicons/md-search.svg"
            color: field.enabled ? Theme.foreground : Theme.disabled
        }

        MouseArea {
            id: clearButton

            objectName: "clearButton"
            width: height
            height: parent.height
            anchors.right: parent.right
            visible: __root.oneField && __root.text !== "" && field.enabled
            onClicked: {
                __root.edited("");
                field.forceActiveFocus();
            }

            Icon {
                anchors.centerIn: parent
                width: height
                height: parent.height * 0.4
                source: "assets/ionicons/md-close.svg"
                color: Theme.foreground
            }

        }

    }

    DrivingNotice {
        id: notice

        visible: __root.hasNotice
        anchors.fill: bar
        driving: __root.driving
        text: qsTr("Addresses and more when parked")
    }

    ThemeButton {
        id: closeButton

        width: height
        height: 0
        visible: height > 0
        anchors.verticalCenter: parent.verticalCenter
        anchors.right: parent.right
        icon: "assets/ionicons/md-close.svg"
        onClicked: __root.closeRequested()
    }

    states: State {
        name: "open"
        when: __root.open

        PropertyChanges {
            target: backButton
            height: Theme.touchSize
        }

        PropertyChanges {
            target: closeButton
            height: Theme.touchSize
        }

        PropertyChanges {
            target: bar
            anchors.rightMargin: Theme.spacing
            anchors.leftMargin: Theme.spacing
        }

    }

    transitions: Transition {
        NumberAnimation {
            properties: "height,anchors.rightMargin,anchors.leftMargin"
            easing.type: Easing.InOutQuad
        }

    }

}
