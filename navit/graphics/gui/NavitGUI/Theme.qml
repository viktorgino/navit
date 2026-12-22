import QtQuick
pragma Singleton

/**
 * Colours and sizes of the user interface
 *
 * The colours follow the layout of the map. The icons are black, so that the areas behind them are only dimmed at night.
 */
QtObject {
    readonly property bool dark: NavitController.dark
    //* Behind buttons, text and lists
    readonly property color surface: dark ? "#8f959c" : "#ffffff"
    //* Behind several surfaces
    readonly property color panel: dark ? "#6f757c" : "#a4a4a4"
    readonly property color border: dark ? "#4a4f55" : "#a6a6a6"
    readonly property color foreground: "#000000"
    //* Pixels per millimetre. The scale factor of the system is already part of it. Can be set if the system is wrong.
    property real density: Qt.application.screens.length > 0 ? Qt.application.screens[0].pixelDensity : 4
    //* Can be read from the seat of the driver, also if the screen has a wrong or no physical size
    readonly property int textSize: bounded(2.8, 14, 34)
    readonly property int smallTextSize: Math.round(textSize * 0.85)
    readonly property int largeTextSize: Math.round(textSize * 1.6)
    //* Height of something that can be touched
    readonly property int rowHeight: bounded(9, 40, 90)

    function bounded(millimetres, minimum, maximum) {
        return Math.round(Math.max(minimum, Math.min(maximum, millimetres * density)));
    }

}
