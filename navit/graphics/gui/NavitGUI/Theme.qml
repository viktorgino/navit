import QtQuick
pragma Singleton

/**
 * Colours and sizes of the user interface
 *
 * The colours follow the layout of the map. Text and icons in "foreground", "secondary", "disabled", "accent", "warning"
 * and "danger" can be read on "surface" and "panel", the first two also on "highlight".
 */
QtObject {
    readonly property bool dark: NavitController.dark
    //* Behind buttons, text and lists
    readonly property color surface: dark ? "#20262d" : "#ffffff"
    //* Behind several surfaces
    readonly property color panel: dark ? "#12161b" : "#d6dbe0"
    //* Behind the entry that is pressed or selected
    readonly property color highlight: dark ? "#34465c" : "#b0c4de"
    //* Around surfaces and between entries
    readonly property color border: dark ? "#6b7785" : "#4a4f55"
    //* Over everything that can't be used while something else is open
    readonly property color scrim: "#a6000000"
    //* Text and icons
    readonly property color foreground: dark ? "#e8eaed" : "#000000"
    //* Text that is less important
    readonly property color secondary: dark ? "#b0b7bf" : "#45494e"
    //* Entries that can't be used now
    readonly property color disabled: dark ? "#8f98a2" : "#555b61"
    //* What is selected or active
    readonly property color accent: dark ? "#8ab4f8" : "#0b57d0"
    //* The driver should have a look at this
    readonly property color warning: dark ? "#ffb74d" : "#8a4b00"
    //* The driver has to change something, for example the speed
    readonly property color danger: dark ? "#ff8a80" : "#b70d0d"
    //* Frame around the item that gets the keys
    readonly property color focus: dark ? "#ffd166" : "#0b57d0"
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
    //* For what the driver has to see at a glance
    readonly property int hugeTextSize: Math.round(textSize * 2.2)
    //* The smallest width and height of something that can be touched, and the height of the rows of a list
    readonly property int touchSize: bounded(12, 48, 130)
    //* Between items, and between a text and the border around it
    readonly property int spacing: bounded(1.5, 6, 16)
    //* Of the corners of drawers and lists
    readonly property int radius: bounded(2.5, 10, 28)
    readonly property int focusWidth: bounded(0.6, 2, 7)

    function bounded(millimetres, minimum, maximum) {
        return Math.round(Math.max(minimum, Math.min(maximum, millimetres * density)));
    }

}
