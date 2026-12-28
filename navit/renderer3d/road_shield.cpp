#include "road_shield.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

#include "core/logging.h"
#include "runtime_paths.h"

using Shape = ShieldStyle::Shape;

static constexpr std::array shape_names{
    std::pair("rectangle", Shape::Rectangle),   std::pair("hexagon", Shape::Hexagon),
    std::pair("ellipse", Shape::Ellipse),       std::pair("octagon", Shape::Octagon),
    std::pair("interstate", Shape::Interstate), std::pair("badge", Shape::Badge)};
static constexpr std::array road_names{
    std::pair("motorway", RoadClass::Motorway), std::pair("trunk", RoadClass::Trunk),
    std::pair("primary", RoadClass::Primary), std::pair("other", RoadClass::Other)};

template <class Names>
static auto by_name(const Names &names, const QString &name) {
    std::optional<decltype(names[0].second)> ret;
    for (const auto &[known, value] : names) {
        if (name == QLatin1String(known)) ret = value;
    }
    return ret;
}

/** '#' is a number, '?' a letter and '*' any text */
static QRegularExpression pattern(const QString &text) {
    if (text.isEmpty()) return {};
    QString ret = QRegularExpression::escape(text);
    ret.replace(QLatin1String("\\#"), QLatin1String("[0-9]+[A-Z]?"));
    ret.replace(QLatin1String("\\?"), QLatin1String("[A-Z]"));
    ret.replace(QLatin1String("\\*"), QLatin1String(".*"));
    return QRegularExpression(QRegularExpression::anchoredPattern(ret));
}

RoadShields::RoadShields()
    : m_neutral{
          .background = QColor(0xf4, 0xf4, 0xf2),
          .text = QColor(0x26, 0x2b, 0x31),
          .border = QColor(0x8a, 0x92, 0x9c),
          .top = {}} {}

std::optional<RoadShields> RoadShields::fromJson(const QByteArray &json, QString *error) {
    const auto fail = [&](const QString &message) {
        if (error) *error = message;
        return std::nullopt;
    };
    QJsonParseError parse_error;
    const QJsonObject file = QJsonDocument::fromJson(json, &parse_error).object();
    if (parse_error.error != QJsonParseError::NoError) return fail(parse_error.errorString());

    RoadShields ret;
    QHash<QString, ShieldStyle> styles;
    const QJsonObject list = file[QLatin1String("styles")].toObject();
    for (auto it = list.begin(); it != list.end(); ++it) {
        const QJsonObject object = it.value().toObject();
        const auto shape = by_name(shape_names, object[QLatin1String("shape")].toString(QStringLiteral("rectangle")));
        ShieldStyle style{
            .shape = shape.value_or(Shape::Rectangle),
            .background = QColor(object[QLatin1String("background")].toString()),
            .text = QColor(object[QLatin1String("text")].toString()),
            .border = QColor(object[QLatin1String("border")].toString()),
            .top = QColor(object[QLatin1String("top")].toString())};
        if (!style.border.isValid()) style.border = style.text;
        if (!shape || !style.background.isValid() || !style.text.isValid())
            return fail(QStringLiteral("the style \"%1\" is wrong").arg(it.key()));
        styles[it.key()] = style;
    }
    if (const auto it = styles.constFind(QStringLiteral("neutral")); it != styles.constEnd()) ret.m_neutral = *it;

    const QJsonArray rules = file[QLatin1String("rules")].toArray();
    for (qsizetype i = 0; i < rules.size(); i++) {
        const QJsonObject object = rules[i].toObject();
        const auto wrong = [&](const char *what) {
            return fail(QStringLiteral("rule %1 has a wrong \"%2\"").arg(i + 1).arg(QLatin1String(what)));
        };
        Rule &rule = ret.m_rules.emplace_back();
        const auto style = styles.constFind(object[QLatin1String("style")].toString());
        if (style == styles.constEnd()) return wrong("style");
        rule.style = *style;
        rule.network = pattern(object[QLatin1String("network")].toString());
        rule.number = pattern(object[QLatin1String("number")].toString());
        /* it would be used for every road */
        if (rule.network.pattern().isEmpty() && rule.number.pattern().isEmpty()) return wrong("number");
        for (const QJsonValue name : object[QLatin1String("roads")].toArray()) {
            const auto road = by_name(road_names, name.toString());
            if (!road) return wrong("roads");
            rule.roads.push_back(*road);
        }
        for (const QJsonValue value : object[QLatin1String("areas")].toArray()) {
            const QJsonArray area = value.toArray();
            const QPointF south_west(area.at(0).toDouble(), area.at(1).toDouble()),
                north_east(area.at(2).toDouble(), area.at(3).toDouble());
            if (area.size() != 4 || south_west.x() >= north_east.x() || south_west.y() >= north_east.y())
                return wrong("areas");
            rule.areas.emplace_back(south_west, north_east);
        }
        rule.only_number = object[QLatin1String("only_number")].toBool();
    }
    return ret;
}

