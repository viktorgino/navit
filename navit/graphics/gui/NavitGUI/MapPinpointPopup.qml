import NavitGUI
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Popup {
    id: __root

    //* The corner that is at the place
    property string verticalPosition: "top"
    property string horizontalPosition: "left"
    //* The name or the address of the place, or its position again if they aren't known
    property string label: ""
    //* Latitude and longitude
    property string position: ""
    //* Distance between the place and the menu
    readonly property int tipSize: Theme.spacing * 2

    signal menuItemClicked(var action)

    // the same on all sides, because the side depends on the size
    implicitWidth: content.implicitWidth + tipSize + 1
    implicitHeight: content.implicitHeight + tipSize + 1
    leftPadding: horizontalPosition == "left" ? tipSize : 1
    rightPadding: horizontalPosition == "left" ? 1 : tipSize
    topPadding: verticalPosition == "top" ? tipSize : 1
    bottomPadding: verticalPosition == "top" ? 1 : tipSize

    contentItem: ColumnLayout {
        id: content

        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            // always the same, the entries below must not move when the address is found
            implicitHeight: labelMetrics.height * 2 + positionText.implicitHeight + Theme.spacing * 2
            color: Theme.panel

            FontMetrics {
                id: labelMetrics

                font: labelText.font
            }

            Text {
                id: labelText

                anchors.top: parent.top
                anchors.bottom: positionText.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.topMargin: Theme.spacing
                anchors.leftMargin: Theme.spacing
                anchors.rightMargin: Theme.spacing
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: __root.label
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            Text {
                id: positionText

                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottomMargin: Theme.spacing
                horizontalAlignment: Text.AlignHCenter
                visible: __root.label !== __root.position
                text: __root.position
                color: Theme.secondary
                font.pixelSize: Theme.smallTextSize
            }

        }

        // two columns, so that the menu is always above or below the place
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 0
            rowSpacing: 0

            Repeater {
                id: menuElementsRepeater

                Rectangle {
                    // the last one has a row of its own
                    Layout.columnSpan: index === menuElementsRepeater.count - 1 ? 2 : 1
                    Layout.fillWidth: true
                    Layout.preferredWidth: nameText.implicitWidth + Theme.spacing * 2
                    implicitHeight: Theme.touchSize
                    color: mouseArea.pressed ? Theme.highlight : Theme.surface

                    Text {
                        id: nameText

                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        text: name
                        color: Theme.foreground
                        font.pixelSize: Theme.textSize
                        font.bold: true
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 1
                        color: Theme.border
                    }

                    MouseArea {
                        id: mouseArea

                        anchors.fill: parent
                        onClicked: __root.menuItemClicked(action)
                    }

                }

                model: ListModel {
                    ListElement {
                        name: "Set as destination"
                        action: "setDestination"
                    }

                    ListElement {
                        name: "Visit before.."
                        action: "addStop"
                    }

                    ListElement {
                        name: "Set as position"
                        action: "setPosition"
                    }

                    ListElement {
                        name: "Add as bookmark"
                        action: "bookmark"
                    }

                    ListElement {
                        name: "POIs"
                        action: "pois"
                    }

                }

            }

        }

    }

    background: Item {
        // Points to the place, most of it is behind the menu
        Icon {
            x: __root.horizontalPosition == "left" ? 0 : parent.width - width
            y: __root.verticalPosition == "top" ? 0 : parent.height - height
            width: __root.tipSize * 4
            height: width
            rotation: __root.verticalPosition == "top" ? (__root.horizontalPosition == "left" ? 0 : 90) : (__root.horizontalPosition == "left" ? 270 : 180)
            source: "assets/corner-arrow.svg"
            color: Theme.border
        }

        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: __root.leftPadding - 1
            anchors.rightMargin: __root.rightPadding - 1
            anchors.topMargin: __root.topPadding - 1
            anchors.bottomMargin: __root.bottomPadding - 1
            color: Theme.surface
            border.color: Theme.border
            border.width: 1
        }

    }

}
