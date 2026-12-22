#include "label_overlay_controller.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QUrl>

/** Time between two updates of the selection in milliseconds */
static constexpr int select_interval = 120;

/** Distance between two labels of the same street in pixels */
static constexpr double repeat_distance = 260;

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
            if (!m_rows.empty()) emit dataChanged(index(0), index(count() - 1), {ColorRole, HaloRole});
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

QRectF LabelOverlayController::labelBox(const TileLabel &label) {
    const QSizeF text = label.text.isEmpty() ? QSizeF(0, 0) : textSize(label.text, label.textSize);
    const double marker = label.icon.isEmpty() ? label.radius : label.iconSize / 2.0;
    if (marker <= 0) return QRectF(-text.width() / 2, -text.height() / 2, text.width(), text.height());

    /* the text is on the right of the icon */
    QRectF box(-marker, -marker, marker * 2, marker * 2);
    if (!text.isEmpty()) box |= QRectF(marker + 2, -text.height() / 2, text.width(), text.height());
    return box;
}

std::vector<int> LabelOverlayController::selectLabels(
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

    QHash<QString, QList<QPointF>> streets;
    std::vector<int> ret;
    const QRectF screen(QPointF(0, 0), camera.viewport);
    /* labels would pile up at the horizon */
    const double max_depth = camera.distance() * 2.5, max_town_depth = camera.distance() * 4;
    for (size_t i = 0; i < labels.size() && ret.size() < static_cast<size_t>(max_labels); i++) {
        const TileLabel &label = *labels[i];
        const std::optional<QPointF> position = camera.groundToScreen(label.coordinate);
        if (!position || !screen.contains(*position)) continue;
        if (camera.depth(label.coordinate) > (label.priority >= 200 ? max_depth : max_town_depth)) continue;

        if (label.line) {
            const auto it = streets.constFind(label.text);
            if (it != streets.constEnd() && std::ranges::any_of(*it, [&](const QPointF &other) {
                    return std::hypot(other.x() - position->x(), other.y() - position->y()) < repeat_distance;
                }))
                continue;
        }
        const QRectF box = labelBox(label).translated(*position).adjusted(-3, -2, 3, 2);
        const bool free = for_cells(box, [&](const std::vector<QRectF> &taken) {
            return std::ranges::none_of(taken, [&](const QRectF &other) { return other.intersects(box); });
        });
        if (!free) continue;
        for_cells(box, [&](std::vector<QRectF> &taken) {
            taken.push_back(box);
            return true;
        });
        if (label.line) streets[label.text].append(*position);
        ret.push_back(static_cast<int>(i));
    }
    return ret;
}

/** The colours can change while a label is shown */
static bool is_same(const TileLabel &a, const TileLabel &b) {
    return a.coordinate == b.coordinate && a.text == b.text && a.icon == b.icon && a.textSize == b.textSize;
}

/** The labels of the next picture replace the current ones now, and get their colours step by step */
void LabelOverlayController::beginFade() {
    for (Row &row : m_rows) {
        row.color = row.label.color;
        row.halo = row.label.halo;
    }
    updateSelection();
}

void LabelOverlayController::updateSelection() {
    if (!m_camera || !m_tiles) return;
    const std::vector<const TileLabel *> available = m_tiles->visibleLabels();

    QMultiHash<QString, int> rows;
    for (int row = 0; row < count(); row++) rows.insert(m_rows[row].label.text + m_rows[row].label.icon, row);
    const auto find_row = [&](const TileLabel &label) {
        const auto [begin, end] = rows.equal_range(label.text + label.icon);
        for (auto it = begin; it != end; ++it) {
            if (is_same(m_rows[*it].label, label)) return *it;
        }
        return -1;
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
        /* labels that are already shown are preferred, they would flicker otherwise */
        entries.push_back({label->priority - (row >= 0 ? 30 : 0), row, label});
    }
    std::ranges::stable_sort(entries, {}, &Entry::priority);
    std::vector<const TileLabel *> labels(entries.size());
    std::ranges::transform(entries, labels.begin(), &Entry::label);

    std::vector<bool> keep(m_rows.size());
    std::vector<const TileLabel *> added;
    for (int i : selectLabels(labels, m_camera->camera(), m_max_labels)) {
        const int row = entries[i].row;
        if (row < 0) {
            added.push_back(labels[i]);
            continue;
        }
        keep[row] = true;
        TileLabel &shown = m_rows[row].label;
        if (shown.color == labels[i]->color && shown.halo == labels[i]->halo) continue;
        shown.color = labels[i]->color;
        shown.halo = labels[i]->halo;
        emit dataChanged(index(row), index(row), {ColorRole, HaloRole});
    }

    const int previous_count = count();
    for (int row = previous_count - 1; row >= 0; row--) {
        if (keep[row]) continue;
        beginRemoveRows({}, row, row);
        m_rows.erase(m_rows.begin() + row);
        endRemoveRows();
    }
    if (!added.empty()) {
        beginInsertRows({}, count(), count() + static_cast<int>(added.size()) - 1);
        for (const TileLabel *label : added) {
            m_rows.push_back(
                {*label, label->color, label->halo, labelBox(*label),
                 m_camera->camera().groundToScreen(label->coordinate).value_or(QPointF())});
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
    for (const Row &row : m_rows) {
        /* icons are small for a finger */
        if (!row.label.poi || !row.box.translated(row.position).adjusted(-6, -6, 6, 6).contains(x, y)) continue;
        return {
            {"text", row.label.text},
            {"coordinate", row.label.coordinate.toPoint()},
            {"position", row.position.toPoint()}};
    }
    return {};
}

int LabelOverlayController::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : count(); }

static QColor color_or(const QColor &color, const QColor &fallback) { return color.isValid() ? color : fallback; }

/** The colour for now, the map may be changing its colours */
QColor LabelOverlayController::mixColor(const QColor &from, const QColor &to) const {
    const std::optional<double> part = m_tiles ? m_tiles->fade() : std::nullopt;
    if (!part) return to;
    const auto mix = [&](float a, float b) { return std::lerp(a, b, static_cast<float>(*part)); };
    return QColor::fromRgbF(
        mix(from.redF(), to.redF()), mix(from.greenF(), to.greenF()), mix(from.blueF(), to.blueF()),
        mix(from.alphaF(), to.alphaF()));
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
            return row.label.text;
        case IconRole:
            return row.label.icon.isEmpty() ? QUrl() : QUrl::fromLocalFile(row.label.icon);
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
        default:
            return {};
    }
}

QHash<int, QByteArray> LabelOverlayController::roleNames() const {
    return {{XRole, "labelX"},          {YRole, "labelY"},          {TextRole, "labelText"}, {IconRole, "labelIcon"},
            {IconSizeRole, "iconSize"}, {TextSizeRole, "textSize"}, {RadiusRole, "radius"},  {ColorRole, "labelColor"},
            {HaloRole, "haloColor"},    {CenteredRole, "centered"}};
}
