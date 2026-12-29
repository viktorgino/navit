import QtQuick
pragma Singleton

/**
 * Colours and sizes of the user interface
 *
 * The colours follow the layout of the map. Text and icons in "foreground", "secondary", "disabled", "accent", "positive",
 * "warning" and "danger" can be read on "surface" and "panel", the first two also on "highlight".
 */
QtObject {
    //* The language is written from right to left, so everything begins at the right edge. Items with anchors, rows and
    //* layouts do that by themselves, see LayoutMirroring in mainWindow.qml. What has an x needs this.
    readonly property bool mirrored: Qt.application.layoutDirection === Qt.RightToLeft
    //* 1 for the colours of the night and 0 for the ones of the day. A map that fades from one to the other sets it to
    //* what is between them, so that the interface changes together with it.
    property real night: NavitController.dark ? 1 : 0
    //* For what can't have a colour between day and night
    readonly property bool dark: night > 0.5
    //* Behind buttons, text and lists
    readonly property color surface: mix("#ffffff", "#20262d", night)
    //* Behind several surfaces
    readonly property color panel: mix("#d6dbe0", "#12161b", night)
    //* Behind the entry that is pressed or selected
    readonly property color highlight: mix("#b0c4de", "#34465c", night)
    //* Around surfaces and between entries
    readonly property color border: mix("#4a4f55", "#6b7785", night)
    //* Over everything that can't be used while something else is open
    readonly property color scrim: "#a6000000"
    //* Text and icons
    readonly property color foreground: mix("#000000", "#e8eaed", night)
    //* Text that is less important
    readonly property color secondary: mix("#45494e", "#b0b7bf", night)
    //* Entries that can't be used now
    readonly property color disabled: mix("#555b61", "#8f98a2", night)
    //* What is selected or active
    readonly property color accent: mix("#0b57d0", "#8ab4f8", night)
    //* The driver should have a look at this
    readonly property color warning: mix("#8a4b00", "#ffb74d", night)
    //* The driver has to change something, for example the speed
    readonly property color danger: mix("#b70d0d", "#ff8a80", night)
    //* Something is as the user wants it, for example a shop is open
    readonly property color positive: mix("#126828", "#81c995", night)
    //* Frame around the item that gets the keys
    readonly property color focus: mix("#0b57d0", "#ffd166", night)
    //* Buttons to begin and to stop something, with their text
    readonly property color positiveButton: "#126828"
    readonly property color negativeButton: "#b70d0d"
    readonly property color buttonText: "#ffffff"
    //* Pixels per millimetre. The scale factor of the system is already part of it. Can be set if the system is wrong.
    property real density: Qt.application.screens.length > 0 ? Qt.application.screens[0].pixelDensity : 4
    //* Can be read from the seat of the driver, also if the screen has a wrong or no physical size
    readonly property int textSize: bounded(2.8, 14, 34)
    readonly property int smallTextSize: Math.round(textSize * 0.85)
    readonly property int largeTextSize: Math.round(textSize * 1.6)
    //* On signs, the driver compares them with the ones beside the road
    readonly property int signTextSize: Math.round(textSize * 1.25)
    //* For what the driver has to see at a glance
    readonly property int hugeTextSize: Math.round(textSize * 2.2)
    //* The smallest width and height of something that can be touched, and the height of the rows of a list
    readonly property int touchSize: bounded(12, 48, 130)
    //* Between items, and between a text and the border around it
    readonly property int spacing: bounded(1.5, 6, 16)
    //* Of the corners of drawers and lists
    readonly property int radius: bounded(2.5, 10, 28)
    //* In millimetres, for a screen behind the steering wheel: this can be read from 80 cm
    readonly property real farTextSize: 5.2
    readonly property int focusWidth: bounded(0.6, 2, 7)

    //* The colour between two others, or one of them if "part" is 0 or 1
    function mix(from: color, to: color, part: real) : color {
        if (part <= 0 || part >= 1)
            return part <= 0 ? from : to;

        const channel = (a, b) => {
            return a + (b - a) * part;
        };
        return Qt.rgba(channel(from.r, to.r), channel(from.g, to.g), channel(from.b, to.b), 1);
    }

    //* A colour that isn't from here, like the one of a sign. White at night would dazzle the driver.
    function dimmed(color: color) : color {
        return mix(color, "#000000", night * 0.25);
    }

    //* Whether a place is open, for the "openingTone" of the lists and of PlaceController. The text says it, too.
    function openingColor(tone: string) : color {
        switch (tone) {
        case "open":
            return positive;
        case "soon":
            return warning;
        case "closed":
            return danger;
        }
        return secondary;
    }

    //* A name, or a number with its unit, that keeps its own direction in a sentence. Only for texts that are shown.
    function isolated(text) : string {
        return ShownTexts.isolated(text ?? "", mirrored);
    }

    //* Several texts in one line, without the empty ones
    function joined(parts, separator = " · ") : string {
        return ShownTexts.joined(parts, separator, mirrored);
    }

    //* The same for a line that has several items: the dot is before the text, or behind it
    function following(text) : string {
        return ShownTexts.mark(mirrored) + " · " + isolated(text);
    }

    function followed(text) : string {
        return ShownTexts.mark(mirrored) + isolated(text) + " · ";
    }

    //* The x of an item that is this far from where the reading begins in its parent
    function placed(start: real, itemWidth: real, parentWidth: real) : real {
        return mirrored ? parentWidth - start - itemWidth : start;
    }

    function bounded(millimetres, minimum, maximum) {
        return Math.round(Math.max(minimum, Math.min(maximum, millimetres * density)));
    }

}
