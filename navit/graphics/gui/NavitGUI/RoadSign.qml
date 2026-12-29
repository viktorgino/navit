import QtQuick

/**
 * What is on the signs at a junction: the number of the exit, the numbers of the roads and the places
 *
 * It has the colours of the country and is as low as possible, the map below is needed too.
 */
Rectangle {
    id: __root

    //* See NavigationState::sign
    property var sign: ({
    })
    property real maximumWidth: 1000
    //* If there isn't enough space the last places are left out, or all of it
    property real maximumHeight: 1000
    property int textSize: Theme.signTextSize
    readonly property bool known: sign.background !== undefined
    readonly property color foreground: known ? sign.foreground : Theme.foreground
    readonly property bool hasExit: known && sign.exit !== ""
    readonly property bool hasNumbers: hasExit || (known && sign.roads.length > 0)
    readonly property var places: known ? sign.places : []
    readonly property int lineHeight: Math.ceil(metrics.height)
    readonly property int lines: Math.min(places.length, Math.floor((maximumHeight - 2 * margin) / lineHeight))
    readonly property int margin: Theme.spacing

    // It is about the road, and not about the language
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    visible: known && height <= maximumHeight && (lines > 0 || places.length === 0)
    width: content.width + 2 * margin
    height: Math.max(numbers.height, placeColumn.height) + 2 * margin
    color: known ? Theme.dimmed(sign.background) : "transparent"
    radius: Theme.radius * 0.6
    border.color: Theme.border
    border.width: 1

    FontMetrics {
        id: metrics

        font.pixelSize: __root.textSize
        font.bold: true
    }

    Row {
        id: content

        x: __root.margin
        anchors.verticalCenter: parent.verticalCenter
        spacing: __root.hasNumbers && __root.lines > 0 ? Theme.spacing * 1.5 : 0

        Column {
            id: numbers

            anchors.verticalCenter: parent.verticalCenter
            visible: __root.hasNumbers
            spacing: Math.round(Theme.spacing * 0.5)

            // The exit has the colours the other way round, so that nobody takes it for a road
            Rectangle {
                id: exit

                objectName: "exitNumber"
                visible: __root.hasExit
                width: exitRow.width + height * 0.5
                height: Math.ceil(exitText.implicitHeight * 1.1)
                radius: height * 0.18
                color: __root.foreground

                Row {
                    id: exitRow

                    anchors.centerIn: parent
                    spacing: exit.height * 0.15

                    Icon {
                        id: exitArrow

                        anchors.verticalCenter: parent.verticalCenter
                        width: height * 0.75
                        height: exit.height * 0.75
                        source: "assets/lane-slight.svg"
                        color: __root.color

                        transform: Scale {
                            origin.x: exitArrow.width / 2
                            xScale: __root.hasExit && __root.sign.left ? -1 : 1
                        }

                    }

                    PlainText {
                        id: exitText

                        text: __root.known ? __root.sign.exit : ""
                        color: __root.color
                        font: metrics.font
                    }

                }

            }

            Repeater {
                model: __root.known ? __root.sign.roads : []

                RoadShield {
                    required property var modelData

                    text: modelData.text
                    textSize: __root.textSize
                    maximumWidth: __root.maximumWidth * 0.5
                    foreground: modelData.foreground ?? __root.foreground
                    background: modelData.background !== undefined ? Theme.dimmed(modelData.background) : "transparent"
                }

            }

        }

        Column {
            id: placeColumn

            anchors.verticalCenter: parent.verticalCenter
            visible: __root.lines > 0

            Repeater {
                model: Math.max(__root.lines, 0)

                PlainText {
                    required property int index

                    width: Math.min(Math.ceil(implicitWidth), __root.maximumWidth - 2 * __root.margin - (__root.hasNumbers ? numbers.width + Theme.spacing * 1.5 : 0))
                    height: __root.lineHeight
                    text: __root.places[index] ?? ""
                    elide: Text.ElideRight
                    color: __root.foreground
                    verticalAlignment: Text.AlignVCenter
                    font: metrics.font
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Math.round(__root.textSize * 0.8)
                }

            }

        }

    }

}
