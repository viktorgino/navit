#include "keyboardlayout.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "core/logging.h"
#include "runtime_paths.h"

namespace {

/* What is beyond these limits isn't a keyboard, and nobody could hit the keys */
constexpr qint64 max_file_size = 100'000;
constexpr int max_pages = 10;
constexpr int max_rows = 6;
constexpr int max_keys = 20;
constexpr double min_width = 0.5;
constexpr double max_width = 10;
constexpr int max_text = 8;

using Layout = KeyboardLayout;

/** @return Nothing if the width makes no sense */
std::optional<double> readWidth(const QJsonValue &value) {
    const double ret = value.toDouble(value.isUndefined() ? 1 : 0);
    if (!(ret >= min_width && ret <= max_width)) return {};
    return ret;
}

/** @param pages The names of all pages */
std::optional<Layout::Key> readKey(const QJsonValue &value, const QStringList &pages) {
    Layout::Key ret;
    if (value.isString()) {
        ret.text = ret.label = value.toString();
        return ret.text.isEmpty() || ret.text.size() > max_text ? std::nullopt : std::optional(ret);
    }
    const QJsonObject object = value.toObject();
    const std::optional<double> width = readWidth(object[QLatin1String("width")]);
    if (!width) return {};
    ret.width = *width;
    ret.text = object[QLatin1String("text")].toString();
    ret.label = object[QLatin1String("label")].toString(ret.text);
    const QString page = object[QLatin1String("page")].toString(), action = object[QLatin1String("action")].toString();
    /* it does exactly one thing */
    if (int(!ret.text.isEmpty()) + int(!page.isEmpty()) + int(!action.isEmpty()) != 1) return {};
    if (ret.text.size() > max_text || ret.label.size() > max_text) return {};
    if (!page.isEmpty()) {
        ret.action = Layout::Action::ChangePage;
        ret.page = int(pages.indexOf(page));
        if (ret.page < 0 || ret.label.isEmpty()) return {};
    }
    else if (!action.isEmpty()) {
        static const QHash<QString, Layout::Action> actions = {
            {QStringLiteral("backspace"), Layout::Action::Backspace},
            {QStringLiteral("enter"), Layout::Action::Enter},
            {QStringLiteral("hide"), Layout::Action::Hide}};
        const auto found = actions.constFind(action);
        if (found == actions.cend()) return {};
        ret.action = *found;
    }
    return ret;
}

/**
 * @brief Add the keys of a row to a page, beginning at the left edge
 *
 * @return The width of the row, nothing if it can't be used
 */
std::optional<double> readRow(Layout::Page &page, const QJsonArray &row, const QStringList &pages) {
    if (row.size() > max_keys) return {};
    const std::size_t first = page.keys.size();
    double width = 0;
    for (const QJsonValue &value : row) {
        const QJsonValue gap = value[QLatin1String("gap")];
        if (!gap.isUndefined()) {
            const std::optional<double> space = readWidth(gap);
            if (!space) return {};
            width += *space;
            continue;
        }
        std::optional<Layout::Key> key = readKey(value, pages);
        if (!key) return {};
        key->row = page.rows;
        key->left = width;
        width += key->width;
        page.keys.push_back(std::move(*key));
    }
    if (page.keys.size() == first) return {};
    page.rows++;
    return width;
}

std::optional<Layout> read(const QString &path) {
    QFile file(path);
    QString error;
    if (file.open(QIODevice::ReadOnly)) {
        std::optional<Layout> ret = Layout::parse(file.read(max_file_size), &error);
        if (ret) return ret;
    }
    else {
        error = file.errorString();
    }
    qCWarning(lcGui, "the keyboard layout %s can't be used: %s", qUtf8Printable(path), qUtf8Printable(error));
    return {};
}

}  // namespace

