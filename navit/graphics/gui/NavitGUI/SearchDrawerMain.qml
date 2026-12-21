import NavitGUI
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: __root

    property int boxRadius: 10
    required property SearchController controller

    signal menuItemClicked(var index)

    TabBar {
        id: tabBar

        height: parent.height * 0.1
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.leftMargin: 0
        anchors.right: parent.right
        anchors.rightMargin: 0

        TabButton {
            id: tabButton

            text: qsTr("Recent")
            font.pixelSize: Theme.textSize
            anchors.top: parent.top
            anchors.topMargin: 0
            anchors.bottom: parent.bottom
            onCheckedChanged: {
                if (checked) {
                    if (locationListLoader !== null)
                        locationListLoader.sourceComponent = recentsList;

                }
            }

            background: Rectangle {
                color: tabBar.currentIndex === 0 ? Theme.surface : Theme.panel
                implicitWidth: 100
                implicitHeight: 40
                radius: __root.boxRadius
                anchors.left: parent.left
                anchors.right: parent.right
                height: parent.height + radius
            }

        }

        TabButton {
            id: tabButton1

            text: qsTr("Favourites")
            font.pixelSize: Theme.textSize
            anchors.top: parent.top
            anchors.topMargin: 0
            anchors.bottom: parent.bottom
            onCheckedChanged: {
                if (checked) {
                    if (typeof (locationListLoader.status) != "null")
                        locationListLoader.sourceComponent = favouritesList;

                }
            }

            background: Rectangle {
                color: tabBar.currentIndex === 1 ? Theme.surface : Theme.panel
                implicitWidth: 100
                implicitHeight: 40
                radius: __root.boxRadius
                anchors.left: parent.left
                anchors.right: parent.right
                height: parent.height + radius
            }

        }

        background: Rectangle {
            color: "#00ffffff"
        }

    }

    Item {
        clip: true
        anchors.top: tabBar.bottom
        anchors.right: parent.right
        anchors.rightMargin: 0
        anchors.left: parent.left
        anchors.leftMargin: 0
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 0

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
                anchors.topMargin: 0
            }

        }

        Loader {
            id: locationListLoader

            anchors.fill: parent
            anchors.topMargin: parent.height * 0.05
            anchors.bottomMargin: parent.height * 0.05
            anchors.leftMargin: parent.width * 0.05
            anchors.rightMargin: parent.width * 0.05
            sourceComponent: recentsList
        }

    }

    Component {
        id: recentsList

        SearchDrawerRecentsList {
            model: __root.controller.recents
        }

    }

    Component {
        id: favouritesList

        SearchDrawerFavouritesList {
            model: __root.controller.favourites
        }

    }

}
