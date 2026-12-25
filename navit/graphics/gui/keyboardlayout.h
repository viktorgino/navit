#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

/**
 * @brief Which keys the on-screen keyboard has, and where they are
 *
 * Each layout is a file "navit_keyboard_<name>.json", see docs/configuration/keyboard.rst. All that an alphabet needs
 * is in its file.
 */
struct KeyboardLayout {
    enum class Action { Type, ChangePage, Backspace, Enter, Hide };

    struct Key {
        Action action = Action::Type;
        QString text;  /**< What it types, more than one character is possible */
        QString label; /**< What is written on it, empty if it has an icon or nothing */
        int page = 0;  /**< The page that it opens */
        int row = 0;
        double left = 0; /**< The width of a usual key is 1. The rows are centered. */
        double width = 1;
    };
    struct Page {
        QString name;
        bool numbers = false; /**< It is the first one for a field that asks for numbers */
        int rows = 0;
        double columns = 0; /**< The width of the widest row */
        std::vector<Key> keys;
    };

    QString name;
    QStringList languages;   /**< For which ones it is the default, like "fr" or "fr_CA" */
    std::vector<Page> pages; /**< The first one is there at the beginning. Empty if there is no layout. */

    /** @param error Gets what is wrong if there is no result */
    static std::optional<KeyboardLayout> parse(const QByteArray &json, QString *error);

    /**
     * @brief Find the layout to use
     *
     * There always is one: QWERTY is a part of the program, and replaces what can't be read. A message tells about it.
     *
     * @param name from navit.json, "auto" for the one of the language
     * @param language of the user interface, like "de_CH", empty for English
     */
    static KeyboardLayout load(const QString &name, const QString &language);
};
