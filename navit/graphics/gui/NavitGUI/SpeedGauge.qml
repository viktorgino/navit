import QtQuick

Item {
    id: __root

    property int speed: 0
    //* There is only a dash otherwise
    property bool speedKnown: true
    property string speedUnit: "km/h"
    //* 0 or less if it isn't known, there is no sign then
    property int speedLimit: 0
    property bool tooFast: false
    //* The sign for the limit is so far outside of the upper right corner
    readonly property real overhang: width / 4

    implicitWidth: Theme.hugeTextSize * 2.3
    implicitHeight: implicitWidth
    states: [
        State {
            name: "too_fast"
            when: __root.tooFast

            PropertyChanges {
                target: speedText
                color: Theme.danger
            }

            PropertyChanges {
                target: rectangle1
                border.color: Theme.danger
            }

        }
    ]

    Rectangle {
        id: rectangle

        width: height
        color: Theme.surface
        radius: height / 2
        border.color: Theme.border
        border.width: 1
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter

        Column {
            anchors.centerIn: parent

            PlainText {
                id: speedText

                anchors.horizontalCenter: parent.horizontalCenter
                text: __root.speedKnown ? __root.speed : "–"
                color: Theme.foreground
                font.pixelSize: Theme.hugeTextSize
                lineHeight: 0.9
            }

            PlainText {
                anchors.horizontalCenter: parent.horizontalCenter
                text: __root.speedUnit
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize
            }

        }

        Rectangle {
            id: rectangle1

            width: height
            height: parent.height / 2
            color: Theme.surface
            radius: height / 2
            visible: __root.speedLimit > 0
            border.width: height * 0.1
            border.color: Theme.foreground
            anchors.topMargin: -__root.overhang
            anchors.rightMargin: -__root.overhang
            anchors.right: parent.right
            anchors.top: parent.top

            PlainText {
                anchors.centerIn: parent
                text: __root.speedLimit
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
            }

        }

    }

}
