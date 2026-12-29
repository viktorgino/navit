#include "config_loader.h"

#include <algorithm>
#include <concepts>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaType>
#include <QVariant>

#include "core/logging.h"
#include "core/coordinates.h"

namespace {

bool setError(QString *error, const QString &message) {
    if (error) *error = message;
    qCWarning(lcConfig) << "ConfigLoader:" << message;
    return false;
}

/** The name of a class of the configuration, for the messages */
template <class T>
QString class_name() {
    return QString::fromLatin1(T::configName);
}

class FieldReader;

/** A class that lists the properties of its JSON object, see ConfigLoader */
template <class T>
concept Described = requires(T &value, FieldReader &fields) { value.describe(fields); };

/** What is converted like Qt does it for a property: a number can also be a text, for example */
template <class T>
concept Scalar = std::same_as<T, int> || std::same_as<T, bool> || std::same_as<T, double> || std::same_as<T, QString>;

/**
 * Reads a value of the configuration from JSON. The type of the value decides how it is read.
 *
 * @return false if the JSON doesn't fit, `error` says why then
 */
struct Json {
    template <Scalar T>
    static bool load(const QVariant &json, T &out, QString *error);
    template <Described T>
    static bool load(const QVariant &json, T &out, QString *error);
    template <class T>
    static bool load(const QVariant &json, std::vector<T> &out, QString *error);
    template <Scalar T>
    static bool load(const QVariant &json, std::optional<T> &out, QString *error);

    static bool load(const QVariant &json, QStringList &out, QString *error);
    static bool load(const QVariant &json, QColor &out, QString *error);
    static bool load(const QVariant &json, QHash<QString, QColor> &out, QString *error);
    static bool load(const QVariant &json, QMap<QString, QString> &out, QString *error);
    static bool load(const QVariant &json, LayoutRange &out, QString *error);
    static bool load(const QVariant &json, QVector<item_type> &out, QString *error);
    static bool load(const QVariant &json, QVector<int> &out, QString *error);
    static bool load(const QVariant &json, QVector<Point2i> &out, QString *error);
    static bool load(const QVariant &json, coord_geo &out, QString *error);
    static bool load(const QVariant &json, std::vector<std::unique_ptr<LayoutItemGraphElement>> &out, QString *error);
};

/** Reads the properties of one JSON object into the members of a class, this is what describe() gets */
class FieldReader {
   public:
    /** @param owner The name of the class, for the messages */
    FieldReader(QVariantMap json, QString owner, QString *error)
        : m_json(std::move(json)), m_owner(std::move(owner)), m_error(error) {}

    /** @return Whether the property was read. If it is missing or wrong nothing else is read, see failed(). */
    template <class T>
    bool required(const char *name, T &member) {
        return read(name, member, true);
    }

    /** @return Whether the property was read. The member keeps its value if the file doesn't have the property. */
    template <class T>
    bool optional(const char *name, T &member) {
        return read(name, member, false);
    }

    bool failed() const { return m_failed; }

   private:
    QVariantMap m_json;
    QString m_owner;
    QString *m_error;
    bool m_failed = false;

    template <class T>
    bool read(const char *name, T &member, bool required) {
        if (m_failed) return false;
        const QVariant value = m_json.value(QLatin1StringView(name));
        if (value.isNull() && required) {
            m_failed = true;
            return setError(
                m_error, QStringLiteral("Required property '%1' is missing on %2 (name=%3)")
                             .arg(QLatin1StringView(name), m_owner, m_json.value("name").toString()));
        }
        if (!value.isValid()) return false;
        if (!Json::load(value, member, m_error)) m_failed = true;
        return !m_failed;
    }
};

template <Scalar T>
bool Json::load(const QVariant &json, T &out, QString *) {
    /* a value that can't be converted is ignored */
    QVariant value = json;
    const QMetaType type = QMetaType::fromType<T>();
    if (value.metaType() == type || value.convert(type)) out = value.value<T>();
    return true;
}

/** Like above, it stays empty if the file has no value or one that can't be converted */
template <Scalar T>
bool Json::load(const QVariant &json, std::optional<T> &out, QString *) {
    if (QVariant value = json; value.convert(QMetaType::fromType<T>()))
        out = value.value<T>();
    else
        qCWarning(lcConfig) << "ConfigLoader: a value can't be used:" << json;
    return true;
}

template <Described T>
bool Json::load(const QVariant &json, T &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantMap)
        return setError(error, QStringLiteral("Expected JSON object for %1").arg(class_name<T>()));
    FieldReader fields(json.toMap(), class_name<T>(), error);
    out.describe(fields);
    return !fields.failed();
}

