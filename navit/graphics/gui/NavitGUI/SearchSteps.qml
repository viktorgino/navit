import NavitGUI
import QtQuick

//* The search for an address step by step: country, town, street and house number. The text for the step is in the field.
Item {
    id: __root

    required property NavitSearchModel addresses
    required property DrivingState driving
    required property LinkController links
    property alias boxRadius: results.boxRadius
    readonly property alias isCut: results.isCut
    //* The user looks for his home. A place is only chosen, whatever he does with it, so there is no menu for it.
    property bool choosing: false
    //* Why there is nothing in the list. Empty while something is searched.
    readonly property string emptyText: {
        if (!addresses.complete || results.count > 0)
            return "";

        if (failedText !== "")
            return failedText;

        if (addresses.searchedText.trim() !== "")
            return qsTr("Nothing found for \"%1\"").arg(Theme.isolated(addresses.searchedText.trim()));

        return addresses.currentSearchType === NavitSearchModel.SearchHouse ? qsTr("The map has no house numbers for this street") : "";
    }
    readonly property string failedText: {
        const names = addresses.failedRegions;
        if (names.length === 0)
            return "";

        return names.length === 1 ? qsTr("The map of %1 can't be searched").arg(Theme.isolated(names[0])) : qsTr("These maps can't be searched: %1").arg(Theme.joined(names, ", "));
    }

    //* Something was done with the address, so that nobody needs it here any more
    signal finished()

    function navigateToAddress() {
        const wasChoosing = choosing;
        addresses.setAddressAsDestination();
        if (!wasChoosing)
            finished();

    }

    Component.onCompleted: addresses.prepare()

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

    // What was searched instead of the text
    PlainText {
        id: correction

        objectName: "correction"
        anchors.top: breadcrumbs.bottom
        anchors.topMargin: Theme.radius
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: Theme.spacing
        anchors.rightMargin: Theme.spacing
        visible: text !== ""
        elide: Text.ElideRight
        text: __root.addresses.correctionTitle
        color: Theme.foreground
        font.pixelSize: Theme.textSize
        font.bold: true
    }

    SearchDrawerSearchResults {
        id: results

        anchors.topMargin: correction.visible ? Theme.spacing : Theme.radius
        anchors.top: correction.visible ? correction.bottom : breadcrumbs.bottom
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        results: __root.addresses
        reduced: __root.driving.reduced
        canView: !__root.choosing
        emptyText: __root.links.isLink(__root.addresses.searchQuery) || goThere.visible && __root.driving.reduced ? "" : __root.emptyText
        failedText: __root.failedText !== "" ? __root.failedText : __root.addresses.hasMore ? qsTr("There are more, type more letters") : ""
        onItemClicked: (index) => {
            // nothing can be typed for the next step while driving, the route is shown at once then
            if (!__root.driving.reduced || !__root.addresses.setAsDestination(index))
                __root.addresses.select(index);

        }
        onViewRequested: (index) => {
            __root.addresses.viewResultOnMap(index);
        }
    }

    // Nobody finds a town with the name of a link
    PlaceRow {
        objectName: "openLink"
        visible: !__root.driving.reduced && __root.links.isLink(__root.addresses.searchQuery)
        radius: __root.boxRadius
        index: -1
        name: qsTr("Open this link")
        detail: {
            const owner = __root.links.ownerOf(__root.addresses.searchQuery);
            return owner !== "" ? qsTr("It has to be looked up at %1").arg(Theme.isolated(owner)) : "";
        }
        distance: ""
        icon: "assets/ionicons/md-search.svg"
        anchors.top: results.top
        anchors.left: results.left
        anchors.right: results.right
        onClicked: __root.links.lookUp(__root.addresses.searchQuery)
    }

    // The next step is to type something, so that there is nothing else to do with it while driving. Otherwise it is
    // there if the map doesn't have the number or the street: the town or the street is close enough then.
    ThemeButton {
        id: goThere

        readonly property string place: __root.addresses.street || __root.addresses.town

        visible: place !== "" && results.count === 0 && (__root.driving.reduced || __root.emptyText !== "")
        primary: true
        text: qsTr("Navigate to %1").arg(Theme.isolated(place))
        anchors.top: results.top
        anchors.left: results.left
        anchors.right: results.right
        anchors.margins: Theme.spacing
        onClicked: __root.navigateToAddress()
    }

}
