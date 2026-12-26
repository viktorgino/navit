#include "place_pins.h"

#include <algorithm>
#include <cmath>

#include <QCache>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>

#include "config_loader_layout.h"
#include "core/logging.h"

namespace {

/* Parts of the radius of the spot */
constexpr double ring_width = 0.13;
constexpr double picture_size = 0.64;

/** The diameter of the small ones, compared to the others */
constexpr double small_size = 0.7;

/** More than twice of what all pins need by day and by night on a screen with 2 x 2 pixels, in bytes */
constexpr qsizetype cache_size = 8 << 20;
/** The address of an image can come from everywhere, a pin never needs so many pixels */
constexpr int max_pixels = 1024;

const QString ring_key = QStringLiteral("ring"), picture_key = QStringLiteral("picture");
const QString default_group = QStringLiteral("public");
/** For a tag whose class isn't in the table either */
const QString any_place = QStringLiteral("*");
/** An entry can be the same as another one, which can be the same as a third one */
constexpr int max_steps = 3;

bool is_name(const QString &text) {
    static const QRegularExpression name(QStringLiteral("\\A[a-z0-9_]+\\z"));
    return name.match(text).hasMatch();
}

QString hex(const QColor &color) { return color.name(QColor::HexArgb).mid(1); }

}  // namespace

int PlacePin::size(int icon_size, bool is_small) {
    const double diameter = icon_size * (1 + ring_width) * (is_small ? small_size : 1);
    return std::max(static_cast<int>(std::lround(diameter / 2)), 1) * 2;
}

QString PlacePin::url() const {
    return QStringLiteral("image://%1/%2-%3-%4-%5-%6")
        .arg(
            QLatin1StringView(image_provider), picture, hex(color), hex(ring), hex(foreground),
            is_small ? QStringLiteral("small") : QString());
}

std::optional<PlacePin> PlacePin::fromId(const QString &id) {
    const QStringList parts = id.split(QLatin1Char('-'));
    if (parts.size() != 5 || (!parts[0].isEmpty() && !is_name(parts[0]))) return {};
    const auto color = [&](int part) { return QColor::fromString(QLatin1Char('#') + parts[part]); };
    PlacePin ret{
        .picture = parts[0],
        .color = color(1),
        .ring = color(2),
        .foreground = color(3),
        .is_small = !parts[4].isEmpty()};
    if (!ret.color.isValid() || !ret.ring.isValid() || !ret.foreground.isValid()) return {};
    return ret;
}

QImage PlacePin::image(int pixels) const {
    static QMutex mutex;
    static QCache<QString, QImage> cache(cache_size);
    const QString key = url() + QLatin1Char('-') + QString::number(pixels);
    {
        const QMutexLocker locker(&mutex);
        if (const QImage *known = cache.object(key)) return *known;
    }
    /* two threads may draw the same one at the first time, that is better than waiting */
    const QImage ret = draw(pixels);
    const QMutexLocker locker(&mutex);
    cache.insert(key, new QImage(ret), ret.sizeInBytes());
    return ret;
}