template <class T>
bool Json::load(const QVariant &json, std::vector<T> &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for list of %1").arg(class_name<T>()));
    const QVariantList items = json.toList();
    /* all of them are created at once, so that they don't have to be copied or moved */
    std::vector<T> list(items.size());
    for (qsizetype i = 0; i < items.size(); i++) {
        if (!load(items[i], list[i], error)) return false;
    }
    out = std::move(list);
    return true;
}

bool Json::load(const QVariant &json, QStringList &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for a list of texts"));
    out = json.toStringList();
    return true;
}

/** "#rrggbb", "#rrggbbaa" or a name like "transparent". Qt has the transparency at the front instead ("#aarrggbb"). */
bool Json::load(const QVariant &json, QColor &out, QString *error) {
    QString text = json.toString().trimmed();
    if (text.startsWith('#') && text.size() == 9) text = QChar('#') + text.last(2) + text.sliced(1, 6);
    const QColor color = QColor::fromString(text);
    if (!color.isValid()) return setError(error, QStringLiteral("Invalid color: '%1'").arg(json.toString()));
    out = color;
    return true;
}

/** An object with a name for each colour */
bool Json::load(const QVariant &json, QHash<QString, QColor> &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantMap)
        return setError(error, QStringLiteral("Expected JSON object for the colors"));
    QHash<QString, QColor> colors;
    const QVariantMap map = json.toMap();
    for (auto i = map.begin(); i != map.end(); ++i) {
        if (!load(i.value(), colors[i.key()], error)) return false;
    }
    out = colors;
    return true;
}

/** An object with a text for each name. Something else than a text is an empty one. */
bool Json::load(const QVariant &json, QMap<QString, QString> &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantMap)
        return setError(error, QStringLiteral("Expected JSON object for a list of names and texts"));
    out.clear();
    const QVariantMap map = json.toMap();
    for (auto i = map.begin(); i != map.end(); ++i) out[i.key()] = i.value().toString();
    return true;
}

bool Json::load(const QVariant &json, LayoutRange &out, QString *error) {
    const QString rangeStr = json.toString().trimmed();

    int min = 0;
    int max = 32767;
    if (!rangeStr.contains('-')) {
        bool ok = false;
        min = rangeStr.toInt(&ok);
        if (!ok) return setError(error, QStringLiteral("Invalid range value: '%1'").arg(rangeStr));
        max = min;
    }
    else if (rangeStr.startsWith('-')) {
        QString maxStr = rangeStr.mid(1);
        bool ok = false;
        max = maxStr.toInt(&ok);
        if (!ok) return setError(error, QStringLiteral("Invalid upper-bound range value: '%1'").arg(rangeStr));
    }
    else {
        QStringList minMax = rangeStr.split('-');
        if (minMax.size() != 2) return setError(error, QStringLiteral("Invalid range syntax: '%1'").arg(rangeStr));
        bool okMin = false;
        min = minMax[0].toInt(&okMin);
        if (!okMin) return setError(error, QStringLiteral("Invalid range minimum: '%1'").arg(rangeStr));
        if (!minMax[1].isEmpty()) {
            bool okMax = false;
            max = minMax[1].toInt(&okMax);
            if (!okMax) return setError(error, QStringLiteral("Invalid range maximum: '%1'").arg(rangeStr));
        }
    }

    out.getMin() = min;
    out.getMax() = max;
    return true;
}

bool Json::load(const QVariant &json, QVector<item_type> &out, QString *) {
    QVector<item_type> types;
    for (const QString &itemType : json.toString().split(',', Qt::SkipEmptyParts)) {
        const QByteArray bytes = itemType.trimmed().toLocal8Bit();
        types.append(ItemType::fromName(bytes.constData()));
    }
    out = types;
    return true;
}

bool Json::load(const QVariant &json, QVector<int> &out, QString *error) {
    QVector<int> numbers;
    for (const QString &item : json.toString().split(',', Qt::SkipEmptyParts)) {
        bool ok = false;
        const int val = item.trimmed().toInt(&ok);
        if (!ok) return setError(error, QStringLiteral("Invalid integer in list: '%1'").arg(item));
        numbers.append(val);
    }
    out = numbers;
    return true;
}

