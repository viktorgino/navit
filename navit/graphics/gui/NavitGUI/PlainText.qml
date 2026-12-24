import QtQuick

/**
 * A text that is shown as it is. All texts of the interface use it, see TestScreens::usesPlainText().
 *
 * Text looks for HTML by default. A name with "<b>" would be bold then, and one with "<img>" would load a picture from
 * the network. Names come from maps and files that others have made.
 */
Text {
    textFormat: Text.PlainText
}
