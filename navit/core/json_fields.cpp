#include "core/json_fields.h"

#include <algorithm>
#include <utility>

#include <QStringList>

QRegularExpression JsonFields::wholeText(const char *pattern) {
    return QRegularExpression(QRegularExpression::anchoredPattern(QLatin1String(pattern)));
}

bool JsonFields::isTooDeep(const QByteArray &json, int max_depth) {
    int depth = 0;
    bool in_text = false;
    for (qsizetype i = 0; i < json.size(); i++) {
        switch (json[i]) {
            case '"':
                in_text = !in_text;
                break;
            case '\\':
                if (in_text) i++;
                break;
            case '[':
            case '{':
                if (!in_text && ++depth > max_depth) return true;
                break;
            case ']':
            case '}':
                if (!in_text) depth--;
                break;
            default:
                break;
        }
    }
    return false;
}

std::optional<QString> JsonFields::toText(const QJsonValue &value, qsizetype max_size) {
    if (!value.isString()) return std::nullopt;
    QString ret = value.toString();
    if (ret.trimmed().isEmpty() || ret.size() > max_size) return std::nullopt;
    if (std::ranges::any_of(ret, [](QChar c) { return c.category() == QChar::Other_Control; })) return std::nullopt;
    return ret;
}

JsonFields::JsonFields(const QJsonValue &value, QString place) : m_object(value.toObject()), m_place(std::move(place)) {
    if (!value.isObject()) m_wrong = m_place;
}

QString JsonFields::place(const char *name) const {
    return m_place.isEmpty() ? QString::fromLatin1(name) : m_place + u'.' + QLatin1String(name);
}

void JsonFields::fail(const char *name) {
    if (m_wrong.isEmpty()) m_wrong = place(name);
}

QString JsonFields::text(const char *name, qsizetype max_size, const char *pattern) {
    const std::optional<QString> ret = toText(value(name), max_size);
    if (ret && (!pattern || wholeText(pattern).match(*ret).hasMatch())) return *ret;
    fail(name);
    return {};
}

qint64 JsonFields::integer(const char *name, qint64 min, qint64 max) {
    /* this is the default value if there is no number, or a fraction */
    const qint64 ret = value(name).toInteger(-1);
    if (ret >= std::max<qint64>(min, 0) && ret <= max) return ret;
    fail(name);
    return 0;
}

bool JsonFields::flag(const char *name) {
    if (has(name) && !value(name).isBool()) fail(name);
    return value(name).toBool();
}

QJsonArray JsonFields::list(const char *name, qsizetype max_size) {
    const QJsonArray ret = value(name).toArray();
    if (value(name).isArray() && ret.size() <= max_size) return ret;
    fail(name);
    return {};
}

FormatVersion JsonFields::version(const char *name) {
    const QStringList numbers = text(name, 9, "[0-9]{1,4}\\.[0-9]{1,4}").split(u'.');
    if (numbers.size() < 2) return {};
    const FormatVersion ret{numbers[0].toInt(), numbers[1].toInt()};
    if (ret.major < 1) fail(name);
    return ret;
}

QVersionNumber JsonFields::release(const char *name) {
    /* 1.0 would be before 1.0.0 */
    return QVersionNumber::fromString(text(name, 30, "[0-9]{1,5}(\\.[0-9]{1,5}){0,3}")).normalized();
}

QByteArray JsonFields::hex(const char *name, int size) {
    const QByteArray ret = text(name, 2 * size, "[0-9a-f]+").toLatin1();
    if (ret.size() == 2 * size) return ret;
    fail(name);
    return {};
}

std::map<QString, QString> JsonFields::names(const char *name) {
    constexpr qsizetype max_names = 200;
    std::map<QString, QString> ret;
    const QJsonObject object = value(name).toObject();
    static const QRegularExpression language = wholeText("[A-Za-z0-9-]{1,35}");
    bool is_right = object.size() <= max_names && object.contains(QLatin1String("en"));
    for (auto entry = object.begin(); is_right && entry != object.end(); ++entry) {
        const std::optional<QString> text = toText(entry.value(), 100);
        is_right = text && language.match(entry.key()).hasMatch();
        if (is_right) ret[entry.key()] = *text;
    }
    if (is_right) return ret;
    fail(name);
    return {};
}

QString name_for(const std::map<QString, QString> &names, const QStringList &languages) {
    for (QString language : languages) {
        language.replace(u'_', u'-');
        /* "de-CH", then "de" */
        for (; !language.isEmpty(); language.truncate(std::max<qsizetype>(language.lastIndexOf(u'-'), 0))) {
            if (const auto found = names.find(language); found != names.end()) return found->second;
        }
    }
    const auto english = names.find(QStringLiteral("en"));
    return english == names.end() ? QString() : english->second;
}