bool Json::load(const QVariant &json, QVector<Point2i> &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for coordinate list"));

    const QVariantList items = json.toList();
    QVector<Point2i> points;
    points.reserve(items.size());
    for (const QVariant &item : items) {
        if (item.typeId() != QMetaType::QVariantMap)
            return setError(error, QStringLiteral("Expected JSON object with 'x' and 'y' for coordinate"));
        const QVariantMap map = item.toMap();
        bool okX = false, okY = false;
        const Point2i point{map.value(QStringLiteral("x")).toInt(&okX), map.value(QStringLiteral("y")).toInt(&okY)};
        if (!okX || !okY) return setError(error, QStringLiteral("Coordinate requires integer 'x' and 'y'"));
        points.append(point);
    }
    out = points;
    return true;
}

bool Json::load(const QVariant &json, coord_geo &out, QString *error) {
    const std::optional<ParsedCoordinate> coordinate = parse_coordinate(json.toString().toStdString());
    if (!coordinate) return setError(error, QStringLiteral("Failed to parse coordinate: '%1'").arg(json.toString()));

    out.lat = coordinate->geo.lat;
    out.lng = coordinate->geo.lng;
    return true;
}

using ElementPtr = std::unique_ptr<LayoutItemGraphElement>;

template <class T>
ElementPtr load_element(const QVariant &json, LayoutElementType type, QString *error) {
    auto element = std::make_unique<T>(type);
    if (!Json::load(json, *element, error)) return nullptr;
    return element;
}

/** The types of elements that can be in a layout. Each has its own class, because the properties differ. */
const struct {
    QLatin1StringView name;
    LayoutElementType type;
    ElementPtr (*load)(const QVariant &json, LayoutElementType type, QString *error);
} element_types[] = {
    {QLatin1StringView("spikes"), LayoutElementType::Spikes, load_element<LayoutSpikes>},
    {QLatin1StringView("arrows"), LayoutElementType::Arrows, load_element<LayoutArrows>},
    {QLatin1StringView("icon"), LayoutElementType::Icon, load_element<LayoutIcon>},
    {QLatin1StringView("circle"), LayoutElementType::Circle, load_element<LayoutCircle>},
    {QLatin1StringView("text"), LayoutElementType::Text, load_element<LayoutText>},
    {QLatin1StringView("polyline"), LayoutElementType::Polyline, load_element<LayoutPolyline>},
    {QLatin1StringView("polygon"), LayoutElementType::Polygon, load_element<LayoutPolygon>},
    {QLatin1StringView("image"), LayoutElementType::Image, load_element<LayoutImage>},
};

bool Json::load(const QVariant &json, std::vector<ElementPtr> &out, QString *error) {
    if (json.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for item graph elements"));

    std::vector<ElementPtr> elements;
    for (const QVariant &item : json.toList()) {
        if (item.typeId() != QMetaType::QVariantMap)
            return setError(error, QStringLiteral("Expected JSON object inside item graph elements list"));

        const QString name = item.toMap().value("type").toString();
        const auto type = std::ranges::find_if(element_types, [&](const auto &entry) { return entry.name == name; });
        if (type == std::end(element_types))
            return setError(error, QStringLiteral("Unsupported item graph element type: '%1'").arg(name));

        ElementPtr element = type->load(item, type->type, error);
        if (!element) return false;
        elements.push_back(std::move(element));
    }
    out = std::move(elements);
    return true;
}

template <class T>
bool load_file(const QString &fileName, T &config, QString *error) {
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return setError(error, QStringLiteral("Failed to open '%1': %2").arg(fileName, file.errorString()));
    }

    const QByteArray raw = file.readAll();
    file.close();

    QJsonParseError parseError{};
    QJsonDocument jsonDocument = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return setError(
            error, QStringLiteral("JSON parse error in '%1' at offset %2: %3")
                       .arg(fileName)
                       .arg(parseError.offset)
                       .arg(parseError.errorString()));
    }
    if (jsonDocument.isNull() || !jsonDocument.isObject()) {
        return setError(error, QStringLiteral("Expected root JSON object in '%1'").arg(fileName));
    }

    return Json::load(jsonDocument.toVariant(), config, error);
}

}  // namespace

bool ConfigLoader::loadNavit(const QString &fileName, NavitConfig &navitConfig, QString *error) {
    return load_file(fileName, navitConfig, error);
}

bool ConfigLoader::loadLayout(const QString &fileName, Layout &layout, QString *error) {
    return load_file(fileName, layout, error);
}

bool ConfigLoader::loadVehicleProfiles(const QString &fileName, NavitVehicleProfilesConfig &profiles, QString *error) {
    return load_file(fileName, profiles, error);
}
