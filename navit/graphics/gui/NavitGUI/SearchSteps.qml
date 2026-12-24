import NavitGUI
import QtQuick

//* The search for an address step by step: country, town, street and house number. The text for the step is in the field.
Item {
    id: __root

    required property NavitSearchModel addresses
    required property DrivingState driving
    property alias boxRadius: results.boxRadius
    readonly property alias isCut: results.isCut
    //* The user looks for his home. A place is only chosen, whatever he does with it, so there is no menu for it.
    property bool choosing: false

    //* Something was done with the address, so that nobody needs it here any more
    signal finished()

    function navigateToAddress() {
        const wasChoosing = choosing;
        addresses.setAddressAsDestination();
        if (!wasChoosing)
            finished();

    }

    SearchDrawerBreadcrumbs {
        id: breadcrumbs

        height: Theme.touchSize
        // the next step is to type something else
        enabled: !__root.driving.reduced
        reduced: __root.driving.reduced
        anchors.rightMargin: Theme.spacing
        anchors.right: viewAddress.left
        anchors.left: parent.left
        anchors.top: parent.top
        country: __root.addresses.country
        town: __root.addresses.town
        street: __root.addresses.street
        house: __root.addresses.house
        onCountryClicked: {
            __root.addresses.currentSearchType = NavitSearchModel.SearchCountry;
        }
        onTownClicked: {
            __root.addresses.currentSearchType = NavitSearchModel.SearchTown;
        }
        onStreetClicked: {
            __root.addresses.currentSearchType = NavitSearchModel.SearchStreet;
        }
        onHouseClicked: {
        }
    }

    ThemeButton {
        id: viewAddress

        anchors.rightMargin: Theme.spacing
        anchors.right: addressMenu.left
        visible: __root.addresses.town
        icon: "assets/ionicons/md-arrow-forward.svg"
        onClicked: __root.navigateToAddress()
    }

    ThemeButton {
        id: addressMenu

        anchors.right: parent.right
        width: __root.choosing ? 0 : implicitWidth
        visible: width > 0
        icon: "assets/ionicons/md-more.svg"
        // a finger has no cursor
        onClicked: contextMenu.popup(addressMenu, 0, height)

        SearchDrawerContextMenu {
            id: contextMenu

            reduced: __root.driving.reduced
            onItemClicked: (action) => {
                switch (action) {
                case "addBookmark":
                    __root.addresses.addAddressAsBookmark();
                    break;
                case "setPosition":
                    __root.addresses.setAddressAsPosition();
                    break;
                case "addStop":
                    __root.addresses.addAddressStop();
                    break;
                case "setDestination":
                    __root.addresses.setAddressAsDestination();
                    break;
                case "view":
                    // this closes it already
                    __root.addresses.viewAddressOnMap();
                    return ;
                }
                __root.finished();
            }
        }

    }

    SearchDrawerSearchResults {
        id: results

        anchors.topMargin: Theme.radius
        anchors.top: breadcrumbs.bottom
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        results: __root.addresses
        reduced: __root.driving.reduced
        canView: !__root.choosing
        onItemClicked: (index) => {
            // nothing can be typed for the next step while driving, the route is shown at once then
            if (!__root.driving.reduced || !__root.addresses.setAsDestination(index))
                __root.addresses.select(index);

        }
        onViewRequested: (index) => {
            __root.addresses.viewResultOnMap(index);
        }
    }

    // The next step is to type something, so that there is nothing else to do with it while driving
    ThemeButton {
        readonly property string place: __root.addresses.street || __root.addresses.town

        visible: __root.driving.reduced && place !== "" && results.count === 0
        primary: true
        text: qsTr("Navigate to %1").arg(place)
        anchors.top: results.top
        anchors.left: results.left
        anchors.right: results.right
        anchors.margins: Theme.spacing
        onClicked: __root.navigateToAddress()
    }

}
