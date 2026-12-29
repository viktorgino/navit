import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * A question about maps, in front of the page with them
 *
 * See MapsController::question() for what it has. The page can still be left without an answer, then it is asked again
 * the next time.
 */
Rectangle {
    id: __root

    //* Empty if there is nothing to ask
    property var question: ({
    })
    readonly property bool active: question.title !== undefined
    property bool showsDetails: false

    signal answered(string key, bool accepted)
    //* With the key to go back, the question has no button for it
    signal leaveRequested()

    visible: active
    color: Theme.panel
    // Another question isn't about what the user has just read. The second tap of a double tap isn't for it either.
    onQuestionChanged: {
        showsDetails = false;
        content.contentY = 0;
        settling.restart();
        if (active)
            OnScreenKeyboard.hide();

    }

    KeyScope {
        page: __root.question.key || ""
        onBackRequested: __root.leaveRequested()
    }

    // nothing gets to what is behind it
    Blocker {
    }

    Flickable {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: buttons.top
        anchors.bottomMargin: Theme.spacing
        contentHeight: texts.height
        boundsBehavior: Flickable.StopAtBounds
        clip: true

        Column {
            id: texts

            // beside the mark at the edge
            x: Theme.placed(0, width, content.width)
            width: content.width - Theme.spacing
            spacing: Theme.spacing * 1.5

            PlainText {
                objectName: "questionTitle"
                width: parent.width
                wrapMode: Text.Wrap
                text: __root.question.title || ""
                color: __root.question.warning ? Theme.warning : Theme.foreground
                font.pixelSize: Theme.textSize * 1.25
                font.bold: true
            }

            PlainText {
                objectName: "questionText"
                width: parent.width
                wrapMode: Text.Wrap
                text: __root.question.text || ""
                color: Theme.foreground
                font.pixelSize: Theme.textSize
            }

            ThemeButton {
                objectName: "questionDetails"
                anchors.left: parent.left
                width: Math.min(parent.width, Theme.touchSize * 3)
                visible: !!__root.question.details
                text: __root.showsDetails ? qsTr("Less") : qsTr("Details")
                onClicked: __root.showsDetails = !__root.showsDetails
            }

            PlainText {
                width: parent.width
                visible: __root.showsDetails
                wrapMode: Text.Wrap
                text: __root.question.details || ""
                color: Theme.secondary
                font.pixelSize: Theme.smallTextSize
            }

        }

        PlaceDetails.ScrollMark {
            view: content
        }

    }

    RowLayout {
        id: buttons

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        spacing: Theme.spacing

        ThemeButton {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            text: __root.question.reject || ""
            onClicked: __root.answered(__root.question.key, false)
        }

        ThemeButton {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            text: __root.question.accept || ""
            onClicked: __root.answered(__root.question.key, true)
        }

    }

    Blocker {
        objectName: "mapsQuestionSettling"
        momentary: true
        visible: settling.running
    }

    Timer {
        id: settling

        interval: 400
    }

}
