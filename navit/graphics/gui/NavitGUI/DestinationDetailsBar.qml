import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    property alias address: addressText.text
    //* Map coordinate of the address
    property point coordinate
    property bool saved: false

    signal routeOverviewClicked()
    signal poisClicked()
    signal addBookmarkClicked()

    implicitHeight: content.implicitHeight

    ColumnLayout {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        spacing: Theme.spacing

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: addressText.implicitHeight + Theme.spacing * 2
            color: Theme.surface
            border.color: Theme.border
            border.width: 1
            radius: height / 2

            Text {
                id: addressText

                anchors.fill: parent
                anchors.leftMargin: parent.radius
                anchors.rightMargin: parent.radius
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: Theme.foreground
                font.pixelSize: Theme.largeTextSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.textSize
            }

        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: qsTr("Route Overview")
                onClicked: __root.routeOverviewClicked()
            }

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: qsTr("POIs")
                onClicked: __root.poisClicked()
            }

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                enabled: __root.address !== "" && !__root.saved
                text: __root.saved ? qsTr("Saved") : qsTr("Add as Bookmark")
                onClicked: __root.addBookmarkClicked()
            }

        }

    }

}
