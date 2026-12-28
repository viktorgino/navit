import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * Asks before a website is asked for a short link, in front of everything else
 *
 * It also says that this takes some time, or why there is no place for the link.
 */
Rectangle {
    id: __root

    required property LinkController links
    readonly property bool asking: links.state === LinkController.Asking

    visible: links.state !== LinkController.Idle
    color: Theme.scrim
    onVisibleChanged: {
        if (visible) {
            OnScreenKeyboard.hide();
            forceActiveFocus();
        }
    }
    Keys.onEscapePressed: links.close()
    Keys.onBackPressed: links.close()

    // The second tap of a double tap isn't for what is there now
    Connections {
        function onStateChanged() {
            settling.restart();
        }

        target: __root.links
    }

    // Nothing gets to what is behind it. A tap beside the question is a no.
    MouseArea {
        anchors.fill: parent
        onClicked: __root.links.close()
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
                objectName: "linkText"
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                maximumLineCount: 5
                elide: Text.ElideRight
                text: __root.links.text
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
                    text: __root.links.state === LinkController.Failed ? qsTr("Close") : qsTr("Cancel")
                    onClicked: __root.links.close()
                }

                ThemeButton {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    visible: __root.asking
                    primary: true
                    text: qsTr("Open link")
                    onClicked: __root.links.accept()
                }

            }

        }

    }

    MouseArea {
        objectName: "linkSettling"
        anchors.fill: parent
        visible: settling.running
    }

    Timer {
        id: settling

        interval: 400
    }

}
