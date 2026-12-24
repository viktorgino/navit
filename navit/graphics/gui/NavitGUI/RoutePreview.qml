import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * The routes that the driver can choose before the start, and what they should avoid
 *
 * There is always enough space for all routes with their notices, so that nothing moves when the first one is there and
 * the others follow, or when they are calculated again. The second page has the switches.
 */
Rectangle {
    id: __root

    required property NavitAlternativesModel routes
    required property RouteController route
    //* See NavigationState
    property int status: NavigationState.Idle
    //* With the route that is chosen
    property string timeLeft: ""
    property string distanceLeft: ""
    property string arrivalTime: ""
    //* The route is the one of the last maps, see NavigationState
    property bool outdated: false
    //* The vehicle has left the route, and there is no other one, see NavigationState
    property bool lost: false
    //* Why there is no route, if it is known
    property string error: ""
    //* Nothing has started yet, so that the route isn't needed any more if the driver goes back
    property bool newTrip: false
    //* The destination was chosen in a list, and the driver can go back to it
    property bool canGoBack: false
    property bool choosingOptions: false
    readonly property var destinations: route.destinations
    readonly property string destination: destinations[destinations.length - 1] ?? ""
    readonly property bool calculating: routes.calculating || status === NavigationState.Calculating || status === NavigationState.Recalculating
    readonly property bool notFound: routes.count === 0 && !calculating && status === NavigationState.NoRoute
    //* What to show instead of the routes
    readonly property string message: {
        if (routes.count > 0)
            return "";

        if (calculating)
            return qsTr("Calculating Route...");

        if (notFound)
            return error || qsTr("No route found");

        return status === NavigationState.WaitingForPosition ? qsTr("Waiting for the position of the vehicle") : "";
    }
    //* What the driver should know about the routes
    readonly property string hint: {
        if (calculating)
            return "";

        if (lost)
            return qsTr("No route from here");

        return outdated ? qsTr("No route found on the new maps") : "";
    }

    signal started()
    //* Go back without starting
    signal closed()
    signal poisRequested()

    //* Not right after there are other routes: the finger was already on its way to the last ones
    function choose(row) {
        if (!settling.running)
            routes.select(row);

    }

    //* The map also moves when there is one more route, but the rows don't
    function chooseOnMap(row) {
        if (!mapSettling.running)
            choose(row);

    }

    implicitWidth: Theme.touchSize * 6
    implicitHeight: Math.max(routesPage.implicitHeight, optionsPage.implicitHeight) + Theme.spacing * 2
    color: Theme.panel
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1

    NavitRouteOptionsModel {
        id: options

        navit: NavitController
    }

    Timer {
        id: settling

        interval: 400
    }

    Timer {
        id: mapSettling

        interval: settling.interval
    }

    Connections {
        function onModelReset() {
            settling.restart();
        }

        // the vehicle has passed the place where it turns off, and the next ones have moved up
        function onRowsRemoved() {
            settling.restart();
        }

        function onRowsInserted() {
            mapSettling.restart();
        }

        target: __root.routes
    }

    // Nothing gets to the map behind it
    MouseArea {
        anchors.fill: parent
        onWheel: {
        }
    }

    ColumnLayout {
        id: routesPage

        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing
        visible: !__root.choosingOptions

        Column {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacing
            Layout.rightMargin: Theme.spacing

            PlainText {
                width: parent.width
                height: Math.ceil(boldMetrics.lineSpacing) * 2
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: __root.destination
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            SmallText {
                readonly property int stops: __root.destinations.length - 1

                width: parent.width
                height: smallMetrics.height
                color: __root.hint ? Theme.warning : Theme.secondary
                text: {
                    const parts = [];
                    if (stops > 0)
                        parts.push(stops === 1 ? qsTr("1 stop") : qsTr("%1 stops").arg(stops));

                    if (__root.calculating && __root.routes.count > 0)
                        parts.push(qsTr("Calculating Route..."));
                    else if (__root.hint)
                        parts.push(__root.hint);
                    else if (__root.arrivalTime !== "" && !__root.message)
                        parts.push(qsTr("Arrival at %1").arg(__root.arrivalTime));
                    return parts.join(" · ");
                }
            }

        }

        ListView {
            id: list

            readonly property real wantedRowHeight: largeMetrics.height + smallMetrics.height * 2 + Theme.spacing * 1.5
            readonly property real rowHeight: Math.max(Theme.touchSize, Math.min(wantedRowHeight, Math.floor(height / 3)))

            objectName: "routeList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: wantedRowHeight * 3
            clip: true
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            model: __root.routes

            PlainText {
                anchors.fill: parent
                anchors.margins: Theme.spacing
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: __root.message
                color: __root.notFound ? Theme.danger : Theme.foreground
                font.pixelSize: Theme.largeTextSize
                fontSizeMode: Text.Fit
                minimumPixelSize: Theme.textSize
            }

            delegate: RouteRow {
                width: ListView.view.width
                height: list.rowHeight
                // the last ones can still be used while the next ones are calculated
                outdated: __root.calculating
                onClicked: __root.choose(index)
            }

        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            ThemeButton {
                objectName: "optionsButton"
                Layout.fillWidth: true
                text: options.activeCount > 0 ? qsTr("Avoid (%1)").arg(options.activeCount) : qsTr("Avoid...")
                onClicked: __root.choosingOptions = true
            }

            ThemeButton {
                icon: "assets/ionicons/md-pin.svg"
                onClicked: __root.poisRequested()
            }

            ThemeButton {
                enabled: !__root.route.destinationSaved && __root.destination !== ""
                icon: __root.route.destinationSaved ? "assets/ionicons/md-checkmark.svg" : "assets/ionicons/md-bookmark.svg"
                onClicked: __root.route.saveDestination()
            }

        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: __root.canGoBack ? qsTr("Back") : __root.newTrip ? qsTr("Cancel") : qsTr("Close")
                onClicked: __root.closed()
            }

            ThemeButton {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                primary: true
                enabled: !__root.notFound && __root.destinations.length > 0
                text: qsTr("Start")
                onClicked: __root.started()
            }

        }

    }

    ColumnLayout {
        id: optionsPage

        anchors.fill: parent
        anchors.margins: Theme.spacing
        spacing: Theme.spacing
        visible: __root.choosingOptions

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            ThemeButton {
                objectName: "optionsBack"
                icon: "assets/ionicons/md-arrow-back.svg"
                onClicked: __root.choosingOptions = false
            }

            Column {
                Layout.fillWidth: true

                PlainText {
                    width: parent.width
                    elide: Text.ElideRight
                    text: qsTr("Route Options")
                    color: Theme.foreground
                    font.pixelSize: Theme.textSize
                    font.bold: true
                }

                // what a switch has changed
                SmallText {
                    width: parent.width
                    height: smallMetrics.height
                    text: {
                        if (__root.calculating)
                            return qsTr("Calculating Route...");

                        return __root.message || __root.hint || __root.timeLeft + " · " + __root.distanceLeft;
                    }
                }

            }

        }

        ListView {
            id: switches

            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Theme.touchSize * 5
            clip: true
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            model: options

            delegate: SwitchRow {
                width: ListView.view.width
                height: Theme.touchSize
                last: index === switches.count - 1
                onClicked: options.select(index)
            }

        }

    }

    FontMetrics {
        id: boldMetrics

        font.pixelSize: Theme.textSize
        font.bold: true
    }

    FontMetrics {
        id: largeMetrics

        font.pixelSize: Theme.largeTextSize
    }

    FontMetrics {
        id: smallMetrics

        font.pixelSize: Theme.smallTextSize
    }

    component SmallText: PlainText {
        elide: Text.ElideRight
        color: Theme.secondary
        font.pixelSize: Theme.smallTextSize
    }

    component RouteRow: Item {
        id: row

        required property int index
        required property string time
        required property string distance
        required property string timeDifference
        required property string distanceDifference
        required property var notices
        required property bool unwanted
        required property bool current
        property bool outdated: false
        readonly property color textColor: outdated ? Theme.disabled : Theme.foreground

        signal clicked()

        Rectangle {
            anchors.fill: parent
            anchors.bottomMargin: Theme.spacing / 2
            radius: Theme.radius
            color: rowArea.pressed ? Theme.highlight : Theme.surface
            border.color: row.current ? Theme.accent : Theme.border
            border.width: row.current ? Theme.focusWidth : 1
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacing
            anchors.rightMargin: Theme.spacing * 1.5
            anchors.bottomMargin: Theme.spacing / 2
            spacing: Theme.spacing

            Icon {
                Layout.preferredWidth: Theme.largeTextSize
                Layout.preferredHeight: Theme.largeTextSize
                source: row.current ? "assets/ionicons/md-radio-button-on.svg" : "assets/ionicons/md-radio-button-off.svg"
                color: row.current ? Theme.accent : Theme.secondary
            }

            Column {
                Layout.fillWidth: true

                RowLayout {
                    width: parent.width
                    spacing: Theme.spacing

                    PlainText {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: row.time
                        color: row.textColor
                        font.pixelSize: Theme.largeTextSize
                    }

                    PlainText {
                        text: row.distance
                        color: row.textColor
                        font.pixelSize: Theme.textSize
                    }

                }

                RowLayout {
                    width: parent.width
                    spacing: Theme.spacing
                    visible: row.notices.length > 0 || difference.text !== ""

                    SmallText {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        wrapMode: Text.Wrap
                        maximumLineCount: row.height >= list.wantedRowHeight - 1 ? 2 : 1
                        text: row.notices.join(", ")
                        color: row.unwanted ? Theme.warning : Theme.secondary
                    }

                    SmallText {
                        id: difference

                        Layout.alignment: Qt.AlignTop
                        text: [row.timeDifference, row.distanceDifference].filter((part) => {
                            return part !== "";
                        }).join(" · ")
                    }

                }

            }

        }

        MouseArea {
            id: rowArea

            anchors.fill: parent
            onClicked: row.clicked()
        }

    }

    component SwitchRow: Rectangle {
        id: option

        required property int index
        required property string name
        required property bool active
        property bool last: false

        signal clicked()

        color: optionArea.pressed ? Theme.highlight : Theme.surface

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            visible: !option.last
            color: Theme.border
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacing * 1.5
            anchors.rightMargin: Theme.spacing * 1.5
            spacing: Theme.spacing

            PlainText {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: option.name
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
            }

            Rectangle {
                Layout.preferredWidth: height * 1.8
                Layout.preferredHeight: Theme.touchSize * 0.45
                radius: height / 2
                color: option.active ? Theme.accent : Theme.panel
                border.color: option.active ? Theme.accent : Theme.secondary
                border.width: Math.max(1, Theme.focusWidth / 2)

                Rectangle {
                    readonly property real margin: parent.height * 0.18

                    x: option.active ? parent.width - width - margin : margin
                    anchors.verticalCenter: parent.verticalCenter
                    height: parent.height - 2 * margin
                    width: height
                    radius: height / 2
                    color: option.active ? Theme.surface : Theme.secondary

                    Behavior on x {
                        NumberAnimation {
                            duration: 100
                        }

                    }

                }

            }

        }

        MouseArea {
            id: optionArea

            anchors.fill: parent
            onClicked: option.clicked()
        }

    }

}
