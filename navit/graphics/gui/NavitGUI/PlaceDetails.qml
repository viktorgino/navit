import NavitGUI
import QtQuick

/**
 * What a map knows about a place: its opening hours, its phone number and so on
 *
 * There is one line for each of them, and none for what isn't known. It scrolls if there isn't enough space.
 */
Flickable {
    id: __root

    //* See PlaceController.details
    required property var lines
    //* There are programs for the phone numbers and the websites, otherwise they are only texts
    property bool canCall: false
    property bool canBrowse: false
    readonly property var icons: ({
        "private": "assets/ionicons/md-lock.svg",
        "connector": "assets/ionicons/md-flash.svg",
        "hours": "assets/ionicons/md-time.svg",
        "fee": "assets/ionicons/md-cash.svg",
        "customers": "assets/ionicons/md-people.svg",
        "phone": "assets/ionicons/md-call.svg",
        "website": "assets/ionicons/md-globe.svg",
        "wheelchair": "assets/wheelchair.svg",
        "capacity": "assets/ionicons/md-grid.svg"
    })

    signal callRequested(string target)
    //* The user has only seen the name of the website until now
    signal websiteRequested(string target)

    implicitHeight: column.height
    contentHeight: column.height
    boundsBehavior: Flickable.StopAtBounds
    clip: true

    Column {
        id: column

        width: __root.width

        Repeater {
            model: __root.lines

            Rectangle {
                id: line

                required property var modelData
                readonly property bool isPhone: modelData.kind === "phone"
                readonly property bool isWebsite: modelData.kind === "website"
                readonly property bool canOpen: modelData.target !== "" && ((isPhone && __root.canCall) || (isWebsite && __root.canBrowse))

                width: column.width
                height: canOpen ? Theme.touchSize : content.height + Theme.spacing
                color: area.pressed ? Theme.highlight : "transparent"
                radius: Theme.radius

                Icon {
                    id: symbol

                    x: Theme.spacing
                    // beside the first line of the text
                    y: content.y + (metrics.height - height) / 2
                    width: Math.round(Theme.textSize * 1.3)
                    height: width
                    source: __root.icons[line.modelData.kind]
                    color: line.canOpen ? Theme.accent : Theme.secondary
                }

                PlainText {
                    id: content

                    anchors.left: symbol.right
                    anchors.leftMargin: Theme.spacing
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.spacing
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignLeft
                    wrapMode: line.isPhone || line.isWebsite ? Text.NoWrap : Text.Wrap
                    maximumLineCount: line.modelData.kind === "hours" ? 4 : 2
                    // the end of the name tells whose website it is
                    elide: line.isWebsite ? Text.ElideLeft : Text.ElideRight
                    text: line.modelData.text
                    color: line.canOpen ? Theme.accent : Theme.foreground
                    font.pixelSize: Theme.textSize
                }

                MouseArea {
                    id: area

                    anchors.fill: parent
                    visible: line.canOpen
                    onClicked: {
                        if (line.isPhone)
                            __root.callRequested(line.modelData.target);
                        else
                            __root.websiteRequested(line.modelData.target);
                    }
                }

            }

        }

    }

    FontMetrics {
        id: metrics

        font.pixelSize: Theme.textSize
    }

    ScrollMark {
        view: __root
    }

    //* How far something was scrolled, only if there is more than what can be seen
    component ScrollMark: Rectangle {
        required property Flickable view

        parent: view
        anchors.right: parent.right
        y: view.visibleArea.yPosition * view.height
        width: Math.max(2, Theme.spacing / 3)
        height: view.visibleArea.heightRatio * view.height
        visible: view.contentHeight > view.height + 1
        color: Theme.border
    }

}
