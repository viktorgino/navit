import NavitGUI
import QtQuick

/**
 * What the driver needs on the way, for a small screen behind the steering wheel
 *
 * There is no map, so that it needs neither a graphics card nor much time. Nothing can be used here. Everything is as
 * large as the space allows, and what matters least is left out first: the driver is further away from this screen than
 * from the one that he touches.
 */
Rectangle {
    id: __root

    property QtObject navigation: null
    property QtObject speed: null
    property QtObject alert: null
    //* The trip has started, see MainLayout. Without one there is only the street.
    property bool guiding: false
    //* Pixels per millimetre of this screen
    property real density: Theme.density
    //* What can't be used at each edge, as a part of the shorter side. A round display needs 0.15.
    property real margin: 0
    //* Of the window, if this is at its edge
    property int insetLeft: 0
    property int insetTop: 0
    property int insetRight: 0
    property int insetBottom: 0
    readonly property bool wide: content.width > content.height * 1.35
    //* Of the smallest texts. A large screen has larger ones, and on a very small one they still have to fit.
    readonly property int textSize: {
        const height = wide ? content.height : Math.min(content.height, content.width * 1.3);
        return Math.round(Math.max(12, Math.min(height * 0.11, Math.max(height * 0.075, Theme.farTextSize * density))));
    }
    readonly property bool onRoute: guiding && navigation !== null && navigation.status === NavigationState.Navigating && !navigation.routeLost
    readonly property var lanes: onRoute ? navigation.lanes : []
    readonly property bool positionKnown: navigation !== null && navigation.positionKnown
    //* Why something is missing
    readonly property string notice: {
        if (navigation === null)
            return "";

        if (guiding && navigation.routeLost)
            return navigation.routeError || qsTr("No route found");

        if (!positionKnown)
            return qsTr("Waiting for the position of the vehicle");

        if (guiding && navigation.status === NavigationState.Calculating)
            return qsTr("Calculating Route...");

        if (navigation.positionEstimated)
            return qsTr("Estimated position");

        return onRoute ? navigation.lineHint : "";
    }

    objectName: "clusterView"
    // like in mainWindow.qml, it can have a window of its own
    LayoutMirroring.enabled: Theme.mirrored
    LayoutMirroring.childrenInherit: true
    color: Theme.surface
    clip: true

    Item {
        id: content

        readonly property real edge: Math.min(parent.width, parent.height) * Math.max(0.03, __root.margin)

        // the window gets its size after everything else is there
        visible: width > 0 && height > 0
        anchors.fill: parent
        // the margins change sides with the language, the edges of the window don't
        anchors.leftMargin: edge + (Theme.mirrored ? __root.insetRight : __root.insetLeft)
        anchors.topMargin: edge + __root.insetTop
        anchors.rightMargin: edge + (Theme.mirrored ? __root.insetLeft : __root.insetRight)
        anchors.bottomMargin: edge + __root.insetBottom

        // Beside the instructions, or below them
        Item {
            id: speedArea

            readonly property real size: __root.wide ? Math.min(parent.height * 0.46, parent.width * 0.26) : Math.min(parent.height * 0.27, parent.width * 0.34)

            anchors.left: parent.left
            y: parent.height - height
            width: __root.wide ? size * 1.25 : parent.width
            height: __root.wide ? parent.height : size * 1.2

            SpeedGauge {
                id: gauge

                readonly property real size: speedArea.size

                anchors.left: parent.left
                // the sign with the limit is above it
                y: size * 0.2
                width: size
                height: size
                textSize: Math.round(size / 5.06)
                speed: __root.speed ? __root.speed.speed : 0
                speedKnown: __root.positionKnown && __root.speed !== null && __root.speed.speedKnown
                speedLimit: __root.speed ? __root.speed.limit : 0
                speedUnit: __root.speed ? __root.speed.unit : ""
                tooFast: __root.speed !== null && __root.speed.tooFast
            }

            AlertSign {
                id: alertSign

                objectName: "clusterAlert"
                visible: __root.alert !== null && __root.alert.active
                border.width: 0
                textSize: Math.min(__root.textSize, Math.round(speedArea.size * 0.15))
                // below the speed there is only what is left, and the distance needs some of it too
                signSize: __root.wide ? Math.min(speedArea.size * 0.6, (parent.height - gauge.y - gauge.height - textSize * 2.3 - 2 * Theme.spacing) / 0.94) : speedArea.size * 0.62
                x: Theme.placed(__root.wide ? (gauge.width - width) / 2 : parent.width - width, width, parent.width)
                y: __root.wide ? parent.height - height : (parent.height - height) / 2
                width: implicitWidth
                height: implicitHeight
                image: __root.alert ? __root.alert.image : ""
                distance: __root.alert ? __root.alert.distance : ""
                limit: __root.alert ? __root.alert.limit : 0
            }

        }

        // When and how far. On a narrow screen it is beside the speed, and an alert is more important if it needs the place.
        Grid {
            id: arrival

            readonly property real freeWidth: speedArea.width - gauge.width * 1.25 - __root.textSize * 0.5
            readonly property real besideAlert: freeWidth - alertSign.width - __root.textSize * 0.3
            readonly property bool fits: __root.wide || !alertSign.visible || width <= besideAlert

            objectName: "clusterArrival"
            columns: __root.wide ? 2 : 1
            columnSpacing: __root.textSize
            horizontalItemAlignment: Grid.AlignHCenter
            x: Theme.placed(__root.wide ? mainArea.start + (mainArea.width - width) / 2 : gauge.width * 1.25 + __root.textSize * 0.5 + ((alertSign.visible ? besideAlert : freeWidth) - width) / 2, width, parent.width)
            y: __root.wide ? parent.height - height : speedArea.y + gauge.y + (gauge.height - height) / 2
            visible: __root.onRoute && __root.navigation.arrivalTime !== "" && fits

            PlainText {
                id: arrivalText

                text: __root.navigation ? __root.navigation.arrivalTime : ""
                color: Theme.foreground
                font.pixelSize: Math.round(__root.textSize * 1.15)
                font.bold: true
            }

            PlainText {
                text: __root.navigation ? __root.navigation.distance : ""
                color: Theme.foreground
                font.pixelSize: arrivalText.font.pixelSize
            }

        }

        Item {
            id: mainArea

            readonly property real start: __root.wide ? speedArea.width + __root.textSize * 0.5 : 0

            x: Theme.placed(start, width, parent.width)
            width: parent.width - start
            height: (!__root.wide ? speedArea.y : arrival.visible ? arrival.y : parent.height) - __root.textSize * 0.3

            // Without a route, and also if there is none any more
            Column {
                anchors.centerIn: parent
                width: parent.width
                spacing: __root.textSize * 0.3
                visible: !__root.onRoute

                PlainText {
                    id: street

                    objectName: "clusterStreet"
                    width: parent.width
                    visible: text !== "" && __root.positionKnown
                    text: __root.navigation ? __root.navigation.currentStreet : ""
                    color: Theme.foreground
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    font.pixelSize: Math.round(__root.textSize * (__root.wide ? 1.8 : 1.3))
                }

                PlainText {
                    objectName: "clusterNotice"
                    width: parent.width
                    visible: text !== ""
                    text: __root.notice
                    color: Theme.secondary
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    maximumLineCount: Math.max(1, Math.min(3, Math.floor((mainArea.height - (street.visible ? street.height + __root.textSize * 0.3 : 0)) / (__root.textSize * 1.25))))
                    elide: Text.ElideRight
                    font.pixelSize: __root.textSize
                }

            }

            Column {
                id: guidance

                readonly property real gap: Math.round(__root.textSize * 0.3)
                //* What can be left out if there isn't enough space, the most important one first
                readonly property real freeHeight: mainArea.height - __root.textSize * (__root.wide ? 4 : 3.3)
                readonly property real afterLanes: freeHeight - (laneBar.visible ? laneBar.height + gap : 0)
                readonly property real afterThen: afterLanes - (following.visible ? following.height + gap : 0)
                //* What the things below the maneuver need
                readonly property real extraHeight: (laneBar.visible ? laneBar.height + gap : 0) + (following.visible ? following.height + gap : 0) + (routeNotice.visible ? routeNotice.height + gap : 0)

                width: parent.width
                anchors.verticalCenter: parent.verticalCenter
                visible: __root.onRoute
                spacing: gap

                Item {
                    id: maneuver

                    //* The sign gets what is left after the more important things
                    readonly property real signHeight: __root.wide ? height - distanceText.height - (__root.onRoute && __root.navigation.nextTurnBesideSign !== "" ? streetMetrics.height : 0) : height * 0.4
                    //* The arrow is beside the texts if this isn't 0, it is above them on a narrow screen
                    readonly property real textStart: __root.wide ? wideArrow + __root.textSize * 0.5 : 0
                    readonly property real wideArrow: Math.min(height, width * 0.34)
                    readonly property real textHeight: distanceText.height + (streetText.visible ? streetText.height : 0) + (roadSign.visible ? roadSign.height : 0)

                    width: parent.width
                    height: Math.min(mainArea.height - guidance.extraHeight, mainArea.height * (guidance.extraHeight > 0 ? 0.75 : 0.9))

                    Icon {
                        id: arrow

                        objectName: "clusterArrow"
                        anchors.left: parent.left
                        height: __root.wide ? parent.wideArrow : Math.min(parent.height - parent.textHeight + distanceText.height, parent.width * 0.42)
                        width: height
                        y: __root.wide ? (parent.height - height) / 2 : 0
                        source: __root.onRoute ? __root.navigation.nextTurnIcon : ""
                    }

                    PlainText {
                        id: distanceText

                        readonly property real start: arrow.width + __root.textSize * 0.5

                        objectName: "clusterDistance"
                        x: Theme.placed(start, width, parent.width)
                        width: parent.width - start
                        // the arrow depends on it, so it doesn't depend on whether the text is shrunk
                        height: Math.ceil(font.pixelSize * 1.15)
                        verticalAlignment: Text.AlignVCenter
                        y: __root.wide ? Math.max(0, (parent.height - parent.textHeight) / 2) : (arrow.height - height) / 2
                        text: __root.onRoute ? __root.navigation.nextTurnDistance : ""
                        color: Theme.foreground
                        font.bold: true
                        font.pixelSize: Math.round(Math.max(__root.textSize * 1.4, Math.min(__root.textSize * 3, parent.height * (__root.wide ? 0.38 : 0.3))))
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: __root.textSize
                    }

                    PlainText {
                        id: streetText

                        objectName: "clusterTurn"
                        x: Theme.placed(parent.textStart, width, parent.width)
                        y: __root.wide ? distanceText.y + distanceText.height : arrow.height
                        width: parent.width - parent.textStart
                        height: Math.ceil(maximumLineCount > 1 ? implicitHeight : streetMetrics.height)
                        visible: text !== ""
                        text: !__root.onRoute ? "" : roadSign.visible ? __root.navigation.nextTurnBesideSign : __root.navigation.nextTurn
                        color: Theme.foreground
                        // one line if there are other things to see, and smaller letters instead of missing ones
                        wrapMode: maximumLineCount > 1 ? Text.Wrap : Text.NoWrap
                        maximumLineCount: guidance.extraHeight > 0 || roadSign.visible ? 1 : 2
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                        font: streetMetrics.font
                        fontSizeMode: maximumLineCount > 1 ? Text.FixedSize : Text.HorizontalFit
                        minimumPixelSize: __root.textSize
                    }

                    FontMetrics {
                        id: streetMetrics

                        font.pixelSize: Math.round(__root.textSize * (__root.wide ? 1.5 : 1.25))
                    }

                    RoadSign {
                        id: roadSign

                        objectName: "clusterSign"
                        x: Theme.placed(parent.textStart, width, parent.width)
                        y: streetText.y + (streetText.visible ? streetText.height : 0)
                        sign: __root.onRoute ? __root.navigation.sign : ({
                        })
                        textSize: __root.textSize
                        maximumWidth: parent.width - parent.textStart
                        maximumHeight: parent.signHeight
                    }

                }

                LaneBar {
                    id: laneBar

                    objectName: "clusterLanes"
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: lanes.length > 0 && height <= guidance.freeHeight
                    width: implicitWidth
                    height: implicitHeight
                    border.width: 0
                    textSize: Math.round(__root.textSize * (__root.wide ? 0.8 : 0.6))
                    maximumWidth: parent.width
                    lanes: __root.lanes
                    before: __root.onRoute ? __root.navigation.lanesLeft : 0
                    after: __root.onRoute ? __root.navigation.lanesRight : 0
                }

                Row {
                    id: following

                    objectName: "clusterThen"
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: __root.onRoute && __root.navigation.thenIcon.toString() !== "" && height <= guidance.afterLanes
                    spacing: __root.textSize * 0.4

                    PlainText {
                        anchors.verticalCenter: parent.verticalCenter
                        //: Before the picture of the maneuver that follows at once
                        text: qsTr("then")
                        color: Theme.foreground
                        font.pixelSize: __root.textSize
                    }

                    Icon {
                        width: height
                        height: Math.round(__root.textSize * 1.8)
                        source: __root.navigation ? __root.navigation.thenIcon : ""
                    }

                }

                PlainText {
                    id: routeNotice

                    objectName: "clusterRouteNotice"
                    width: parent.width
                    visible: text !== "" && height <= guidance.afterThen
                    text: __root.onRoute ? __root.notice : ""
                    color: Theme.secondary
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    font.pixelSize: __root.textSize
                    fontSizeMode: Text.HorizontalFit
                    minimumPixelSize: Math.round(__root.textSize * 0.8)
                }

            }

        }

    }

}
