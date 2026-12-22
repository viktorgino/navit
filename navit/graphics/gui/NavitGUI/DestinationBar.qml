import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    property alias timeLeft: timeLeft.text
    property alias distanceLeft: distanceLeft.text
    property alias arrivalTime: arrivingTime.text

    signal startButtonClicked()
    signal routeDetailsClicked()
    signal cancelButtonClicked()

    Rectangle {
        id: buttonsBackground

        anchors.fill: parent
        color: Theme.surface
        border.color: Theme.border
        border.width: 1
        radius: height / 2

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: buttonsBackground.radius / 2
            anchors.rightMargin: buttonsBackground.radius / 2
            anchors.topMargin: 1
            anchors.bottomMargin: 1
            spacing: 0

            Column {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.alignment: Qt.AlignVCenter

                Text {
                    id: timeLeft

                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    color: Theme.foreground
                    font.pixelSize: Theme.largeTextSize
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Theme.smallTextSize
                }

                Text {
                    id: distanceLeft

                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    color: Theme.foreground
                    font.pixelSize: Theme.smallTextSize
                }

            }

            BarButton {
                color: Theme.negativeButton
                text: qsTr("Cancel")
                onClicked: __root.cancelButtonClicked()
            }

            BarButton {
                color: Theme.positiveButton
                text: qsTr("Start")
                onClicked: __root.startButtonClicked()
            }

            Column {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.alignment: Qt.AlignVCenter

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: qsTr("Arriving:")
                    color: Theme.foreground
                    font.pixelSize: Theme.smallTextSize
                }

                Text {
                    id: arrivingTime

                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    color: Theme.foreground
                    font.pixelSize: Theme.largeTextSize
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Theme.smallTextSize
                }

            }

        }

    }

    component BarButton: Rectangle {
        property alias text: buttonLabel.text

        signal clicked()

        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredWidth: 1

        Text {
            id: buttonLabel

            anchors.fill: parent
            anchors.margins: Theme.spacing / 2
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            color: Theme.buttonText
            font.pixelSize: Theme.textSize
            font.bold: true
        }

        MouseArea {
            anchors.fill: parent
            onClicked: parent.clicked()
        }

    }

}
