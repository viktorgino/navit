#include "label_overlay_controller.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QElapsedTimer>
#include <QHash>
#include <QUrl>

#include "core/place_details.h"

/** Time between two updates of the selection in milliseconds */
static constexpr int select_interval = 120;

LabelOverlayController::LabelOverlayController(QObject *parent) : QAbstractListModel(parent) {
    m_select_timer.setSingleShot(true);
    m_select_timer.setInterval(select_interval);
    connect(&m_select_timer, &QTimer::timeout, this, &LabelOverlayController::updateSelection);
    m_pool.setMaxThreadCount(1);
    m_pool.setThreadPriority(QThread::LowPriority);
    QElapsedTimer timer;
    timer.start();
    m_clock = [timer] { return static_cast<double>(timer.nsecsElapsed()) / 1e9; };
}

LabelOverlayController::~LabelOverlayController() { m_pool.waitForDone(); }

void LabelOverlayController::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::cameraChanged, this, [this] {
            updatePositions();
            scheduleSelection();
        });
        /* nothing is written below it */
        connect(camera, &MapCameraController::vehicleChanged, this, &LabelOverlayController::scheduleSelection);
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
            if (m_along_streets) emit streetsChanged();
        });
    }
    scheduleSelection();
    emit tilesChanged();
}

void LabelOverlayController::scheduleSelection() {
    if (!m_watched) return;
    if (!m_select_timer.isActive()) m_select_timer.start();
}

std::vector<LabelOverlayController::Selected> LabelOverlayController::selectLabels(
    const std::vector<const TileLabel *> &labels, const MapCamera &camera, int max_labels) {
    LabelRequest request{.camera = camera, .maxLabels = max_labels};
    std::vector<Selected> ret;
    for (const LabelChoice::Label &chosen : select_labels(request, labels).labels) {
        const auto index = std::ranges::find(labels, chosen.label) - labels.begin();
        ret.push_back({.label = static_cast<int>(index), .only_icon = chosen.onlyIcon});
    }
    return ret;
}

/** The labels of the next picture replace the current ones now, but it can only be seen step by step */
void LabelOverlayController::beginFade() {
    for (Row &row : m_rows) {
        row.color = row.label.color;
        row.halo = row.label.halo;
        row.opacity = row.leaving ? 0 : 1;
    }
    m_streets.beginFade();
    updateSelection();
}

LabelRequest LabelOverlayController::request() const {
    LabelRequest ret{.camera = m_camera->camera(), .source = m_tiles->labelSource(), .maxLabels = m_max_labels};
    for (const Row &row : m_rows)
        ret.labels.push_back({row.label.text, row.label.coordinate, row.only_icon, is_area_name(row.label)});
    ret.labels.insert(ret.labels.end(), m_outside.begin(), m_outside.end());
    return ret;
}

void LabelOverlayController::updateSelection() {
    if (!m_camera || !m_tiles || !m_watched) return;
    if (m_along_streets) return startJob();
    const LabelRequest wanted = request();
    show(std::make_shared<LabelChoice>(select_labels(wanted, sort_labels(wanted))));
}

/** Where the camera will be soon, if it moves */
std::optional<MapCamera> LabelOverlayController::cameraAhead() {
    const Seen current{m_camera->camera(), now()};
    /* two pictures are too close together to know how fast it is */
    constexpr double shortest = 0.08, longest = 1;
    if (!m_seen || current.time - m_seen->time >= shortest) m_seen_before = std::exchange(m_seen, current);
    if (!m_seen_before || current.time - m_seen_before->time > longest) return std::nullopt;
    return camera_ahead(m_seen_before->camera, current.camera, current.time - m_seen_before->time);
}

