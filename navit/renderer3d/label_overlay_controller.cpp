#include "label_overlay_controller.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QUrl>

#include "core/place_details.h"

/** Time between two updates of the selection in milliseconds */
static constexpr int select_interval = 120;

/** Distance between two labels of the same street in pixels */
static constexpr double repeat_distance = 260;

/** So many pins get their space before the names of the streets, in a large town there are more */
static constexpr std::size_t max_early_pins = 20;

LabelOverlayController::LabelOverlayController(QObject *parent) : QAbstractListModel(parent) {
    m_select_timer.setSingleShot(true);
    m_select_timer.setInterval(select_interval);
    connect(&m_select_timer, &QTimer::timeout, this, &LabelOverlayController::updateSelection);
}

void LabelOverlayController::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::cameraChanged, this, [this] {
            updatePositions();
            scheduleSelection();
        });
    }
    scheduleSelection();
    emit cameraChanged();
}

void LabelOverlayController::setTiles(MapTileManager *tiles) {
    if (m_tiles == tiles) return;
    if (m_tiles) disconnect(m_tiles, nullptr, this, nullptr);
    m_tiles = tiles;
    if (tiles) {
        connect(tiles, &MapTileManager::tilesChanged, this, &LabelOverlayController::scheduleSelection);
        connect(tiles, &MapTileManager::fadeStarted, this, &LabelOverlayController::beginFade);
        connect(tiles, &MapTileManager::fadeChanged, this, [this] {
            if (!m_rows.empty()) emit dataChanged(index(0), index(count() - 1), {ColorRole, HaloRole, OpacityRole});
        });
    }
    scheduleSelection();
    emit tilesChanged();
}

void LabelOverlayController::scheduleSelection() {
    if (!m_select_timer.isActive()) m_select_timer.start();
}

QSizeF LabelOverlayController::textSize(const QString &text, int pixels) {
    static QHash<std::pair<QString, int>, QSizeF> cache;
    const std::pair key(text, pixels);
    if (const auto it = cache.constFind(key); it != cache.constEnd()) return *it;
    if (cache.size() > 20000) cache.clear();

    QFont font = QGuiApplication::font();
    font.setPixelSize(std::max(pixels, 1));
    const QFontMetricsF metrics(font);
    QSizeF size(0, 0);
    for (const QString &line : text.split('\n')) {
        size.setWidth(std::max(size.width(), metrics.horizontalAdvance(line)));
        size.rheight() += metrics.height();
    }
    return cache[key] = size;
}

QRectF LabelOverlayController::labelBox(const TileLabel &label, bool only_icon) {
    const QSizeF text = label.text.isEmpty() || only_icon ? QSizeF(0, 0) : textSize(label.text, label.textSize);
    const double marker = label.icon.isEmpty() ? label.radius : label.iconSize / 2.0;
    if (marker <= 0) return QRectF(-text.width() / 2, -text.height() / 2, text.width(), text.height());

    /* the text is on the right of the icon */
    QRectF box(-marker, -marker, marker * 2, marker * 2);
    if (!text.isEmpty()) box |= QRectF(marker + 2, -text.height() / 2, text.width(), text.height());
    return box;
}

