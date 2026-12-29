import QtQuick
import QtQuick.Layouts

Item {
    id: __root

    property string country: ""
    property string town: ""
    property string street: ""
    property string house: ""
    //* Only the last step, there is less space while driving
    property bool reduced: false
    //* There is only space for two steps. The one before is shown again after going back.
    readonly property bool onlyTwo: width < Theme.touchSize * 7.5 && street !== ""

    signal countryClicked()
    signal townClicked()
    signal streetClicked()
    signal houseClicked()

    clip: true

    Rectangle {
        id: leftBlob

        anchors.left: parent.left
        width: height
        color: Theme.surface
        radius: height / 2
        anchors.top: parent.top
        anchors.bottom: parent.bottom
    }

    Rectangle {
        width: height
        color: Theme.surface
        radius: height / 2
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.rightMargin: -width / 2
        anchors.right: breadcrumbs.right

        Rectangle {
            anchors.left: parent.left
            width: parent.width / 2
            height: parent.height
            color: Theme.surface
        }

    }

    RowLayout {
        id: breadcrumbs

        width: parent.width - parent.height
        anchors.leftMargin: leftBlob.width / 2
        anchors.left: leftBlob.left
        anchors.bottom: parent.bottom
        anchors.top: parent.top
        spacing: 0

        Crumb {
            visible: !(__root.reduced && __root.town) && !__root.onlyTwo
            text: __root.country
            first: true
            onClicked: __root.countryClicked()
        }

        Crumb {
            visible: __root.town && !(__root.reduced && __root.street)
            text: __root.town
            first: __root.reduced || __root.onlyTwo
            last: !__root.street
            onClicked: __root.townClicked()
        }

        Crumb {
            visible: __root.street
            text: __root.street
            first: __root.reduced
            last: true
            onClicked: __root.streetClicked()
        }

    }

    //* One step, with the shape of an arrow
    component Crumb: Item {
        id: crumb

        property alias text: label.text
        property bool first: false
        property bool last: false
        //* For KeyNavigator, the next step is what the user wants
        readonly property bool leaves: true

        signal clicked()

        Layout.fillHeight: true
        Layout.fillWidth: true
        Layout.preferredWidth: 1

        // The arrow points to the next step
        Item {
            LayoutMirroring.enabled: false
            LayoutMirroring.childrenInherit: true
            anchors.fill: parent

            // The two corners at the start, the step before ends between them
            Rectangle {
                visible: !crumb.first
                y: -height
                width: height
                height: parent.height
                color: Theme.surface
                transformOrigin: Item.BottomLeft
                rotation: 45
            }

            Rectangle {
                visible: !crumb.first
                width: height
                height: parent.height
                color: Theme.surface
                transformOrigin: Item.BottomLeft
                rotation: 45
            }

            // The tip at the end
            Rectangle {
                visible: !crumb.last
                width: height
                height: parent.height
                color: Theme.surface
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                rotation: 45
            }

            transform: Scale {
                origin.x: crumb.width / 2
                xScale: Theme.mirrored ? -1 : 1
            }

        }

        Rectangle {
            anchors.fill: parent
            anchors.leftMargin: crumb.first ? 0 : height / 2
            anchors.rightMargin: crumb.last ? 0 : height / 2
            color: Theme.surface

            PlainText {
                id: label

                anchors.fill: parent
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                color: Theme.foreground
                font.pixelSize: Theme.smallTextSize
            }

        }

        MouseArea {
            anchors.fill: parent
            onClicked: crumb.clicked()
        }

    }

}