QImage PlacePin::draw(int pixels, const QString &folder) const {
    pixels = std::clamp(pixels, 1, max_pixels);
    QImage ret(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    ret.fill(Qt::transparent);
    const QPointF middle(pixels / 2., pixels / 2.);
    const double radius = pixels / 2. / (1 + ring_width);

    QPainter painter(&ret);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(ring);
    painter.drawEllipse(middle, pixels / 2., pixels / 2.);
    painter.setBrush(color);
    painter.drawEllipse(middle, radius, radius);
    if (picture.isEmpty()) return ret;

    const QString file = QStringLiteral("%1/%2.svg").arg(folder, picture);
    QSvgRenderer renderer(file);
    if (!renderer.isValid()) {
        qCWarning(lcGraphics, "the picture %s can't be used, its places get a pin without it", qUtf8Printable(file));
        return ret;
    }
    QImage shape(ret.size(), ret.format());
    shape.fill(Qt::transparent);
    QPainter shape_painter(&shape);
    const QPointF corner(radius * picture_size, radius * picture_size);
    renderer.render(&shape_painter, QRectF(middle - corner, middle + corner));
    shape_painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    shape_painter.fillRect(shape.rect(), foreground);
    shape_painter.end();
    painter.drawImage(0, 0, shape);
    return ret;
}

const PlaceIcons &PlaceIcons::instance() {
    static const PlaceIcons ret = load(QString::fromLatin1(PlacePin::pictures) + QStringLiteral("/places.json"));
    return ret;
}

PlaceIcons PlaceIcons::load(const QString &path) {
    PlaceIcons ret;
    QStringList problems;
    QFile file(path);
    QJsonObject table;
    if (file.open(QIODevice::ReadOnly)) {
        QJsonParseError error;
        table = QJsonDocument::fromJson(file.readAll(), &error).object();
        if (error.error != QJsonParseError::NoError)
            problems += QStringLiteral("%1 at character %2").arg(error.errorString()).arg(error.offset);
        else if (table.isEmpty())
            problems += QStringLiteral("it is empty");
    }
    else {
        problems += file.errorString();
    }

    const auto read_colors = [&](const QString &name) {
        /* always there, so that a damaged table still has pins that can be seen */
        PinColors colors{{ring_key, Qt::white}, {picture_key, Qt::white}, {default_group, QColor(0x55, 0x60, 0x6e)}};
        const QJsonObject object = table[QLatin1String("colors")][name].toObject();
        for (auto i = object.begin(); i != object.end(); ++i) {
            const QColor color = QColor::fromString(i.value().toString());
            if (color.isValid())
                colors[i.key()] = color;
            else
                problems += i.key();
        }
        return colors;
    };
    ret.m_day = read_colors(QStringLiteral("day"));
    ret.m_night = read_colors(QStringLiteral("night"));

    static const QHash<QString, PlaceRank> ranks{
        {QStringLiteral("important"), PlaceRank::Important}, {QStringLiteral("minor"), PlaceRank::Minor}};
    QJsonObject kinds = table[QLatin1String("kinds")].toObject();
    const QJsonObject tags = table[QLatin1String("tags")].toObject();
    for (auto i = tags.begin(); i != tags.end(); ++i) kinds.insert(i.key(), i.value());
    for (auto i = kinds.constBegin(); i != kinds.constEnd(); ++i) {
        QJsonValue value = i.value();
        for (int step = 0; step < max_steps && value.isString(); step++) value = kinds.value(value.toString());
        const QJsonObject object = value.toObject();
        const QString rank = object[QLatin1String("rank")].toString();
        Icon icon{
            .picture = object[QLatin1String("picture")].toString(),
            .group = object[QLatin1String("group")].toString(),
            .is_small = object[QLatin1String("small")].toBool(),
            .rank = ranks.value(rank, PlaceRank::Usual)};
        const ItemType type = ItemType::fromName(i.key().toStdString());
        const bool is_known = tags.contains(i.key()) || type != type_none;
        if (icon.rank != PlaceRank::Usual && type != type_none) ret.m_ranks[type] = icon.rank;
        if (!is_known || !is_name(icon.picture) || !ret.m_day.contains(icon.group) ||
            (!rank.isEmpty() && !ranks.contains(rank)))
            problems += i.key();
        if (!is_name(icon.picture)) icon.picture.clear();
        ret.m_icons.insert(i.key(), icon);
    }
    for (const QJsonValue &kind : table[QLatin1String("without_picture")].toArray()) ret.m_without += kind.toString();

    if (!problems.isEmpty()) {
        qCWarning(
            lcGraphics, "some pins for the map can't be used, %s: %s", qUtf8Printable(path),
            qUtf8Printable(problems.first(std::min<qsizetype>(problems.size(), 5)).join(QStringLiteral(", "))));
    }
    return ret;
}

const PlaceIcons::Icon *PlaceIcons::find(const QString &kind) const {
    static const Icon unknown{.picture = {}, .group = default_group};
    const auto end = m_icons.constEnd();
    auto found = m_icons.constFind(kind);
    if (const qsizetype equals = kind.indexOf(QLatin1Char('=')); equals >= 0) {
        if (found == end) found = m_icons.constFind(kind.first(equals + 1) + any_place);
        if (found == end) found = m_icons.constFind(any_place);
    }
    if (found != end) return &*found;
    return m_without.contains(kind) ? nullptr : &unknown;
}

const PlaceIcons::Icon &PlaceIcons::find(ItemType type, const QString &tag) const {
    const Icon *icon = type != type_none ? find(QString::fromLatin1(type.name())) : nullptr;
    if (icon && !icon->picture.isEmpty()) return *icon;
    /* any text with a "=" finds something */
    return *find(tag.contains(QLatin1Char('=')) ? tag : QStringLiteral("="));
}

PinColors PlaceIcons::colors(Layout &layout) const {
    PinColors ret = layout.isDark() ? m_night : m_day;
    const PinColors &own = layout.getPinColors();
    for (auto i = own.begin(); i != own.end(); ++i) ret[i.key()] = i.value();
    return ret;
}

std::optional<PlacePin> PlaceIcons::pin(ItemType type, const PinColors &colors) const {
    const Icon *icon = find(QString::fromLatin1(type.name()));
    return icon ? std::optional(pin(*icon, colors)) : std::nullopt;
}

PlacePin PlaceIcons::pin(const Icon &icon, const PinColors &colors) {
    return {
        .picture = icon.picture,
        .color = colors.value(icon.group, colors.value(default_group)),
        .ring = colors.value(ring_key),
        .foreground = colors.value(picture_key),
        .is_small = icon.is_small};
}
