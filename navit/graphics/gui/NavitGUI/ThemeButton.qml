import NavitGUI
import QtQuick

//* A round button with an icon or a text, large enough to be touched
Rectangle {
    id: root

    property alias icon: image.source
    property alias iconColor: image.color
    property alias text: label.text
    property alias textSize: label.font.pixelSize
    //* A smaller text below the other one, which can come later: the button stays where it is
    property string note: ""
    //* What most people want to do here
    property bool primary: false
    //* It only goes back or closes something, so it isn't what the keys begin with
    readonly property bool leaves: /md-(arrow-back|close)\.svg$/.test(icon.toString())
    //* A long press and the right button of the mouse do something else than a tap
    property bool hasMenu: false
    readonly property bool highlighted: primary && enabled && !mouseArea.pressed
    //* The pin of a kind of place is as large as the button: that can be read best while the sun is shining on it
    readonly property bool isPin: icon.toString().startsWith("image:")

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
        width: Math.min(parent.width, parent.height) * (root.isPin ? 1 : 0.6)
        height: width
        color: Theme.foreground
        // the colour of a button that is pressed is behind it
        opacity: root.isPin && mouseArea.pressed ? 0.5 : 1
    }

    PlainText {
        id: label

        anchors.fill: parent
        anchors.margins: Theme.spacing / 2
        anchors.bottomMargin: noteLabel.visible ? noteLabel.height + noteLabel.anchors.bottomMargin : anchors.margins
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: root.highlighted ? Theme.buttonText : (root.enabled ? Theme.foreground : Theme.disabled)
        font.pixelSize: Theme.textSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Theme.smallTextSize
    }

    PlainText {
        id: noteLabel

        objectName: "buttonNote"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacing / 2
        // the lower corners are round
        anchors.leftMargin: root.radius / 2
        anchors.rightMargin: root.radius / 2
        anchors.bottomMargin: parent.height * 0.12
        visible: text !== ""
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        text: root.note
        color: label.color
        font.pixelSize: Theme.smallTextSize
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
