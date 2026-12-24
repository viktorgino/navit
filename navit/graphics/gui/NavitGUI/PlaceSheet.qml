import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * What can be done with the place that is selected
 *
 * There is always enough space for the address, so that the buttons don't move when it is found. A stop has a second
 * page with its position among the others.
 */
Rectangle {
    id: __root

    required property PlaceController place
    required property RouteController route
    //* What to do as soon as the name of the place is known, empty if there is nothing
    property string action: ""
    property bool saved: false
    property bool copied: false
    property bool choosingStop: false
    //* The place was found in a list, and there is a button to go back to it
    property bool canGoBack: false
    //* Index of the new stop among the destinations
    property int stopPosition: 0
    //* The destinations that the index is for
    property var stops: []
    readonly property var destinations: route.destinations

    //* The user doesn't need the place any more
    signal closed()
    //* The user wants to look at the other results
    signal backRequested()
    //* The place is about to become a destination or a stop
    signal aboutToNavigate()
    //* The place belongs to the route now
    signal navigated()

    function reset() {
        action = "";
        saved = false;
        copied = false;
        choosingStop = false;
    }

    function suggestStop() {
        stops = route.destinations;
        stopPosition = route.bestStopPosition(place.coordinate);
    }

    function start(name) {
        action = name;
        place.requestLabel();
    }

    function finish() {
        const name = action;
        action = "";
        switch (name) {
        case "navigate":
            aboutToNavigate();
            route.setDestination(place.label, place.coordinate);
            navigated();
            break;
        case "addStop":
            aboutToNavigate();
            route.addStop(place.label, place.coordinate, stopPosition);
            navigated();
            break;
        case "save":
            route.addBookmark(place.label, place.coordinate);
            saved = true;
            break;
        }
    }

    implicitWidth: Theme.touchSize * 6
    implicitHeight: content.implicitHeight + Theme.spacing * 2
    color: Theme.panel
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1

    Connections {
        function onPlaceChanged() {
            __root.reset();
        }

        function onLabelReady() {
            __root.finish();
        }

        target: __root.place
    }

    Connections {
        // a stop was reached, or the navigation has ended
        function onDestinationsChanged() {
            const left = __root.route.destinations;
            const passed = __root.stops.length - left.length;
            if (passed >= 0 && left.every((name, i) => {
                return name === __root.stops[i + passed];
            })) {
                // the new stop stays between the same ones
                __root.stops = left;
                __root.stopPosition = Math.max(0, __root.stopPosition - passed);
            } else {
                __root.suggestStop();
            }
            if (left.length === 0)
                __root.choosingStop = false;

        }

        target: __root.route
    }

    // Nothing gets to the map behind it
    MouseArea {
        anchors.fill: parent
        onWheel: {
        }
    }

    ColumnLayout {
        id: content

        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        RowLayout {
            spacing: Theme.spacing

            ThemeButton {
                objectName: "placeBack"
                Layout.alignment: Qt.AlignTop
                // the second page has its own button for the first one
                visible: __root.canGoBack && !__root.choosingStop
                icon: "assets/ionicons/md-arrow-back.svg"
                onClicked: __root.backRequested()
            }

            Column {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.spacing
                Layout.minimumHeight: Math.ceil(metrics.lineSpacing) * 2 + positionLine.implicitHeight * 2

                Line {
                    readonly property string stop: __root.destinations[__root.stopPosition - 1] ?? ""

                    visible: __root.choosingStop
                    text: stop ? qsTr("After %1").arg(stop) : qsTr("First stop")
                }

                PlainText {
                    id: titleLine

                    width: parent.width
                    // Each line needs whole pixels. With a detail it is only as high as it has to be.
                    height: detailLine.visible ? undefined : Math.ceil(metrics.lineSpacing) * 2
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    text: __root.place.title || __root.place.label
                    color: Theme.foreground
                    font.pixelSize: Theme.textSize
                    font.bold: true

                    FontMetrics {
                        id: metrics

                        font.pixelSize: Theme.textSize
                        font.bold: true
                    }

                }

                Line {
                    readonly property string stop: __root.destinations[__root.stopPosition] ?? ""

                    visible: __root.choosingStop
                    text: stop ? qsTr("Before %1").arg(stop) : qsTr("New destination")
                }

                Line {
                    id: detailLine

                    visible: !__root.choosingStop && text !== ""
                    // instead of the second one of the title
                    wrapMode: Text.Wrap
                    maximumLineCount: titleLine.lineCount > 1 ? 1 : 2
                    text: __root.place.detail
                }

                Line {
                    id: positionLine

                    visible: !__root.choosingStop
                    // it is already the label as long as there is no better one
                    text: __root.place.label === __root.place.position ? "" : __root.place.position
                }

            }

            ThemeButton {
                Layout.alignment: Qt.AlignTop
                icon: "assets/ionicons/md-close.svg"
                onClicked: __root.closed()
            }

        }

        GridLayout {
            Layout.fillWidth: true
            visible: !__root.choosingStop
            columns: 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            SheetButton {
                Layout.columnSpan: stopButton.visible ? 1 : 2
                primary: true
                text: qsTr("Navigate")
                onClicked: __root.start("navigate")
            }

            SheetButton {
                id: stopButton

                visible: __root.destinations.length > 0
                text: qsTr("Add stop")
                onClicked: {
                    __root.suggestStop();
                    __root.choosingStop = true;
                }
            }

            SheetButton {
                enabled: __root.action === "" && !__root.saved
                text: __root.saved ? qsTr("Saved") : qsTr("Save")
                onClicked: __root.start("save")
            }

            SheetButton {
                text: __root.copied ? qsTr("Copied") : qsTr("Copy coordinates")
                onClicked: {
                    __root.place.copyPosition();
                    __root.copied = true;
                }
            }

            SheetButton {
                Layout.columnSpan: 2
                visible: NavitController.developer
                text: qsTr("Set as position")
                onClicked: {
                    __root.route.setPosition(__root.place.coordinate);
                    __root.closed();
                }
            }

        }

        GridLayout {
            Layout.fillWidth: true
            visible: __root.choosingStop
            columns: 2
            columnSpacing: Theme.spacing
            rowSpacing: Theme.spacing

            SheetButton {
                enabled: __root.action === "" && __root.stopPosition > 0
                text: qsTr("Earlier")
                onClicked: __root.stopPosition--
            }

            SheetButton {
                enabled: __root.action === "" && __root.stopPosition < __root.destinations.length
                text: qsTr("Later")
                onClicked: __root.stopPosition++
            }

            SheetButton {
                text: qsTr("Back")
                onClicked: __root.choosingStop = false
            }

            SheetButton {
                primary: true
                text: qsTr("Add stop")
                onClicked: __root.start("addStop")
            }

        }

    }

    component Line: PlainText {
        width: parent.width
        elide: Text.ElideRight
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
    }

    component SheetButton: ThemeButton {
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        enabled: __root.action === ""
    }

}