std::vector<LabelOverlayController::Selected> LabelOverlayController::selectLabels(
    const std::vector<const TileLabel *> &labels, const MapCamera &camera, int max_labels) {
    /* the places that are taken, by the cells of a grid */
    constexpr double cell = 64;
    std::unordered_map<int, std::vector<QRectF>> grid;
    const auto for_cells = [&](const QRectF &box, const auto &function) {
        for (int x = std::floor(box.left() / cell); x <= std::floor(box.right() / cell); x++) {
            for (int y = std::floor(box.top() / cell); y <= std::floor(box.bottom() / cell); y++) {
                if (!function(grid[y * 4096 + x])) return false;
            }
        }
        return true;
    };

    const auto is_free = [&](const QRectF &box) {
        return for_cells(box, [&](const std::vector<QRectF> &taken) {
            return std::ranges::none_of(taken, [&](const QRectF &other) { return other.intersects(box); });
        });
    };
    const auto take = [&](const QRectF &box) {
        for_cells(box, [&](std::vector<QRectF> &taken) {
            taken.push_back(box);
            return true;
        });
    };

    QHash<QString, QList<QPointF>> streets;
    std::vector<Selected> ret;
    const std::size_t max_count = std::max(max_labels, 0);
    const QRectF screen(QPointF(0, 0), camera.viewport);
    /* labels would pile up at the horizon */
    const double max_depth = camera.distance() * 2.5, max_town_depth = camera.distance() * 4;
    const auto is_town = [](const TileLabel &label) { return label.priority < 200; };
    const auto position_of = [&](const TileLabel &label) {
        std::optional<QPointF> position = camera.groundToScreen(label.coordinate);
        if (!position || !screen.contains(*position) ||
            camera.depth(label.coordinate) > (is_town(label) ? max_town_depth : max_depth))
            position.reset();
        return position;
    };
    const auto box_at = [](const TileLabel &label, QPointF position, bool only_icon) {
        return labelBox(label, only_icon).translated(position).adjusted(-3, -2, 3, 2);
    };
    const auto is_pin = [](const TileLabel &label) { return label.poi && !label.icon.isEmpty(); };

    /* The pins of important places that wait for their turn. Only the names of towns can still hide them. */
    std::unordered_map<const TileLabel *, QRectF> kept;
    const auto keep_pins = [&](std::size_t first, bool is_early) {
        const std::size_t limit = is_early ? max_early_pins : max_count;
        for (std::size_t i = first; i < labels.size() && kept.size() < limit && ret.size() + kept.size() < max_count;
             i++) {
            const TileLabel &label = *labels[i];
            if (!is_pin(label) || label.rank != PlaceRank::Important) continue;
            /* there are so many car parks that they would take all of the space */
            if (is_early ? label.type == type_poi_car_parking : label.name.isEmpty()) continue;
            const std::optional<QPointF> position = position_of(label);
            if (!position) continue;
            const QRectF box = box_at(label, *position, true);
            const auto overlaps = [&](const auto &other) { return other.second.intersects(box); };
            if (is_free(box) && std::ranges::none_of(kept, overlaps)) kept.emplace(&label, box);
        }
    };
    bool has_early = false, has_all = false;

    for (size_t i = 0; i < labels.size() && ret.size() < max_count; i++) {
        const TileLabel &label = *labels[i];
        const std::optional<QPointF> position = position_of(label);
        if (!position) continue;
        /* The name of a street often fits somewhere else, a petrol station is only here. The other important pins
         * with a name only come before the names of other places. */
        if (!is_town(label) && !std::exchange(has_early, true)) keep_pins(i, true);
        if (is_pin(label) && !std::exchange(has_all, true)) keep_pins(i, false);
        const bool was_kept = kept.erase(&label) > 0;
        if (!was_kept && ret.size() + kept.size() >= max_count) continue;

        if (label.line) {
            const auto it = streets.constFind(label.text);
            if (it != streets.constEnd() && std::ranges::any_of(*it, [&](const QPointF &other) {
                    return std::hypot(other.x() - position->x(), other.y() - position->y()) < repeat_distance;
                }))
                continue;
        }
        const auto fits = [&](const QRectF &box) {
            const auto overlaps = [&](const auto &other) { return other.second.intersects(box); };
            return is_free(box) && (is_town(label) || std::ranges::none_of(kept, overlaps));
        };
        bool only_icon = false;
        QRectF box = box_at(label, *position, false);
        if (!fits(box)) {
            if (!is_pin(label) || label.text.isEmpty() || label.rank == PlaceRank::Minor) continue;
            only_icon = true;
            box = box_at(label, *position, true);
            if (!fits(box)) continue;
        }
        take(box);
        if (label.line) streets[label.text].append(*position);
        ret.push_back({.label = static_cast<int>(i), .only_icon = only_icon});
    }
    return ret;
}

/** Everything else can change while a label is shown, for example if there is another layout */
static bool is_same(const TileLabel &a, const TileLabel &b) { return a.coordinate == b.coordinate && a.text == b.text; }