std::optional<KeyboardLayout> KeyboardLayout::parse(const QByteArray &json, QString *error) {
    const auto fail = [error](const QString &text) {
        if (error) *error = text;
        return std::nullopt;
    };
    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse_error);
    if (parse_error.error != QJsonParseError::NoError)
        return fail(QStringLiteral("%1 at character %2").arg(parse_error.errorString()).arg(parse_error.offset));

    KeyboardLayout ret;
    const QJsonObject object = document.object();
    ret.name = object[QLatin1String("name")].toString();
    for (const QJsonValue &language : object[QLatin1String("languages")].toArray())
        ret.languages += language.toString();
    const QJsonArray pages = object[QLatin1String("pages")].toArray();
    if (pages.isEmpty() || pages.size() > max_pages) return fail(QStringLiteral("the number of pages"));
    QStringList names;
    for (const QJsonValue &page : pages) names += page[QLatin1String("name")].toString();
    if (names.contains(QString()) || names.removeDuplicates() > 0)
        return fail(QStringLiteral("each page needs a name of its own"));

    for (const QJsonValue &value : pages) {
        Page page;
        page.name = value[QLatin1String("name")].toString();
        page.numbers = value[QLatin1String("numbers")].toBool();
        const QJsonArray rows = value[QLatin1String("rows")].toArray();
        if (rows.isEmpty() || rows.size() > max_rows)
            return fail(QStringLiteral("the number of rows of the page \"%1\"").arg(page.name));
        std::vector<double> widths;
        for (const QJsonValue &row : rows) {
            const std::optional<double> width = readRow(page, row.toArray(), names);
            if (!width) return fail(QStringLiteral("row %1 of the page \"%2\"").arg(page.rows + 1).arg(page.name));
            widths.push_back(*width);
        }
        page.columns = std::ranges::max(widths);
        for (Key &key : page.keys) key.left += (page.columns - widths[key.row]) / 2;
        ret.pages.push_back(std::move(page));
    }
    return ret;
}

KeyboardLayout KeyboardLayout::load(const QString &name, const QString &language) {
    const auto file_name = [](const QString &name) { return QStringLiteral("navit_keyboard_%1.json").arg(name); };
    if (name.isEmpty() || name == QLatin1String("auto")) {
        std::vector<KeyboardLayout> layouts;
        for (const QString &path : NavitPaths::findConfigFiles(file_name(QStringLiteral("*")))) {
            if (std::optional<KeyboardLayout> layout = read(path)) layouts.push_back(std::move(*layout));
        }
        /* "fr_CA" isn't like "fr". There can be more behind it, like in "de_AT@euro". */
        static const QRegularExpression parts(QStringLiteral("^(([a-z]+)(?:_[A-Z]+)?)"));
        const QRegularExpressionMatch match = parts.match(language);
        for (const QString &wanted : {match.captured(1), match.captured(2)}) {
            const auto found = std::ranges::find_if(
                layouts, [&](const KeyboardLayout &layout) { return layout.languages.contains(wanted); });
            if (found != layouts.end()) return *found;
        }
    }
    else {
        /* the name is only a name, and never a way to another folder */
        static const QRegularExpression valid(QStringLiteral("^[\\w-]+$"));
        const QString path = valid.match(name).hasMatch() ? NavitPaths::resolveConfigFile(file_name(name)) : QString();
        if (!QFileInfo::exists(path)) {
            qCWarning(lcGui, "there is no keyboard layout \"%s\"", qUtf8Printable(name));
        }
        else if (std::optional<KeyboardLayout> layout = read(path)) {
            return *layout;
        }
    }
    const QString qwerty = NavitPaths::resolveConfigFile(file_name(QStringLiteral("qwerty")));
    if (QFileInfo::exists(qwerty)) {
        if (std::optional<KeyboardLayout> layout = read(qwerty)) return *layout;
    }
    return read(QStringLiteral(":/keyboards/navit_keyboard_qwerty.json")).value_or(KeyboardLayout());
}
