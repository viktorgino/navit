#include "config_loader.h"

#include "core/logging.h"
#include "core/coordinates.h"

using NewTypeBuilder = bool (*)(const QVariant &, QVariant &, QObject *, QString *);
using NewItemGraphItemBuilder = LayoutItemGraphElement *(*)(const QVariant &, QObject *, QString *);

static bool setError(QString *error, const QString &message) {
    if (error) *error = message;
    qCWarning(lcConfig) << "ConfigLoader:" << message;
    return false;
}

template <typename T>
bool build_struct(const QVariant &jsonObject, QVariant &configVariant, QObject *parent, QString *error);

template <typename T>
bool build_list(const QVariant &jsonList, QVariant &propertyValue, QObject *parent, QString *error);

bool build_itemgraph_list(const QVariant &jsonList, QVariant &propertyValue, QObject *parent, QString *error);

template <typename T>
LayoutItemGraphElement *build_itemgraph_item(const QVariant &jsonItem, QObject *parent, QString *error);

bool build_range(const QVariant &jsonObject, QVariant &propertyValue, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    QString rangeStr = jsonObject.toString().trimmed();

    LayoutRange *range = propertyValue.value<LayoutRange *>();
    if (!range) return setError(error, QStringLiteral("Invalid LayoutRange property pointer"));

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

    range->setProperty("min", min);
    range->setProperty("max", max);
    return true;
}

bool build_item_type(const QVariant &jsonObject, QVariant &propertyValue, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    QVector<item_type> *listPtr = static_cast<QVector<item_type> *>(propertyValue.data());
    if (!listPtr) return setError(error, QStringLiteral("Invalid QVector<item_type> property pointer"));

    QStringList itemTypes = jsonObject.toString().split(',', Qt::SkipEmptyParts);
    for (const QString &itemType : itemTypes) {
        QByteArray bytes = itemType.trimmed().toLocal8Bit();
        listPtr->append(item_from_name(bytes.constData()));
    }
    return true;
}

bool build_int_list(const QVariant &jsonObject, QVariant &propertyValue, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    QVector<int> *listPtr = static_cast<QVector<int> *>(propertyValue.data());
    if (!listPtr) return setError(error, QStringLiteral("Invalid QVector<int> property pointer"));

    QStringList items = jsonObject.toString().split(',', Qt::SkipEmptyParts);
    for (const QString &item : items) {
        bool ok = false;
        int val = item.trimmed().toInt(&ok);
        if (!ok) return setError(error, QStringLiteral("Invalid integer in list: '%1'").arg(item));
        listPtr->append(val);
    }
    return true;
}

