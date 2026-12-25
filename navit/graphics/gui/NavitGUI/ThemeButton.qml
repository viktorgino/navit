import NavitGUI
import QtQuick

//* A round button with an icon or a text, large enough to be touched
Rectangle {
    id: root

    property alias icon: image.source
    property alias text: label.text
    property alias textSize: label.font.pixelSize
    //* What most people want to do here
    property bool primary: false
    //* A long press and the right button of the mouse do something else than a tap
    property bool hasMenu: false
    readonly property bool highlighted: primary && enabled && !mouseArea.pressed

    signal clicked()
    signal menuRequested(point position)

    implicitWidth: Theme.touchSize
    implicitHeight: Theme.touchSize
    radius: Math.min(width, height) / 2
    color: mouseArea.pressed ? Theme.highlight : (highlighted ? Theme.positiveButton : Theme.surface)
    border.color: Theme.border
    border.width: 1

    Icon {
        id: image

        anchors.centerIn: parent
        width: Math.min(parent.width, parent.height) * 0.6
        height: width
        color: Theme.foreground
    }

    PlainText {
        id: label

        anchors.fill: parent
        anchors.margins: Theme.spacing / 2
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: root.highlighted ? Theme.buttonText : (root.enabled ? Theme.foreground : Theme.disabled)
        font.pixelSize: Theme.textSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Theme.smallTextSize
    }

    MouseArea {
        id: mouseArea

        anchors.fill: parent
        acceptedButtons: root.hasMenu ? Qt.LeftButton | Qt.RightButton : Qt.LeftButton
        onClicked: (mouse) => {
            if (mouse.button === Qt.RightButton)
                root.menuRequested(Qt.point(mouse.x, mouse.y));
            else
                root.clicked();
        }
        onPressAndHold: (mouse) => {
            // it is still a tap otherwise
            mouse.accepted = root.hasMenu;
            if (root.hasMenu)
                root.menuRequested(Qt.point(mouse.x, mouse.y));

        }
    }

}