/** There are thousands of streets and places in a large town, that would take too long for the user interface */
void LabelOverlayController::startJob() {
    m_job_wanted = m_job_running;
    if (m_job_running) return;
    m_job_running = true;
    LabelRequest wanted = request();
    wanted.ahead = cameraAhead();
    wanted.obstacles = obstacles();
    wanted.now = now();
    m_streets.addTo(wanted);
    m_pool.start([this, worker = m_worker, number = m_job_count, wanted = std::move(wanted)]() mutable {
        auto choice = std::make_shared<LabelChoice>(worker->choose(std::move(wanted)));
        /* the destructor waits for this thread, so that this still exists */
        QMetaObject::invokeMethod(
            this,
            [this, number, choice] {
                m_job_running = false;
                if (number == m_job_count && m_camera && m_tiles && m_watched) show(choice);
                if (m_job_wanted || choice->isWaiting) scheduleSelection();
            },
            Qt::QueuedConnection);
    });
}

LabelChoice LabelOverlayController::Worker::choose(LabelRequest request) {
    std::vector<std::shared_ptr<const TileMeshData>> current;
    for (const LabelSource::Tile &tile : request.source.tiles) current.push_back(tile.data);
    if (!network || current != tiles) {
        tiles = std::move(current);
        network = StreetNetwork::create(request.source.streets(), request.source.tolerance(), *RoadShields::instance());
    }
    request.network = network;
    return select_labels(request, sort_labels(request), &shapes);
}

/** At once, or with the next picture */
void LabelOverlayController::show(std::shared_ptr<const LabelChoice> choice) {
    m_ready = std::move(choice);
    if (m_paced)
        emit changingChanged();
    else
        showReady();
}

void LabelOverlayController::showReady() {
    if (const auto choice = std::exchange(m_ready, nullptr)) {
        apply(*choice);
        updateAppearing();
        emit changingChanged();
    }
}

void LabelOverlayController::setPaced(bool paced) {
    if (std::exchange(m_paced, paced) == paced) return;
    emit pacedChanged();
    if (!paced) showReady();
}

void LabelOverlayController::setWatched(bool watched) {
    if (std::exchange(m_watched, watched) == watched) return;
    if (!watched) {
        m_select_timer.stop();
        m_ready = nullptr;
        emit changingChanged();
        return;
    }
    if (!m_camera || !m_tiles) return;
    updatePositions();
    updateSelection();
}

/** How much of a row can be seen, the user interface does this itself if there was no limit for the pictures */
double LabelOverlayController::appeared(const Row &row) const {
    return row.paced ? std::clamp((now() - row.since) / StreetLabels::appearing, 0.0, 1.0) : 1;
}

/** Let the new rows appear, has to be called once more when all of them are there */
void LabelOverlayController::updateAppearing() {
    const bool was_appearing = m_appearing;
    m_appearing = std::ranges::any_of(m_rows, [this](const Row &row) { return appeared(row) < 1; });
    if (!m_appearing && !was_appearing) return;
    if (!m_rows.empty()) emit dataChanged(index(0), index(count() - 1), {OpacityRole});
    if (m_appearing != was_appearing) emit changingChanged();
}