std::shared_ptr<const RoadShields> RoadShields::instance() {
    static const std::shared_ptr<const RoadShields> shields = [] {
        const QString name = QStringLiteral("navit_road_shields.json");
        for (const QString &path :
             {NavitPaths::resolveConfigFile(name), QString(QStringLiteral(":/shields/") + name)}) {
            QFile file(path);
            if (!QFileInfo::exists(path) || !file.open(QIODevice::ReadOnly)) continue;
            QString error;
            if (std::optional<RoadShields> found = fromJson(file.readAll(), &error))
                return std::make_shared<const RoadShields>(std::move(*found));
            qCWarning(lcGraphics, "%s can't be used: %s", qUtf8Printable(path), qUtf8Printable(error));
        }
        return std::make_shared<const RoadShields>();
    }();
    return shields;
}

/** Some numbers have a '/' themselves, like "III/1083" or "SP 12/A". It is only between two of them if both are
 * complete like in "A1(M)/A1", and never if the map knows the network of each one. */
static QStringList split_numbers(const QString &numbers, bool has_networks) {
    static const QRegularExpression complete(
        QRegularExpression::anchoredPattern(QStringLiteral("\\s*[A-Z]+ ?[0-9]+[A-Z]?(\\([A-Z]\\))?\\s*")));
    QStringList ret;
    for (const QString &number : numbers.split(QLatin1Char(';'))) {
        const QStringList parts = number.split(QLatin1Char('/'));
        const bool is_list =
            !has_networks && std::ranges::all_of(parts, [&](const QString &p) { return complete.match(p).hasMatch(); });
        if (is_list)
            ret += parts;
        else
            ret << number;
    }
    return ret;
}

std::vector<RoadShield> RoadShields::find(
    const QString &numbers, const QString &networks, RoadClass road, QPointF place) const {
    const QStringList network_list = networks.split(QLatin1Char(';'));
    std::vector<RoadShield> ret;
    const QStringList number_list = split_numbers(numbers, !networks.isEmpty());
    for (qsizetype i = 0; i < number_list.size() && ret.size() < max_numbers; i++) {
        const QString number = number_list[i].simplified();
        /* a whole sentence isn't a number */
        if (number.isEmpty() || number.size() > 10) continue;
        RoadShield shield = shieldOf(number, network_list.value(i).trimmed(), road, place);
        if (!std::ranges::count(ret, shield)) ret.push_back(std::move(shield));
    }
    return ret;
}

RoadShield RoadShields::shieldOf(const QString &number, const QString &network, RoadClass road, QPointF place) const {
    QString compact = number;
    compact.remove(QLatin1Char(' '));
    const auto fits = [&](const Rule &rule) {
        if (rule.network.pattern().isEmpty() != network.isEmpty()) return false;
        if (!network.isEmpty() && !rule.network.match(network).hasMatch()) return false;
        if (!rule.number.pattern().isEmpty() && !rule.number.match(compact).hasMatch()) return false;
        if (!rule.roads.empty() && !std::ranges::count(rule.roads, road)) return false;
        return rule.areas.empty() ||
               std::ranges::any_of(rule.areas, [&](const QRectF &area) { return area.contains(place); });
    };
    const auto rule = std::ranges::find_if(m_rules, fits);
    if (rule == m_rules.end()) return {number, m_neutral};
    RoadShield ret{number, rule->style};
    if (rule->only_number) {
        const auto digit = std::ranges::find_if(number, [](QChar c) { return c.isDigit(); });
        if (digit != number.end()) ret.text = number.sliced(digit - number.begin());
    }
    return ret;
}