bool build_point_list(const QVariant &jsonList, QVariant &propertyValue, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    if (jsonList.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for coordinate list"));

    QVector<Point2i> *listPtr = static_cast<QVector<Point2i> *>(propertyValue.data());
    if (!listPtr) return setError(error, QStringLiteral("Invalid QVector<Point2i> property pointer"));

    const QVariantList items = jsonList.toList();
    listPtr->reserve(items.size());
    for (const QVariant &item : items) {
        if (item.typeId() != QMetaType::QVariantMap)
            return setError(error, QStringLiteral("Expected JSON object with 'x' and 'y' for coordinate"));
        const QVariantMap map = item.toMap();
        bool okX = false, okY = false;
        const Point2i point{map.value(QStringLiteral("x")).toInt(&okX), map.value(QStringLiteral("y")).toInt(&okY)};
        if (!okX || !okY) return setError(error, QStringLiteral("Coordinate requires integer 'x' and 'y'"));
        listPtr->append(point);
    }
    return true;
}

bool build_coord_geo(const QVariant &jsonObject, QVariant &propertyValue, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    coord_geo *value = propertyValue.value<coord_geo *>();
    if (!value) return setError(error, QStringLiteral("Invalid coord_geo* property pointer"));

    const std::optional<ParsedCoordinate> coordinate = parse_coordinate(jsonObject.toString().toStdString());
    if (!coordinate)
        return setError(error, QStringLiteral("Failed to parse coordinate: '%1'").arg(jsonObject.toString()));

    value->lat = coordinate->geo.lat;
    value->lng = coordinate->geo.lng;
    return true;
}

/** "#rrggbb", "#rrggbbaa" or a name like "transparent". Qt has the transparency at the front instead ("#aarrggbb"). */
static bool parse_color(const QVariant &json, QColor &color, QString *error) {
    QString text = json.toString().trimmed();
    if (text.startsWith('#') && text.size() == 9) text = QChar('#') + text.last(2) + text.sliced(1, 6);
    color = QColor::fromString(text);
    return color.isValid() || setError(error, QStringLiteral("Invalid color: '%1'").arg(json.toString()));
}

const static QMap<QString, NewTypeBuilder> typeBuilders{
    {"NavitLogConfig*", build_struct<NavitLogConfig>},
    {"NavitTrackingConfig*", build_struct<NavitTrackingConfig>},
    {"NavitRouteConfig*", build_struct<NavitRouteConfig>},
    {"NavitNavigationConfig*", build_struct<NavitNavigationConfig>},
    {"NavitSpeechConfig*", build_struct<NavitSpeechConfig>},
    {"QVector<NavitPluginConfig*>", build_list<NavitPluginConfig>},
    {"QVector<NavitDebugConfig*>", build_list<NavitDebugConfig>},
    {"QVector<NavitVehicleConfig*>", build_list<NavitVehicleConfig>},
    {"QVector<NavitAnnounceConfig*>", build_list<NavitAnnounceConfig>},
    {"QVector<NavitTrafficConfig*>", build_list<NavitTrafficConfig>},
    {"QVector<NavitMap*>", build_list<NavitMap>},
    {"QVector<NavitMapset*>", build_list<NavitMapset>},
    {"QVector<NavitRoadProfileConfig*>", build_list<NavitRoadProfileConfig>},
    {"QVector<NavitVehicleProfileConfig*>", build_list<NavitVehicleProfileConfig>},
    {"QVector<Point2i>", build_point_list},
    {"QVector<LayoutItemGraphElement*>", build_itemgraph_list},
    {"QVector<LayoutItemGraph*>", build_list<LayoutItemGraph>},
    {"QVector<LayoutCursor*>", build_list<LayoutCursor>},
    {"QVector<LayoutLayer*>", build_list<LayoutLayer>},
    {"QVector<Layout*>", build_list<Layout>},
    {"LayoutRange*", build_range},
    {"QVector<item_type>", build_item_type},
    {"QVector<int>", build_int_list},
    {"coord_geo*", build_coord_geo},
};

const static QMap<QString, NewItemGraphItemBuilder> itemGraphItemBuilders{
    {"spikes", build_itemgraph_item<LayoutSpikes>},   {"arrows", build_itemgraph_item<LayoutArrows>},
    {"icon", build_itemgraph_item<LayoutIcon>},       {"circle", build_itemgraph_item<LayoutCircle>},
    {"text", build_itemgraph_item<LayoutText>},       {"polyline", build_itemgraph_item<LayoutPolyline>},
    {"polygon", build_itemgraph_item<LayoutPolygon>}, {"image", build_itemgraph_item<LayoutImage>},
};

bool populateProperties(
    const QMetaObject *configMeta, QVariantMap &jsonObjectMap, QObject *configObject, QObject *parent, QString *error) {
    for (int i = configMeta->propertyOffset(); i < configMeta->propertyCount(); i++) {
        QMetaProperty property = configMeta->property(i);
        const char *name = property.name();
        const char *typeName = property.typeName();
        QVariant configValue = jsonObjectMap.value(name);

        // Make sure required properties are set from config
        if ((configValue.isNull() && property.isRequired())) {
            return setError(
                error, QStringLiteral("Required property '%1' is missing on %2 (name=%3)")
                           .arg(
                               QString::fromLatin1(name), QString::fromLatin1(configMeta->className()),
                               jsonObjectMap.value("name").toString()));
        }
        if (configValue.isValid()) {
            if (property.metaType().id() >= QMetaType::User) {
                QVariant propertyValue = configObject->property(name);
                QString normalizedTypeName = QString::fromLatin1(typeName);
                normalizedTypeName.replace(QStringLiteral("QList<"), QStringLiteral("QVector<"));
                normalizedTypeName.remove(QLatin1Char(' '));
                if (!typeBuilders.contains(normalizedTypeName)) {
                    return setError(
                        error, QStringLiteral("No type builder for '%1' (normalized: '%2') on property '%3'")
                                   .arg(QString::fromLatin1(typeName), normalizedTypeName, QString::fromLatin1(name)));
                }
                if (!propertyValue.isValid()) {
                    return setError(
                        error, QStringLiteral("Invalid property value for '%1' on property '%2'")
                                   .arg(QString::fromLatin1(typeName), QString::fromLatin1(name)));
                }
                if (!typeBuilders.value(normalizedTypeName)(configValue, propertyValue, parent, error)) return false;
                configObject->setProperty(name, propertyValue);
            }
            else if (property.metaType().id() == QMetaType::QColor) {
                QColor color;
                if (!parse_color(configValue, color, error)) return false;
                property.write(configObject, color);
            }
            else {
                property.write(configObject, configValue);
            }
            jsonObjectMap.remove(name);
        }
    }
    if (configMeta->superClass()) {
        if (!populateProperties(configMeta->superClass(), jsonObjectMap, configObject, parent, error)) return false;
    }
    return true;
}

template <typename T>
bool build_struct(const QVariant &jsonObject, QVariant &configVariant, QObject *parent, QString *error) {
    Q_UNUSED(parent);
    T *configObject = configVariant.value<T *>();
    if (!configObject) return setError(error, QStringLiteral("Null target config object for struct"));
    if (jsonObject.typeId() != QMetaType::QVariantMap)
        return setError(
            error,
            QStringLiteral("Expected JSON object for %1").arg(QString::fromLatin1(T::staticMetaObject.className())));

    QVariantMap jsonObjectMap = jsonObject.toMap();
    const QMetaObject &configMeta = configObject->staticMetaObject;
    return populateProperties(&configMeta, jsonObjectMap, configObject, configObject, error);
}

template <typename T>
bool build_list(const QVariant &jsonList, QVariant &propertyValue, QObject *parent, QString *error) {
    if (jsonList.typeId() != QMetaType::QVariantList)
        return setError(
            error, QStringLiteral("Expected JSON array for list of %1")
                       .arg(QString::fromLatin1(T::staticMetaObject.className())));

    QVector<T *> *listPtr = static_cast<QVector<T *> *>(propertyValue.data());
    if (!listPtr) return setError(error, QStringLiteral("Null list property pointer"));

    for (const QVariant &jsonItem : jsonList.toList()) {
        T *newItem = new T;
        newItem->setParent(parent);
        QVariant newItemVariant = QVariant::fromValue(newItem);
        if (!build_struct<T>(jsonItem, newItemVariant, parent, error)) {
            delete newItem;
            return false;
        }
        listPtr->append(newItem);
    }
    return true;
}

static bool element_type_from_string(const QString &type, LayoutElementType &outType) {
    if (type == "point")
        outType = LayoutElementType::LayoutElementPoint;
    else if (type == "polyline")
        outType = LayoutElementType::LayoutElementPolyline;
    else if (type == "polygon")
        outType = LayoutElementType::LayoutElementPolygon;
    else if (type == "circle")
        outType = LayoutElementType::LayoutElementCircle;
    else if (type == "text")
        outType = LayoutElementType::LayoutElementText;
    else if (type == "icon")
        outType = LayoutElementType::LayoutElementIcon;
    else if (type == "image")
        outType = LayoutElementType::LayoutElementImage;
    else if (type == "arrows")
        outType = LayoutElementType::LayoutElementArrows;
    else if (type == "spikes")
        outType = LayoutElementType::LayoutElementSpikes;
    else
        return false;
    return true;
}

template <typename T>
LayoutItemGraphElement *build_itemgraph_item(const QVariant &jsonItem, QObject *parent, QString *error) {
    if (jsonItem.typeId() != QMetaType::QVariantMap) {
        setError(error, QStringLiteral("Expected JSON object for item graph element"));
        return nullptr;
    }

    QVariantMap jsonObjectMap = jsonItem.toMap();
    const QString typeStr = jsonObjectMap["type"].toString();
    LayoutElementType type = LayoutElementPoint;
    if (!element_type_from_string(typeStr, type)) {
        setError(error, QStringLiteral("Unknown item graph element type: '%1'").arg(typeStr));
        return nullptr;
    }
    jsonObjectMap.remove("type");

    T *newItem = new T(type);
    newItem->setParent(parent);
    QVariant newItemVariant = QVariant::fromValue(newItem);
    if (!build_struct<T>(jsonObjectMap, newItemVariant, parent, error)) {
        delete newItem;
        return nullptr;
    }
    return newItem;
}

bool build_itemgraph_list(const QVariant &jsonList, QVariant &propertyValue, QObject *parent, QString *error) {
    if (jsonList.typeId() != QMetaType::QVariantList)
        return setError(error, QStringLiteral("Expected JSON array for item graph elements"));

    QVector<LayoutItemGraphElement *> *configPtr =
        static_cast<QVector<LayoutItemGraphElement *> *>(propertyValue.data());
    if (!configPtr) return setError(error, QStringLiteral("Null item graph element list pointer"));

    for (const QVariant &jsonItem : jsonList.toList()) {
        if (jsonItem.typeId() != QMetaType::QVariantMap)
            return setError(error, QStringLiteral("Expected JSON object inside item graph elements list"));

        QVariantMap itemProperties = jsonItem.toMap();
        QString type = itemProperties.value("type").toString();
        if (!itemGraphItemBuilders.contains(type))
            return setError(error, QStringLiteral("Unsupported item graph element type: '%1'").arg(type));

        LayoutItemGraphElement *graphItem = itemGraphItemBuilders.value(type)(jsonItem, parent, error);
        if (!graphItem) return false;
        configPtr->append(graphItem);
    }
    return true;
}

template <typename T>
bool ConfigLoader::loadFromJson(const QVariant &configJson, QObject &configObject, QString *error) {
    QVariant configVariant = QVariant::fromValue(&configObject);
    return build_struct<T>(configJson, configVariant, &configObject, error);
}

template <typename T>
bool ConfigLoader::loadFromFile(const QString &fileName, QObject &configObject, QString *error) {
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

    return loadFromJson<T>(jsonDocument.toVariant(), configObject, error);
}

bool ConfigLoader::loadNavit(const QString &fileName, NavitConfig &navitConfig, QString *error) {
    return loadFromFile<NavitConfig>(fileName, navitConfig, error);
}

bool ConfigLoader::loadLayout(const QString &fileName, Layout &layout, QString *error) {
    return loadFromFile<Layout>(fileName, layout, error);
}

bool ConfigLoader::loadVehicleProfiles(const QString &fileName, NavitVehicleProfilesConfig &profiles, QString *error) {
    return loadFromFile<NavitVehicleProfilesConfig>(fileName, profiles, error);
}
