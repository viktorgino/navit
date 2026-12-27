import NavitGUI
import QtQuick

//* The title of a page of the menu, with the buttons to go back and to close the menu
Item {
    id: __root

    property alias title: titleText.text
    property alias hasBack: backButton.visible

    signal backRequested()
    signal closeRequested()

    height: Theme.touchSize

    ThemeButton {
        id: backButton

        anchors.left: parent.left
        icon: "assets/ionicons/md-arrow-back.svg"
        onClicked: __root.backRequested()
    }

    PlainText {
        id: titleText

        color: Theme.foreground
        font.pixelSize: Theme.largeTextSize
        elide: Text.ElideRight
        anchors.leftMargin: Theme.spacing * 2
        anchors.left: backButton.right
        anchors.rightMargin: Theme.spacing
        anchors.right: closeButton.left
        anchors.verticalCenter: parent.verticalCenter
    }

    ThemeButton {
        id: closeButton

        anchors.right: parent.right
        icon: "assets/ionicons/md-close.svg"
        onClicked: __root.closeRequested()
    }

}