/** The outline of an interstate shield in a square from (0, 0) to (1, 1) */
static QPainterPath interstate_path() {
    QPainterPath path(QPointF(0.5, 0.05));
    /* three waves above, and a tip below */
    path.cubicTo(0.62, 0.12, 0.74, 0.1, 0.84, 0);
    path.cubicTo(0.95, 0.12, 1, 0.3, 1, 0.46);
    path.cubicTo(1, 0.72, 0.78, 0.9, 0.5, 1);
    path.cubicTo(0.22, 0.9, 0, 0.72, 0, 0.46);
    path.cubicTo(0, 0.3, 0.05, 0.12, 0.16, 0);
    path.cubicTo(0.26, 0.1, 0.38, 0.12, 0.5, 0.05);
    path.closeSubpath();
    return path;
}

static QPainterPath badge_path() {
    QPainterPath path(QPointF(0.5, 0.04));
    path.cubicTo(0.6, 0.1, 0.72, 0.09, 0.82, 0);
    path.cubicTo(0.86, 0.06, 0.92, 0.12, 1, 0.16);
    path.cubicTo(0.93, 0.28, 0.95, 0.36, 0.99, 0.48);
    path.cubicTo(1.03, 0.7, 0.9, 0.86, 0.72, 0.9);
    path.cubicTo(0.62, 0.92, 0.55, 0.95, 0.5, 1);
    path.cubicTo(0.45, 0.95, 0.38, 0.92, 0.28, 0.9);
    path.cubicTo(0.1, 0.86, -0.03, 0.7, 0.01, 0.48);
    path.cubicTo(0.05, 0.36, 0.07, 0.28, 0, 0.16);
    path.cubicTo(0.08, 0.12, 0.14, 0.06, 0.18, 0);
    path.cubicTo(0.28, 0.09, 0.4, 0.1, 0.5, 0.04);
    path.closeSubpath();
    return path;
}

QPainterPath shield_path(Shape shape, QSizeF size, bool top) {
    const double w = size.width(), h = size.height();
    QPainterPath path;
    switch (shape) {
        case Shape::Rectangle:
            path.addRoundedRect(QRectF(QPointF(), size), h * 0.18, h * 0.18);
            break;
        case Shape::Hexagon: {
            const double tip = h * 0.32;
            path.addPolygon(QPolygonF({{0, h / 2}, {tip, 0}, {w - tip, 0}, {w, h / 2}, {w - tip, h}, {tip, h}}));
            path.closeSubpath();
            break;
        }
        case Shape::Ellipse:
            path.addRoundedRect(QRectF(QPointF(), size), h / 2, h / 2);
            break;
        case Shape::Octagon: {
            const double c = h * 0.28;
            path.addPolygon(
                QPolygonF({{c, 0}, {w - c, 0}, {w, c}, {w, h - c}, {w - c, h}, {c, h}, {0, h - c}, {0, c}}));
            path.closeSubpath();
            break;
        }
        case Shape::Interstate:
            path = QTransform::fromScale(w, h).map(interstate_path());
            break;
        case Shape::Badge:
            path = QTransform::fromScale(w, h).map(badge_path());
            break;
    }
    if (top) {
        QPainterPath band;
        band.addRect(QRectF(-w, -h, 3 * w, h * 1.25));
        path = path.intersected(band);
    }
    return path;
}

QSizeF shield_size(Shape shape, QSizeF text) {
    const double w = text.width(), h = text.height();
    switch (shape) {
        case Shape::Hexagon:
            return {std::max(w + h * 0.85, h * 1.9), h * 1.3};
        case Shape::Ellipse:
            return {std::max(w + h * 0.7, h * 1.35), h * 1.35};
        case Shape::Octagon:
            return {std::max(w + h * 0.6, h * 1.3), h * 1.3};
        case Shape::Interstate:
            return {std::max(w + h * 0.85, h * 1.7), h * 1.7};
        case Shape::Badge:
            return {std::max(w + h * 0.65, h * 1.65), h * 1.6};
        case Shape::Rectangle:
            break;
    }
    return {std::max(w + h * 0.5, h * 1.3), h * 1.25};
}

double shield_text_offset(Shape shape) { return shape == Shape::Interstate ? 0.07 : 0; }
