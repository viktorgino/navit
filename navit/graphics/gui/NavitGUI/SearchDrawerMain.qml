import NavitGUI
import QtQuick
import QtQuick.Controls.Basic

Item {
    id: __root

    property int boxRadius: 10
    required property SearchController controller
    required property DrivingState driving

    signal menuItemClicked(var index)

    TabBar {
        id: tabBar

        height: Theme.touchSize
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right

        Tab {
            text: qsTr("Recent")
        }

        Tab {
            text: qsTr("Favourites")
        }

        background: Item {
        }

    }

    Item {
        clip: true
        anchors.top: tabBar.bottom
        anchors.right: parent.right
        anchors.left: parent.left
        anchors.bottom: parent.bottom

        Rectangle {
            color: Theme.surface
            radius: __root.boxRadius
            anchors.fill: parent

            Rectangle {
                x: tabBar.currentIndex === 1 ? width : 0
                width: parent.width / 2
                color: Theme.surface
                anchors.bottomMargin: parent.radius
                anchors.bottom: parent.bottom
                anchors.top: parent.top
            }

        }

        Loader {
            anchors.fill: parent
            anchors.margins: Theme.spacing
            sourceComponent: tabBar.currentIndex === 1 ? favouritesList : recentsList
        }

    }

    Component {
        id: recentsList

        SearchDrawerRecentsList {
            model: __root.controller.recents
            reduced: __root.driving.reduced
        }

    }

    Component {
        id: favouritesList

        SearchDrawerFavouritesList {
            model: __root.controller.favourites
            reduced: __root.driving.reduced
        }

    }

    component Tab: TabButton {
        id: tab

        anchors.top: parent.top
        anchors.bottom: parent.bottom

        contentItem: PlainText {
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: tab.text
            color: tab.checked ? Theme.accent : Theme.foreground
            font.pixelSize: Theme.textSize
            font.bold: tab.checked
        }

        // the lower corners are behind the list
        background: Rectangle {
            color: tab.checked ? Theme.surface : Theme.panel
            radius: __root.boxRadius
            anchors.left: parent.left
            anchors.right: parent.right
            height: parent.height + radius
        }

    }

}