/** Show what was chosen */
void LabelOverlayController::apply(const LabelChoice &choice) {
    const MapCamera &camera = m_camera->camera();
    const double tolerance = camera.resolution() * same_place;
    /* Everything else can change while a label is shown, for example if there is another layout. In a tile with another
     * zoom level its place can be slightly different. */
    QMultiHash<QString, int> rows;
    for (int row = 0; row < count(); row++) rows.insert(m_rows[row].label.text, row);
    std::vector<bool> keep(m_rows.size());
    const auto find_row = [&](const TileLabel &label) {
        int ret = -1;
        const auto [begin, end] = rows.equal_range(label.text);
        for (auto it = begin; it != end; ++it) {
            if (keep[*it] || !is_same_place(m_rows[*it].label.coordinate, label.coordinate, tolerance)) continue;
            ret = *it;
            if (m_rows[ret].label.icon == label.icon) break;
        }
        return ret;
    };

    const bool fading = m_tiles->isFading();
    std::vector<int> found(choice.labels.size(), -1);
    for (std::size_t i = 0; i < choice.labels.size(); i++) {
        const TileLabel &label = *choice.labels[i].label;
        const int row = find_row(label);
        /* a pin has other colours at night, the new one appears above the old one */
        if (row < 0 || (fading && m_rows[row].label.icon != label.icon)) continue;
        keep[row] = true;
        found[i] = row;
    }
    /* what goes now has to be known before anything is added, the same name could be somewhere else in this picture */
    if (m_along_streets && !fading) {
        for (int row = 0; row < count(); row++) {
            if (!keep[row] && !m_rows[row].leaving) m_streets.hide(m_rows[row].label, false, now());
        }
        for (std::size_t i = 0; i < found.size(); i++) {
            if (found[i] < 0 || !choice.labels[i].onlyIcon || m_rows[found[i]].only_icon) continue;
            m_streets.hide(m_rows[found[i]].label, true, now());
        }
    }
    /* it can also have disappeared while this was chosen */
    const auto is_hidden = [&](const TileLabel &label, bool only_text) {
        return m_along_streets && !fading &&
               is_hidden_label(m_streets.hidden(), label, only_text, camera.resolution(), now());
    };

    bool is_complete = true;
    const QRectF screen(QPointF(0, 0), camera.viewport);
    m_outside.clear();
    std::vector<LabelChoice::Label> added;
    for (std::size_t i = 0; i < choice.labels.size(); i++) {
        LabelChoice::Label chosen = choice.labels[i];
        const TileLabel &label = *chosen.label;
        const int row = found[i];
        if (row < 0 && m_along_streets && !fading) {
            const QPointF position = camera.groundToScreen(label.coordinate).value_or(QPointF(-10000, 0));
            if (!label_box(label, chosen.onlyIcon).translated(position).intersects(screen)) {
                m_outside.push_back({label.text, label.coordinate, chosen.onlyIcon, is_area_name(label)});
                continue;
            }
        }
        if (row < 0 && is_hidden(label, false)) {
            is_complete = false;
            continue;
        }
        /* a pin gets its name later */
        const bool has_name = row >= 0 && !m_rows[row].only_icon;
        if (!chosen.onlyIcon && !has_name && !label.icon.isEmpty() && is_hidden(label, true)) {
            is_complete = false;
            chosen.onlyIcon = true;
        }
        if (row < 0) {
            added.push_back(chosen);
            continue;
        }
        Row &shown = m_rows[row];
        shown.rank = chosen.rank;
        if (shown.label == label && shown.only_icon == chosen.onlyIcon && !shown.leaving) continue;
        shown.position = camera.groundToScreen(label.coordinate).value_or(QPointF(-10000, 0));
        shown.label = label;
        shown.box = label_box(shown.label, chosen.onlyIcon);
        shown.name_is_new = shown.only_icon && !chosen.onlyIcon;
        shown.only_icon = chosen.onlyIcon;
        shown.leaving = false;
        emit dataChanged(index(row), index(row));
    }

    const int previous_count = count();
    for (int row = previous_count - 1; row >= 0; row--) {
        if (keep[row]) continue;
        if (fading)
            m_rows[row].leaving = true;
        else
            removeRow(row);
    }
    if (!added.empty()) {
        beginInsertRows({}, count(), count() + static_cast<int>(added.size()) - 1);
        for (const LabelChoice::Label &chosen : added) {
            const TileLabel &label = *chosen.label;
            m_rows.push_back(
                {.label = label,
                 .box = label_box(label, chosen.onlyIcon),
                 .position = camera.groundToScreen(label.coordinate).value_or(QPointF(-10000, 0)),
                 .color = label.color,
                 .halo = label.halo,
                 .opacity = 0,
                 .only_icon = chosen.onlyIcon,
                 .rank = chosen.rank,
                 .is_new = true,
                 .since = now(),
                 .paced = m_paced});
        }
        endInsertRows();
    }
    if (previous_count != count()) emit countChanged();
    if (!m_along_streets) return;
    is_complete &= m_streets.apply(choice, camera, others(), obstacles(), now());
    if (!is_complete) scheduleSelection();
    updateStreets();
}

void LabelOverlayController::removeRow(int row) {
    beginRemoveRows({}, row, row);
    m_rows.erase(m_rows.begin() + row);
    endRemoveRows();
}

