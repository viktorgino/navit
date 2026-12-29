import QtQuick

/**
 * A text that is shown as it is. All texts of the interface use it, see TestScreens::usesPlainText().
 *
 * Text looks for HTML by default. A name with "<b>" would be bold then, and one with "<img>" would load a picture from
 * the network. Names come from maps and files that others have made.
 *
 * "Left" is where the reading begins, so it is the right edge for a language like Arabic. All texts begin there, whatever
 * letters they have: Text would put a Hebrew name into an English list at the other edge.
 */
Text {
    horizontalAlignment: Text.AlignLeft
    textFormat: Text.PlainText
}
