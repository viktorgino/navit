#include "core/shown_text.h"

#include <algorithm>

/** What is behind it has the direction of its own first letter, like in a line of its own */
static constexpr QChar first_strong_isolate(0x2068);
static constexpr QChar pop_isolate(0x2069);
static constexpr QChar right_to_left_mark(0x200f);

static bool has_right_to_left(const QString &text) {
    return std::ranges::any_of(text.toUcs4(), [](uint c) {
        const QChar::Direction direction = QChar::direction(static_cast<char32_t>(c));
        return direction == QChar::DirR || direction == QChar::DirAL;
    });
}

QString ShownText::isolated(const QString &text, bool is_right_to_left) {
    if (text.isEmpty() || (!is_right_to_left && !has_right_to_left(text))) return text;
    return first_strong_isolate + text + pop_isolate;
}

QString ShownText::joined(const QStringList &parts, const QString &separator, bool is_right_to_left) {
    QStringList shown = parts;
    shown.removeAll(QString());
    /* a single one is like any other text, also with the full stop at its end */
    if (shown.size() < 2) return shown.value(0);
    for (QString &part : shown) part = isolated(part, is_right_to_left);
    return mark(is_right_to_left) + shown.join(separator);
}

QString ShownText::address(const QStringList &parts, bool is_right_to_left) {
    const QString separator = QStringLiteral(", ");
    QStringList shown = parts;
    shown.removeAll(QString());
    const QString text = shown.join(separator);
    return has_right_to_left(text) ? joined(shown, separator, is_right_to_left) : text;
}

QString ShownText::withUsualDigits(QString text) {
    for (QChar &c : text) {
        const bool is_arabic = (c >= QChar(0x0660) && c <= QChar(0x0669)) || (c >= QChar(0x06f0) && c <= QChar(0x06f9));
        if (is_arabic) c = QChar(u'0' + c.digitValue());
        if (c == QChar(0x066b)) c = u'.';
        if (c == QChar(0x066c)) c = u',';
    }
    return text;
}

QString ShownText::mark(bool is_right_to_left) { return is_right_to_left ? QString(right_to_left_mark) : QString(); }