void LabelOverlayController::updatePositions() {
    if (!m_watched) return;
    if (!m_rows.empty()) {
        const GroundProjection projection(m_camera->camera());
        for (Row &row : m_rows) row.position = projection.toScreen(row.label.coordinate).value_or(QPointF(-10000, 0));
        emit dataChanged(index(0), index(count() - 1), {XRole, YRole});
    }
    if (m_along_streets) updateStreets();
}

/** The rows that are on the screen */
std::vector<StreetLabels::Other> LabelOverlayController::others() const {
    std::vector<StreetLabels::Other> ret;
    ret.reserve(m_rows.size());
    for (int row = 0; row < count(); row++) {
        /* what fades out with the old picture can't be in the way of something in the next one */
        const bool is_leaving = m_rows[row].leaving;
        ret.push_back({is_leaving ? QRectF() : boxOf(row), m_rows[row].rank});
    }
    return ret;
}

/** Where nothing can be, the labels would be above it */
std::vector<QRectF> LabelOverlayController::obstacles() const {
    if (!m_camera->vehicleValid()) return {};
    const std::optional<QPointF> vehicle = m_camera->camera().groundToScreen(m_camera->vehicleCoordinate());
    if (!vehicle) return {};
    /* the arrow that shows it is larger if the map is tilted and it is in the lower half */
    const MapCamera &camera = m_camera->camera();
    const double size = 60 * camera.distance() / camera.depth(m_camera->vehicleCoordinate());
    return {QRectF(vehicle->x() - size / 2, vehicle->y() - size / 2, size, size)};
}

/**
 * The camera moves on while the labels are chosen. If a name has no space any more when they are there, another one
 * with the same name near by can't appear in the same picture, it would look like a jump.
 */
void LabelOverlayController::removeJumps() {
    const auto is_hidden = [&](const Row &row, bool only_text) {
        return is_hidden_label(m_streets.hidden(), row.label, only_text, m_camera->camera().resolution(), now());
    };
    for (int i = count() - 1; i >= 0; i--) {
        Row &row = m_rows[i];
        if (row.is_new && is_hidden(row, false)) {
            removeRow(i);
        }
        else if (
            (row.is_new || row.name_is_new) && !row.only_icon && !row.label.icon.isEmpty() && is_hidden(row, true)) {
            row.only_icon = true;
            row.box = label_box(row.label, true);
            emit dataChanged(index(i), index(i));
        }
    }
}

/** Move the names to their places on the screen, and remove everything that would overlap now */
void LabelOverlayController::updateStreets() {
    const std::vector<std::size_t> hidden = m_streets.update(m_camera->camera(), others(), obstacles(), now());
    if (!hidden.empty()) {
        /* from the last one to the first one, so that the indices stay right */
        for (std::size_t i = hidden.size(); i > 0; i--) {
            const int row = static_cast<int>(hidden[i - 1]);
            m_streets.hide(m_rows[row].label, false, now());
            removeRow(row);
        }
        if (!m_tiles->isFading()) removeJumps();
        emit countChanged();
        scheduleSelection();
    }
    for (Row &row : m_rows) row.is_new = row.name_is_new = false;
    if (std::exchange(m_changing, m_streets.isChanging()) != m_changing) emit changingChanged();
    emit streetsChanged();
}

void LabelOverlayController::tick() {
    if (!m_camera || !m_watched) return;
    if (m_appearing) updateAppearing();
    if (m_ready)
        showReady();
    else if (m_along_streets)
        updateStreets();
}

LabelMesh LabelOverlayController::streetMesh() {
    if (!m_along_streets || !m_tiles) return {};
    return m_streets.mesh(m_tiles->fade().value_or(1), m_tiles->night());
}

void LabelOverlayController::setAlongStreets(bool along) {
    if (m_along_streets == along) return;
    m_along_streets = along;
    m_job_count++;
    m_streets.clear();
    m_outside.clear();
    m_changing = false;
    m_ready = nullptr;
    scheduleSelection();
    emit alongStreetsChanged();
    emit streetsChanged();
    emit changingChanged();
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
            return mix(row.opacity, row.leaving ? 0 : 1) * appeared(row);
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
