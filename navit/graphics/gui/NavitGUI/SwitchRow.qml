import QtQuick
import QtQuick.Layouts

//* A line with a switch, all of it can be touched
Rectangle {
    id: __root

    required property string name
    required property bool active
    property bool last: false

    signal clicked()

    color: area.pressed ? Theme.highlight : Theme.surface

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        visible: !__root.last
        color: Theme.border
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spacing * 1.5
        anchors.rightMargin: Theme.spacing * 1.5
        spacing: Theme.spacing

        PlainText {
            Layout.fillWidth: true
            elide: Text.ElideRight
            text: __root.name
            color: Theme.foreground
            font.pixelSize: Theme.textSize
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: Theme.smallTextSize
        }

        Rectangle {
            Layout.preferredWidth: height * 1.8
            Layout.preferredHeight: Theme.touchSize * 0.45
            radius: height / 2
            color: __root.active ? Theme.accent : Theme.panel
            border.color: __root.active ? Theme.accent : Theme.secondary
            border.width: Math.max(1, Theme.focusWidth / 2)

            Rectangle {
                readonly property real margin: parent.height * 0.18

                x: __root.active !== Theme.mirrored ? parent.width - width - margin : margin
                anchors.verticalCenter: parent.verticalCenter
                height: parent.height - 2 * margin
                width: height
                radius: height / 2
                color: __root.active ? Theme.surface : Theme.secondary

                Behavior on x {
                    NumberAnimation {
                        duration: 100
                    }

                }

            }

        }

    }

    MouseArea {
        id: area

        anchors.fill: parent
        onClicked: __root.clicked()
    }

}
