import QtQuick

/**
 * The lanes before a junction as they are on the road, from left to right
 *
 * The right ones are bright on a field with a thick line below it, the others are smaller and pale. This can also be seen
 * by somebody who doesn't see colours.
 */
Rectangle {
    id: __root

    //* See NavigationState::lanes
    property var lanes: []
    //* How many are left out on each side
    property int before: 0
    property int after: 0
    property real maximumWidth: 1000
    property int textSize: Theme.textSize
    readonly property int parts: lanes.length + (before > 0 ? 1 : 0) + (after > 0 ? 1 : 0)
    readonly property real cellWidth: parts > 0 ? Math.min(textSize * 3, (maximumWidth - height * 0.3) / parts) : 0

    // It is about the road, and not about the language
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    implicitWidth: cellWidth * parts + height * 0.3
    implicitHeight: textSize * 4.6
    color: Theme.surface
    radius: Theme.radius * 0.6
    border.color: Theme.border
    border.width: 1

    Row {
        id: cells

        anchors.horizontalCenter: parent.horizontalCenter
        height: parent.height

        LeftOut {
            number: __root.before
        }

        Repeater {
            model: __root.lanes

            Item {
                id: lane

                required property var modelData
                required property int index
                readonly property bool isRight: modelData.advice === "recommended"
                readonly property bool isWrong: modelData.advice === "wrong"
                // the one that is used is above the others
                readonly property var arrows: modelData.arrows.filter((name) => {
                    return name !== modelData.used;
                }).concat(modelData.used !== "" ? [modelData.used] : [])

                objectName: "lane"
                width: __root.cellWidth
                height: cells.height

                // The line between two lanes
                Column {
                    visible: lane.index > 0
                    x: -width / 2
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: lane.height * 0.11

                    Repeater {
                        model: 4

                        Rectangle {
                            width: Math.max(1, Math.round(__root.textSize / 10))
                            height: lane.height * 0.12
                            color: Theme.border
                        }

                    }

                }

                Rectangle {
                    visible: lane.isRight
                    anchors.fill: parent
                    anchors.topMargin: parent.height * 0.08
                    anchors.bottomMargin: parent.height * 0.08
                    anchors.leftMargin: parent.width * 0.07
                    anchors.rightMargin: parent.width * 0.07
                    radius: height * 0.08
                    color: Theme.highlight

                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: Math.max(3, parent.height * 0.09)
                        radius: height / 2
                        color: Theme.foreground
                    }

                }

                Repeater {
                    model: lane.arrows.length > 0 ? lane.arrows : ["none"]

                    Icon {
                        id: arrow

                        required property string modelData
                        readonly property bool toTheLeft: modelData.endsWith("-left")
                        // merge-left is lane-merge.svg in the mirror, and turn-right is lane-turn.svg
                        readonly property string shape: modelData.replace(/-(left|right)$/, "")

                        anchors.horizontalCenter: parent.horizontalCenter
                        y: lane.height * 0.14 + (lane.height * 0.66 - height)
                        height: Math.min(lane.height * 0.66, lane.width * 1.15) * (lane.isWrong ? 0.88 : 1)
                        width: height * 0.75
                        source: "assets/lane-" + shape + ".svg"
                        color: modelData === lane.modelData.used || (lane.arrows.length === 0 && !lane.isWrong) ? Theme.foreground : Theme.disabled

                        transform: Scale {
                            origin.x: arrow.width / 2
                            xScale: arrow.toTheLeft ? -1 : 1
                        }

                    }

                }

            }

        }

        LeftOut {
            number: __root.after
        }

    }

    //* So many lanes are missing on this side
    component LeftOut: PlainText {
        property int number: 0

        visible: number > 0
        width: __root.cellWidth
        height: cells.height
        text: "+" + number
        color: Theme.secondary
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        font.pixelSize: __root.textSize
        fontSizeMode: Text.HorizontalFit
        minimumPixelSize: Math.round(__root.textSize * 0.85)
    }

}
