import NavitGUI
import QtQuick

/**
 * The keys of OnScreenKeyboard, for fingers
 *
 * A letter is typed when its key is touched and not when it is released, so nothing gets lost or changes its place if
 * somebody types with two fingers, or if a finger slides. That is why there is one area for all keys: it knows each
 * finger, and also takes the closest key for one that hits the space beside them.
 */
Rectangle {
    id: __root

    readonly property var pages: OnScreenKeyboard.pages
    //* The page of the layout that is there now
    property int page: 0
    //* A house number is typed, for example
    readonly property bool numbers: {
        const hints = Qt.ImhDigitsOnly | Qt.ImhFormattedNumbersOnly | Qt.ImhPreferNumbers | Qt.ImhDialableCharactersOnly;
        const field = OnScreenKeyboard.field;
        return field !== null && (field["inputMethodHints"] & hints) !== 0;
    }
    //* What the user still has to see needs the rest
    required property real maximumHeight
    //* The same for all pages, so that nothing moves
    readonly property int rows: pages.reduce((most, page) => {
        return Math.max(most, page.rows);
    }, 1)
    //* The keys that are touched now, by the number of the finger
    property var held: ({
    })

    //* The key to close it was touched, so there is something else below the finger now
    signal closed()

    function begin() {
        const first = pages.findIndex((page) => {
            return page.numbers;
        });
        page = numbers && first >= 0 ? first : 0;
    }

    //* The key below a finger, or the closest one in the same row
    function keyAt(x, y) {
        const keys = pageRepeater.itemAt(page).keys;
        const row = Math.max(0, Math.min(pages[page].rows - 1, Math.floor(y / height * pages[page].rows)));
        let ret = null;
        let closest = Infinity;
        for (let i = 0; i < keys.count; i++) {
            const key = keys.itemAt(i);
            const distance = Math.max(key.x - x, x - key.x - key.width);
            if (key.row === row && distance < closest) {
                closest = distance;
                ret = key;
            }
        }
        return ret;
    }

    function press(finger, x, y) {
        const key = keyAt(x, y);
        if (key === null)
            return ;

        held[finger] = key;
        key.fingers++;
        key.wasHit();
        switch (key.action) {
        case "page":
            page = key.modelData.page;
            break;
        case "backspace":
            OnScreenKeyboard.backspace();
            repeater.begin();
            break;
        case "":
            OnScreenKeyboard.type(key.text);
        }
    }

    //* @return the key that the finger was on, null if there was none
    function forget(finger) {
        const key = held[finger];
        if (!key)
            return null;

        delete held[finger];
        key.fingers--;
        if (key.action === "backspace" && key.fingers === 0)
            repeater.stop();

        return key;
    }

    /**
     * The keys that can close the keyboard only do it now. What is behind it would get the finger otherwise, and the
     * map would open a place there.
     */
    function release(finger) {
        const key = forget(finger);
        if (key === null)
            return ;

        if (key.action === "enter") {
            OnScreenKeyboard.enter();
        } else if (key.action === "hide") {
            OnScreenKeyboard.hide();
            closed();
        }
    }

    height: rows * Math.min(Theme.touchSize, maximumHeight / rows)
    visible: OnScreenKeyboard.shown
    color: Theme.panel
    onNumbersChanged: begin()
    onVisibleChanged: {
        // the fingers aren't on the keys any more, whatever they do now
        for (const finger in held) forget(finger)
        if (visible)
            begin();

    }

    KeyScope {
        page: __root.page
        onBackRequested: {
            OnScreenKeyboard.hide();
            __root.closed();
        }
    }

    // Nobody has to touch the key again and again
    Timer {
        id: repeater

        function begin() {
            interval = 400;
            restart();
        }

        repeat: true
        onTriggered: {
            interval = 70;
            OnScreenKeyboard.backspace(true);
        }
    }

    Rectangle {
        width: parent.width
        height: 1
        color: Theme.border
    }

    MultiPointTouchArea {
        anchors.fill: parent
        maximumTouchPoints: 10
        onPressed: (points) => {
            for (const point of points) __root.press(point.pointId, point.x, point.y)
        }
        onReleased: (points) => {
            for (const point of points) __root.release(point.pointId)
        }
        onCanceled: (points) => {
            for (const point of points) __root.forget(point.pointId)
        }
    }

    Repeater {
        id: pageRepeater

        model: __root.pages

        Item {
            id: pageItem

            required property int index
            required property var modelData
            readonly property alias keys: keyRepeater
            readonly property real unit: width / modelData.columns

            anchors.fill: parent
            visible: index === __root.page

            Repeater {
                id: keyRepeater

                model: pageItem.modelData.keys

                Key {
                    x: modelData.left * pageItem.unit
                    y: row * height
                    width: modelData.width * pageItem.unit
                    height: pageItem.height / pageItem.modelData.rows
                }

            }

        }

    }

    component Key: Item {
        id: key

        required property var modelData
        readonly property int row: modelData.row
        readonly property string action: modelData.action
        readonly property string text: modelData.text
        //* How many of them are on it
        property int fingers: 0
        //* A short tap has to be seen as well
        readonly property bool isHit: fingers > 0 || linger.running
        //* For KeyNavigator, there is only one area for all of them
        readonly property bool isKey: true

        function wasHit() {
            linger.restart();
        }

        objectName: "key"
        // the letter is in front of the other keys
        z: isHit ? 1 : 0

        Timer {
            id: linger

            interval: 100
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: Theme.spacing / 4
            radius: Theme.radius / 2
            color: key.isHit ? Theme.highlight : key.action === "" ? Theme.surface : Theme.panel
            border.color: Theme.border
            border.width: 1

            PlainText {
                anchors.fill: parent
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: key.modelData.label
                color: Theme.foreground
                font.pixelSize: Theme.largeTextSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
            }

            Icon {
                anchors.centerIn: parent
                width: height
                height: Math.min(Theme.touchSize, parent.height) * 0.5
                visible: key.modelData.label === ""
                source: {
                    switch (key.action) {
                    case "backspace":
                        return "assets/ionicons/md-backspace.svg";
                    case "enter":
                        return "assets/ionicons/md-search.svg";
                    case "hide":
                        return "assets/ionicons/ios-arrow-down.svg";
                    default:
                        return "";
                    }
                }
                color: Theme.foreground
            }

        }

        // The finger is in front of the key
        Rectangle {
            objectName: "hitKey"
            visible: key.isHit && key.action === "" && key.modelData.label.trim() !== ""
            width: parent.width
            height: parent.height
            y: -height
            radius: Theme.radius / 2
            color: Theme.surface
            border.color: Theme.accent
            border.width: Theme.focusWidth

            PlainText {
                anchors.fill: parent
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: key.modelData.label
                color: Theme.foreground
                font.pixelSize: Theme.hugeTextSize
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: Theme.smallTextSize
            }

        }

    }

}