static std::size_t place_hash(const TileLabel &label) {
    return qHashMulti(0, label.coordinate.x(), label.coordinate.y());
}

/** The labels of the next picture replace the current ones now, but it can only be seen step by step */
void LabelOverlayController::beginFade() {
    for (Row &row : m_rows) {
        row.color = row.label.color;
        row.halo = row.label.halo;
        row.opacity = row.leaving ? 0 : 1;
    }
    updateSelection();
}

void LabelOverlayController::updateSelection() {
    if (!m_camera || !m_tiles) return;
    const std::vector<const TileLabel *> available = m_tiles->visibleLabels();

    QMultiHash<std::size_t, int> rows;
    for (int row = 0; row < count(); row++) rows.insert(place_hash(m_rows[row].label), row);
    const auto find_row = [&](const TileLabel &label) {
        int ret = -1;
        const auto [begin, end] = rows.equal_range(place_hash(label));
        for (auto it = begin; it != end; ++it) {
            if (!is_same(m_rows[*it].label, label)) continue;
            ret = *it;
            if (m_rows[ret].label.icon == label.icon) break;
        }
        return ret;
    };

    struct Entry {
        int priority;
        int row; /**< The current row of the label, -1 if it isn't shown */
        const TileLabel *label;
    };
    std::vector<Entry> entries;
    entries.reserve(available.size());
    for (const TileLabel *label : available) {
        const int row = find_row(*label);
        entries.push_back({label->priority - (row >= 0 ? TileLabel::shown_bonus : 0), row, label});
    }
    std::ranges::stable_sort(entries, {}, &Entry::priority);
    std::vector<const TileLabel *> labels(entries.size());
    std::ranges::transform(entries, labels.begin(), &Entry::label);

    const bool fading = m_tiles->isFading();
    std::vector<bool> keep(m_rows.size());
    std::vector<std::pair<const TileLabel *, bool>> added;
    for (const auto &[i, only_icon] : selectLabels(labels, m_camera->camera(), m_max_labels)) {
        const int row = entries[i].row;
        /* a pin has other colours at night, the new one appears above the old one */
        if (row < 0 || (fading && m_rows[row].label.icon != labels[i]->icon)) {
            added.emplace_back(labels[i], only_icon);
            continue;
        }
        keep[row] = true;
        Row &shown = m_rows[row];
        if (shown.label == *labels[i] && shown.only_icon == only_icon && !shown.leaving) continue;
        shown.label = *labels[i];
        shown.box = labelBox(shown.label, only_icon);
        shown.only_icon = only_icon;
        shown.leaving = false;
        emit dataChanged(index(row), index(row));
    }

    const int previous_count = count();
    for (int row = previous_count - 1; row >= 0; row--) {
        if (keep[row]) continue;
        if (fading) {
            m_rows[row].leaving = true;
            continue;
        }
        beginRemoveRows({}, row, row);
        m_rows.erase(m_rows.begin() + row);
        endRemoveRows();
    }
    if (!added.empty()) {
        beginInsertRows({}, count(), count() + static_cast<int>(added.size()) - 1);
        for (const auto &[label, only_icon] : added) {
            m_rows.push_back(
                {.label = *label,
                 .box = labelBox(*label, only_icon),
                 .position = m_camera->camera().groundToScreen(label->coordinate).value_or(QPointF()),
                 .color = label->color,
                 .halo = label->halo,
                 .opacity = 0,
                 .only_icon = only_icon});
        }
        endInsertRows();
    }
    if (previous_count != count()) emit countChanged();
}

void LabelOverlayController::updatePositions() {
    if (m_rows.empty()) return;
    const MapCamera &camera = m_camera->camera();
    for (Row &row : m_rows) row.position = camera.groundToScreen(row.label.coordinate).value_or(QPointF(-10000, 0));
    emit dataChanged(index(0), index(count() - 1), {XRole, YRole});
}

