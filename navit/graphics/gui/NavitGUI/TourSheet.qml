import NavitGUI
import QtQuick
import QtQuick.Layouts

/**
 * The files with places, routes and tracks, beside the map that shows what is in them. See TourController.
 *
 * It isn't there while driving.
 */
Rectangle {
    id: __root

    required property TourController tours
    readonly property int page: tours.page
    //* What the user has chosen in the file
    readonly property var entry: page === TourController.Content && tours.entries[tours.current] || ({
    })
    //* Where he wants to write
    property int folder: 0

    color: Theme.panel
    radius: Theme.radius
    border.color: Theme.border
    border.width: 1
    // The second tap of a double tap isn't for what is there now
    onPageChanged: settling.restart()

    KeyScope {
        page: __root.page
        movesMap: true
        onBackRequested: header.backRequested()
    }

    // A tap beside the buttons isn't for the map
    Blocker {
    }

    PageHeader {
        id: header

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Theme.spacing
        title: {
            switch (__root.page) {
            case TourController.Files:
                return qsTr("Routes and Tracks");
            case TourController.Export:
                return qsTr("Write a File");
            default:
                return __root.tours.title;
            }
        }
        onBackRequested: {
            if (__root.page === TourController.Export)
                __root.tours.showFiles();
            else
                __root.tours.goBack();
        }
        onCloseRequested: __root.tours.close()
    }

    ColumnLayout {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        anchors.margins: Theme.spacing
        spacing: Theme.spacing

        // How far it is with a large file. It can be left with the button at the top.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: __root.page === TourController.Reading
            spacing: Theme.spacing

            Item {
                Layout.fillHeight: true
            }

            Note {
                text: qsTr("The file is read ... %1 %").arg(__root.tours.percent)
                horizontalAlignment: Text.AlignHCenter
            }

            ThemeButton {
                Layout.fillWidth: true
                text: qsTr("Cancel")
                onClicked: __root.tours.goBack()
            }

            Item {
                Layout.fillHeight: true
            }

        }

        Note {
            objectName: "tourProblem"
            visible: text !== "" && [TourController.Content, TourController.Nothing].includes(__root.page)
            text: __root.tours.problem
            color: Theme.warning
            font.bold: true
        }

        ListView {
            id: list

            objectName: "tourList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: __root.page !== TourController.Reading
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            spacing: 1
            model: {
                switch (__root.page) {
                case TourController.Files:
                    return __root.tours.files;
                case TourController.Content:
                    return __root.tours.entries;
                case TourController.Export:
                    return __root.tours.folders;
                default:
                    return [];
                }
            }

            PlaceDetails.ScrollMark {
                objectName: "scrollMark"
                view: list
                visible: list.contentHeight > list.height + 1
            }

            // Nothing is there, or not yet
            Note {
                anchors.centerIn: parent
                width: parent.width - 2 * Theme.spacing
                horizontalAlignment: Text.AlignHCenter
                visible: list.count === 0 && text !== ""
                text: {
                    if (__root.tours.searching)
                        return qsTr("Navit looks for files ...");

                    if (__root.page === TourController.Files)
                        return qsTr("There are no GPX, KML or KMZ files on a USB stick or in your downloads and documents");

                    return __root.page === TourController.Export ? qsTr("Plug in a USB stick to write a file") : "";
                }
            }

            // As wide as the list, which puts each row at x = 0 whatever that is bound to
            delegate: Item {
                id: line

                required property int index
                required property var modelData

                width: list.width
                height: choice.height

                Choice {
                    id: choice

                    anchors.left: parent.left
                    width: list.width - Theme.spacing
                    name: line.modelData.name
                    detail: line.modelData.detail || line.modelData.folder || ""
                    chosen: __root.page === TourController.Content ? line.index === __root.tours.current : __root.page === TourController.Export && line.index === __root.folder
                    icon: {
                        if (__root.page === TourController.Export)
                            return "assets/ionicons/md-folder.svg";

                        if (line.modelData.kind === "places")
                            return "assets/ionicons/md-bookmark.svg";

                        return __root.page === TourController.Files ? "assets/ionicons/md-document.svg" : "assets/ionicons/md-map.svg";
                    }
                    onClicked: {
                        if (__root.page === TourController.Files)
                            __root.tours.openFile(line.modelData.path);
                        else if (__root.page === TourController.Content)
                            __root.tours.current = line.index;
                        else
                            __root.folder = line.index;
                    }
                }

            }

        }

        Note {
            objectName: "tourMessage"
            visible: text !== ""
            text: __root.tours.message
            color: __root.tours.messageIsProblem ? Theme.warning : Theme.foreground
            font.bold: true
        }

        // What the user has to know before he gives such a file away
        Note {
            objectName: "tourNotice"
            visible: text !== "" && __root.page === TourController.Export
            text: __root.tours.exports.filter((entry) => {
                return entry.notice;
            }).map((entry) => {
                return Theme.joined([entry.name, entry.notice], ": ");
            }).join("\n")
            color: Theme.secondary
        }

        // One below the other, the texts are long in some languages
        Repeater {
            model: __root.page === TourController.Export ? __root.tours.exports : []

            ThemeButton {
                required property var modelData

                objectName: "export-" + modelData.kind
                Layout.fillWidth: true
                enabled: !__root.tours.busy && __root.folder < __root.tours.folders.length
                text: Theme.joined([modelData.name, modelData.detail || ""])
                onClicked: __root.tours.write(modelData.kind, __root.tours.folders[__root.folder].path)
            }

        }

        ThemeButton {
            objectName: "followTour"
            Layout.fillWidth: true
            visible: !!__root.entry.canFollow
            enabled: !__root.tours.busy
            primary: true
            text: qsTr("Follow as it is")
            onClicked: __root.tours.follow(__root.tours.current)
        }

        ThemeButton {
            objectName: "calculateTour"
            Layout.fillWidth: true
            visible: !!__root.entry.canCalculate
            enabled: !__root.tours.busy
            primary: !__root.entry.canFollow
            text: qsTr("Calculate a route")
            onClicked: __root.tours.calculate(__root.tours.current)
        }

        ThemeButton {
            objectName: "saveTourPlaces"
            Layout.fillWidth: true
            visible: __root.entry.kind === "places"
            enabled: !__root.tours.busy
            primary: true
            text: qsTr("Save the places as favourites")
            onClicked: __root.tours.savePlaces()
        }

        ThemeButton {
            objectName: "writeTour"
            Layout.fillWidth: true
            visible: __root.page === TourController.Files
            text: qsTr("Write a file")
            onClicked: __root.tours.showExport()
        }

    }

    Blocker {
        objectName: "tourSettling"
        momentary: true
        visible: settling.running
    }

    Timer {
        id: settling

        interval: 400
    }

    component Note: PlainText {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        maximumLineCount: 5
        elide: Text.ElideRight
        color: Theme.foreground
        font.pixelSize: Theme.smallTextSize
    }

    component Choice: Rectangle {
        id: row

        required property string name
        required property string detail
        required property bool chosen
        required property url icon

        signal clicked()

        height: Theme.touchSize
        radius: Theme.radius / 2
        color: area.pressed ? Theme.highlight : Theme.surface
        border.width: chosen ? Theme.focusWidth : 0
        border.color: Theme.accent

        MouseArea {
            id: area

            anchors.fill: parent
            onClicked: row.clicked()
        }

        Icon {
            id: rowIcon

            anchors.left: parent.left
            anchors.leftMargin: Theme.spacing
            anchors.verticalCenter: parent.verticalCenter
            width: Theme.touchSize * 0.4
            height: width
            source: row.icon
            color: Theme.foreground
        }

        Column {
            anchors.left: rowIcon.right
            anchors.leftMargin: Theme.spacing
            anchors.right: parent.right
            anchors.rightMargin: Theme.spacing
            anchors.verticalCenter: parent.verticalCenter

            PlainText {
                width: parent.width
                elide: Text.ElideRight
                text: row.name
                color: Theme.foreground
                font.pixelSize: Theme.textSize
                font.bold: true
            }

            PlainText {
                width: parent.width
                elide: Text.ElideRight
                visible: text !== ""
                text: row.detail
                color: Theme.secondary
                font.pixelSize: Theme.smallTextSize
            }

        }

    }

}
