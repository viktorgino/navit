import NavitGUI
import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: __root

    property int pitch: 0
    property int orientation: 0
    property bool autoZoom: true
    //* It is chosen, but the map isn't zoomed by itself now
    property bool autoZoomPaused: false
    //* Smaller than it should be only if the window is too low for all of them
    readonly property real buttonSize: Math.min(Theme.touchSize, height / 5)

    signal zoomModeClicked()
    signal dimensionClicked()
    signal zoomInClicked()
    signal zoomOutClicked()
    signal compassClicked()

    implicitWidth: Theme.touchSize
    spacing: 0
    states: [
        State {
            name: "routeOverview"

            PropertyChanges {
                target: dimension
                visible: false
            }

            PropertyChanges {
                target: zoomMode
                visible: false
            }

        }
    ]

    ThemeButton {
        id: zoomMode

        Layout.alignment: Qt.AlignCenter
        implicitWidth: __root.buttonSize
        implicitHeight: __root.buttonSize
        text: __root.autoZoom ? "A" : "M"
        textSize: Theme.largeTextSize
        onClicked: __root.zoomModeClicked()

        Icon {
            anchors.right: parent.right
            anchors.rightMargin: parent.width * 0.12
            anchors.bottom: parent.bottom
            anchors.bottomMargin: parent.height * 0.12
            width: parent.width * 0.3
            height: width
            visible: __root.autoZoomPaused
            source: "assets/ionicons/md-pause.svg"
            color: Theme.accent
        }

    }

    ThemeButton {
        id: dimension

        Layout.alignment: Qt.AlignCenter
        implicitWidth: __root.buttonSize
        implicitHeight: __root.buttonSize
        text: __root.pitch === 0 ? "2D" : "3D"
        textSize: Theme.largeTextSize
        onClicked: __root.dimensionClicked()
    }

    Column {
        Layout.alignment: Qt.AlignCenter

        ThemeButton {
            implicitWidth: __root.buttonSize
            implicitHeight: __root.buttonSize
            radius: 0
            icon: "assets/ionicons/md-add.svg"
            onClicked: __root.zoomInClicked()
        }

        ThemeButton {
            implicitWidth: __root.buttonSize
            implicitHeight: __root.buttonSize
            radius: 0
            icon: "assets/ionicons/md-remove.svg"
            onClicked: __root.zoomOutClicked()
        }

    }

    ThemeButton {
        id: compass

        Layout.alignment: Qt.AlignCenter
        implicitWidth: __root.buttonSize
        implicitHeight: __root.buttonSize
        onClicked: __root.compassClicked()

        Icon {
            anchors.fill: parent
            source: "assets/compass-face.svg"
            color: Theme.foreground
        }

        Item {
            anchors.fill: parent
            rotation: __root.orientation + 1

            Icon {
                anchors.fill: parent
                source: "assets/compass-north.svg"
                color: Theme.danger
            }

            Icon {
                anchors.fill: parent
                source: "assets/compass-south.svg"
                color: Theme.foreground
            }

        }

    }

}