QVariantMap LabelOverlayController::poiAt(double x, double y) const {
    constexpr double margin = 6; /* also for the texts, which aren't high */
    const Row *best = nullptr;
    double best_distance = 0;
    for (const Row &row : m_rows) {
        if (!row.label.poi || row.leaving) continue;
        const QRectF box = row.box.translated(row.position);
        const double beside = std::max({box.left() - x, x - box.right(), 0.});
        const double above = std::max({box.top() - y, y - box.bottom(), 0.});
        const bool is_near = std::hypot(x - row.position.x(), y - row.position.y()) <= m_reach;
        if (!is_near && std::max(beside, above) > margin) continue;
        /* the last rows are drawn above the others */
        const double distance = std::hypot(beside, above);
        if (best && distance > best_distance) continue;
        best = &row;
        best_distance = distance;
    }
    if (!best) return {};
    const auto position_of = [](const TileLabel &label) {
        return Point2i{qRound(label.coordinate.x()), qRound(label.coordinate.y())};
    };
    MapSymbol symbol{
        .type = best->label.type,
        .name = best->label.name,
        .position = position_of(best->label),
        .map = best->label.map,
        .icon = best->label.customIcon};
    /* Also the ones that aren't shown because there is no space. In units of the map, far more than the index needs. */
    constexpr double nearby = 200;
    for (const TileLabel *label : m_tiles ? m_tiles->visibleLabels() : std::vector<const TileLabel *>()) {
        const QPointF way = label->coordinate - best->label.coordinate;
        if (!label->poi || label->type != symbol.type || label->name != symbol.name || way.isNull()) continue;
        if (std::hypot(way.x(), way.y()) <= nearby) symbol.others.push_back(position_of(*label));
    }
    return {
        {"symbol", QVariant::fromValue(symbol)},
        {"position", best->position.toPoint()},
        {"exact", best_distance <= margin}};
}

int LabelOverlayController::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : count(); }

static QColor color_or(const QColor &color, const QColor &fallback) { return color.isValid() ? color : fallback; }

/** The value for now, the map may be changing to its next picture */
double LabelOverlayController::mix(double from, double to) const {
    return std::lerp(from, to, m_tiles ? m_tiles->fade().value_or(1) : 1);
}

QColor LabelOverlayController::mixColor(const QColor &from, const QColor &to) const {
    if (from == to || !m_tiles || !m_tiles->isFading()) return to;
    return QColor::fromRgbF(
        mix(from.redF(), to.redF()), mix(from.greenF(), to.greenF()), mix(from.blueF(), to.blueF()),
        mix(from.alphaF(), to.alphaF()));
}

static QUrl icon_url(const QString &icon) {
    if (icon.isEmpty()) return {};
    return icon.startsWith(QLatin1StringView("image:")) ? QUrl(icon) : QUrl::fromLocalFile(icon);
}

QVariant LabelOverlayController::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= count()) return {};
    const Row &row = m_rows[index.row()];
    switch (role) {
        case XRole:
            return row.position.x();
        case YRole:
            return row.position.y();
        case TextRole:
            return row.only_icon ? QString() : row.label.text;
        case IconRole:
            return icon_url(row.label.icon);
        case IconSizeRole:
            return row.label.icon.isEmpty() ? 0 : row.label.iconSize;
        case TextSizeRole:
            return std::max(row.label.textSize, 1);
        case RadiusRole:
            return row.label.icon.isEmpty() ? row.label.radius : 0;
        case ColorRole:
            return mixColor(color_or(row.color, Qt::black), color_or(row.label.color, Qt::black));
        case HaloRole:
            return mixColor(color_or(row.halo, Qt::white), color_or(row.label.halo, Qt::white));
        case CenteredRole:
            return row.label.icon.isEmpty() && row.label.radius <= 0;
        case OpacityRole:
            return mix(row.opacity, row.leaving ? 0 : 1);
        default:
            return {};
    }
}

QHash<int, QByteArray> LabelOverlayController::roleNames() const {
    return {
        {XRole, "labelX"},          {YRole, "labelY"},          {TextRole, "labelText"},      {IconRole, "labelIcon"},
        {IconSizeRole, "iconSize"}, {TextSizeRole, "textSize"}, {RadiusRole, "radius"},       {ColorRole, "labelColor"},
        {HaloRole, "haloColor"},    {CenteredRole, "centered"}, {OpacityRole, "labelOpacity"}};
}
