import NavitGUI
import QtQuick

Item {
    id: __root

    property alias timeLeft: timeLeft.text
    property alias distanceLeft: distanceLeft.text
    property alias arrivalTime: arrivingTime.text
    //* Space around the center that isn't used by the buttons
    readonly property real freeWidth: width - 2 * Math.max(leftButton.width, rightButton.width)
    //* Nobody knows them if there is no route. The buttons are like without a destination then.
    readonly property bool hasRest: timeLeft.text !== ""
    readonly property bool hasArrival: arrivingTime.text !== ""
    readonly property alias searchButton: leftMouseArea
    //* There is something new in the menu
    property bool menuMarked: false

    signal searchButtonClicked()
    signal menuButtonClicked()

    function setNavigationState() {
        __root.state = "navigationState";
    }

    function setNormalState() {
        __root.state = "";
    }

    states: [
        State {
            name: "navigationState"

            PropertyChanges {
                target: leftButton
                width: __root.hasRest ? Math.min(__root.width * 0.45, height + leftWrapper.implicitWidth + height / 2) : height
            }

            PropertyChanges {
                target: rightButton
                width: __root.hasArrival ? Math.min(__root.width * 0.45, height + rightWrapper.implicitWidth + height / 2) : height
            }

            PropertyChanges {
                target: rightDivider
                height: __root.height
                visible: __root.hasArrival
            }

            PropertyChanges {
                target: leftDivider
                height: __root.height
                visible: __root.hasRest
            }

            PropertyChanges {
                target: rightWrapper
                visible: __root.hasArrival
            }

            PropertyChanges {
                target: leftWrapper
                visible: __root.hasRest
            }

        },
        State {
            name: "destinationState"

            PropertyChanges {
                target: leftButton
                visible: false
            }

            PropertyChanges {
                target: rightButton
                visible: false
            }

        }
    ]

    Rectangle {
        id: leftButton

        width: height
        height: parent.height
        color: leftMouseArea.pressed ? Theme.highlight : Theme.surface
        radius: height / 2
        clip: true
        border.color: Theme.border
        border.width: 1
        anchors.left: parent.left

        Icon {
            anchors.left: parent.left
            anchors.leftMargin: (parent.height - width) / 2
            anchors.verticalCenter: parent.verticalCenter
            width: height
            height: parent.height * 0.5
            source: "assets/ionicons/md-search.svg"
            color: Theme.foreground
        }

        Rectangle {
            id: leftDivider

            anchors.left: parent.left
            anchors.leftMargin: parent.height
            width: 1
            height: 0
            color: Theme.border
            visible: false
            anchors.verticalCenter: parent.verticalCenter

            Behavior on height {
                NumberAnimation {
                    easing.type: Easing.InOutQuad
                }

            }

        }

        Item {
            id: leftWrapper

            visible: false
            implicitWidth: Math.max(timeLeft.implicitWidth, distanceLeft.implicitWidth) + 2 * Theme.spacing
            height: timeLeft.height + distanceLeft.height
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: leftDivider.right
            anchors.leftMargin: Theme.spacing
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing

            PlainText {
                id: timeLeft

                width: parent.width
                elide: Text.ElideRight
                color: Theme.foreground
                font.pixelSize: Theme.largeTextSize
                // a high screen has less space, and it can take more than a day
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
            }

            PlainText {
                id: distanceLeft

                width: parent.width
                anchors.top: timeLeft.bottom
                elide: Text.ElideRight
                color: Theme.foreground
                font.pixelSize: Theme.textSize
            }

        }

        MouseArea {
            id: leftMouseArea

            anchors.fill: parent
            onClicked: {
                __root.searchButtonClicked();
            }
        }

        Behavior on width {
            NumberAnimation {
                easing.type: Easing.InOutQuad
            }

        }

    }

    Rectangle {
        id: rightButton

        width: height
        height: parent.height
        color: rightMouseArea.pressed ? Theme.highlight : Theme.surface
        radius: height / 2
        clip: true
        border.color: Theme.border
        border.width: 1
        anchors.right: parent.right

        Item {
            id: rightWrapper

            visible: false
            implicitWidth: Math.max(arrivingTimeLabel.implicitWidth, arrivingTime.implicitWidth) + 2 * Theme.spacing
            height: arrivingTimeLabel.height + arrivingTime.height
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing
            anchors.right: rightDivider.left
            anchors.rightMargin: Theme.spacing

            PlainText {
                id: arrivingTimeLabel

                width: parent.width
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                text: qsTr("Arriving:")
                color: Theme.foreground
                font.pixelSize: Theme.textSize
            }

            PlainText {
                id: arrivingTime

                width: parent.width
                anchors.top: arrivingTimeLabel.bottom
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                color: Theme.foreground
                font.pixelSize: Theme.largeTextSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.textSize
            }

        }

        Rectangle {
            id: rightDivider

            width: 1
            height: 0
            color: Theme.border
            visible: false
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: parent.height

            Behavior on height {
                NumberAnimation {
                    easing.type: Easing.InOutQuad
                }

            }

        }

        Icon {
            anchors.right: parent.right
            anchors.rightMargin: (parent.height - width) / 2
            anchors.verticalCenter: parent.verticalCenter
            width: height
            height: parent.height * 0.5
            source: "assets/ionicons/md-menu.svg"
            color: Theme.foreground

            Rectangle {
                objectName: "menuMark"
                anchors.horizontalCenter: parent.right
                anchors.verticalCenter: parent.top
                width: Math.round(parent.width * 0.4)
                height: width
                visible: __root.menuMarked
                radius: width / 2
                color: Theme.accent
                border.color: Theme.surface
                border.width: Math.max(1, Math.round(width * 0.12))
            }

        }

        MouseArea {
            id: rightMouseArea

            anchors.fill: parent
            onClicked: {
                __root.menuButtonClicked();
            }
        }

        Behavior on width {
            NumberAnimation {
                easing.type: Easing.InOutQuad
            }

        }

    }

}
