#include "map_tile_manager.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_set>

#include "core/core_thread.h"
#include "tile_selection.h"

MapTileManager::MapTileManager(QObject *parent) : QAbstractListModel(parent) {
    /* leave some processing power to the user interface and the navigation */
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 2, 1, 4));
    m_pool.setThreadPriority(QThread::LowPriority);
    m_upload_timer.setInterval(16);
    connect(&m_upload_timer, &QTimer::timeout, this, &MapTileManager::upload);
}

MapTileManager::~MapTileManager() {
    cancelJobs();
    /* the maps may be destroyed after this */
    m_pool.waitForDone();
}

void MapTileManager::cancelJobs() {
    for (auto &[key, job] : m_jobs) *job.canceled = true;
    m_jobs.clear();
    m_pool.clear();
}

void MapTileManager::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    cancelJobs();
    m_pool.waitForDone();
    clear();
    m_builder.reset();
    m_navit = navit;
    if (navit) {
        loadMaps();
        loadStyle();
        const NavitSignals *signal = &navit->getNavit().getSignals();
        connect(signal, &NavitSignals::layoutChanged, this, &MapTileManager::reloadStyle);
        connect(signal, &NavitSignals::layersChanged, this, &MapTileManager::reloadStyle);
        connect(signal, &NavitSignals::mapsChanged, this, &MapTileManager::reloadMaps);
        scheduleUpdate();
    }
    emit navitChanged();
}

void MapTileManager::setSource(std::shared_ptr<TileBuilder> builder, std::shared_ptr<const MapStyle> style) {
    cancelJobs();
    m_pool.waitForDone();
    clear();
    m_builder = std::move(builder);
    m_style = std::move(style);
    emit styleChanged();
    scheduleUpdate();
}

void MapTileManager::loadMaps() {
    std::vector<Map> maps;
    CoreThread::run([&] { maps = m_navit->getNavit().get_mapset().maps(); }, true);
    m_builder = std::make_shared<TileBuilder>(std::move(maps));
}

void MapTileManager::reloadMaps() {
    if (!m_navit) return;
    cancelJobs();
    m_pool.waitForDone();
    clear();
    loadMaps();
    scheduleUpdate();
}

void MapTileManager::loadStyle() {
    std::shared_ptr<const MapStyle> style;
    CoreThread::run(
        [&] {
            if (Layout *layout = m_navit->getNavit().getCurrentLayout()) style = MapStyle::fromLayout(*layout);
        },
        true);
    if (!style) return;
    m_style = style;
    emit styleChanged();
}

void MapTileManager::reloadStyle() {
    if (!m_navit) return;
    loadStyle();
    cancelJobs();
    scheduleUpdate();
}

void MapTileManager::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::cameraChanged, this, &MapTileManager::scheduleUpdate);
        connect(camera, &MapCameraController::originChanged, this, [this] {
            if (!m_tiles.empty()) emit dataChanged(index(0), index(rowCount() - 1), {PositionRole});
        });
        scheduleUpdate();
    }
    emit cameraChanged();
}

/** The camera may change several times before the next frame */
void MapTileManager::scheduleUpdate() {
    if (m_update_queued) return;
    m_update_queued = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_update_queued = false;
            updateTiles();
        },
        Qt::QueuedConnection);
}

void MapTileManager::updateTiles() {
    if (!m_camera || !m_builder || !m_style || m_camera->viewport().width() <= 1) return;

    std::vector<TileKey> wanted = select_tiles(m_camera->camera());
    std::vector<TileKey> ahead = tilesAhead(m_camera->camera(), wanted);
    const int detail = detailForZoom(m_camera->camera().zoom, m_detail);
    if (wanted == m_wanted && ahead == m_ahead && detail == m_detail && !m_jobs.empty()) return;
    m_wanted = std::move(wanted);
    m_ahead = std::move(ahead);
    m_detail = detail;
    m_update_count++;

    /* the ones that aren't needed any more */
    std::unordered_set<TileKey> needed(m_wanted.begin(), m_wanted.end());
    needed.insert(m_ahead.begin(), m_ahead.end());
    std::erase_if(m_jobs, [&](auto &entry) {
        if (needed.contains(entry.first)) return false;
        *entry.second.canceled = true;
        return true;
    });

    std::vector<TileKey> keys = m_wanted;
    keys.insert(keys.end(), m_ahead.begin(), m_ahead.end());
    int priority = 0;
    for (const TileKey &key : keys) {
        priority--;
        if (const auto it = m_rows.find(key); it != m_rows.end()) {
            m_tiles[it->second].last_used = m_update_count;
            /* an old one is shown until the new one is there */
            if (m_tiles[it->second].data->style == m_style && m_tiles[it->second].data->detail == m_detail) continue;
        }
        if (const auto job = m_jobs.find(key); job != m_jobs.end()) {
            if (job->second.detail == m_detail) continue;
            *job->second.canceled = true;
            m_jobs.erase(job);
        }
        startJob(key, priority);
    }
    updateVisibility();
}

/** The tiles that come into view next, see select_tiles_ahead(). Has to be called once for each move of the camera. */
std::vector<TileKey> MapTileManager::tilesAhead(const MapCamera &camera, const std::vector<TileKey> &wanted) {
    const double seconds = m_move_timer.isValid() ? m_move_timer.restart() / 1000.0 : 0;
    if (!m_move_timer.isValid()) m_move_timer.start();
    const QPointF moved = camera.center - m_last_center;
    m_last_center = camera.center;
    if (seconds <= 0) return m_ahead;

    /* it stood still or jumped to another place */
    const double view = camera.resolution() * std::max(camera.viewport.width(), camera.viewport.height());
    if (seconds > 0.5 || std::hypot(moved.x(), moved.y()) > view) {
        m_velocity = {};
        return {};
    }
    /* the time between two frames isn't exact */
    m_velocity += (moved / seconds - m_velocity) * 0.3;
    return select_tiles_ahead(camera, m_velocity, wanted);
}

int MapTileManager::detailForZoom(double zoom, int current) {
    constexpr double hysteresis = 0.1;
    const int detail = std::clamp(static_cast<int>(std::floor(zoom + 0.5)), 0, TileKey::max_lod);
    if (current < 0 || current > TileKey::max_lod || std::abs(zoom - current) > 0.5 + hysteresis) return detail;
    return current;
}

void MapTileManager::startJob(const TileKey &key, int priority) {
    Job &job = m_jobs[key];
    job.style = m_style;
    job.detail = m_detail;
    m_pool.start(
        [this, key, builder = m_builder, style = m_style, canceled = job.canceled, detail = job.detail] {
            if (*canceled) return;
            std::shared_ptr<TileMeshData> data = builder->build(key, style, *canceled, detail);
            if (!data) return;
            /* the destructor waits for this thread, so that this still exists */
            QMetaObject::invokeMethod(
                this,
                [this, key, canceled, data] {
                    finishJob(key, canceled.get(), std::make_unique<TileMeshData>(std::move(*data)));
                },
                Qt::QueuedConnection);
        },
        priority);
}

void MapTileManager::finishJob(
    const TileKey &key, const std::atomic<bool> *canceled, std::unique_ptr<TileMeshData> data) {
    const auto it = m_jobs.find(key);
    if (it == m_jobs.end() || it->second.canceled.get() != canceled) return;
    it->second.result = std::move(data);
    if (!m_upload_timer.isActive()) m_upload_timer.start();
}

/** Uploading many tiles at once would delay a frame */
void MapTileManager::upload() {
    int count = 0;
    std::vector<TileKey> keys = m_wanted;
    keys.insert(keys.end(), m_ahead.begin(), m_ahead.end());
    for (const TileKey &key : keys) {
        const auto it = m_jobs.find(key);
        if (it == m_jobs.end() || !it->second.result) continue;
        if (count++ == m_uploads_per_frame) return;
        std::unique_ptr<TileMeshData> data = std::move(it->second.result);
        m_jobs.erase(it);
        addTile(std::move(data));
    }
    m_upload_timer.stop();
    if (count) {
        evict();
        updateVisibility();
    }
}

void MapTileManager::addTile(std::unique_ptr<TileMeshData> data) {
    const TileKey key = data->key;
    if (const auto it = m_rows.find(key); it != m_rows.end()) removeRow(it->second);

    /* a renderer may get the tiles of another manager, too */
    static quint64 last_id = 0;
    Tile tile;
    tile.id = ++last_id;
    tile.bytes = data->bytes();
    tile.data = std::move(data);
    tile.last_used = m_update_count;

    const int row = rowCount();
    m_bytes += tile.bytes;
    beginInsertRows({}, row, row);
    m_tiles.push_back(std::move(tile));
    m_rows[key] = row;
    endInsertRows();
    updateVisibility();
}

void MapTileManager::removeRow(int row) {
    beginRemoveRows({}, row, row);
    Tile tile = std::move(m_tiles[row]);
    m_tiles.erase(m_tiles.begin() + row);
    m_rows.erase(tile.data->key);
    for (auto &[key, other] : m_rows) {
        if (other > row) other--;
    }
    endRemoveRows();
    m_bytes -= tile.bytes;
}

void MapTileManager::clear() {
    while (!m_tiles.empty()) removeRow(rowCount() - 1);
    m_wanted.clear();
    m_ahead.clear();
    m_visible_count = 0;
    emit tilesChanged();
}

void MapTileManager::updateVisibility() {
    const std::vector<TileKey> shown =
        replace_missing_tiles(m_wanted, [this](const TileKey &key) { return m_rows.contains(key); });
    const std::unordered_set<TileKey> visible(shown.begin(), shown.end());
    for (int row = 0; row < rowCount(); row++) {
        Tile &tile = m_tiles[row];
        const bool is_visible = visible.contains(tile.data->key);
        if (is_visible) tile.last_used = m_update_count;
        if (tile.visible == is_visible) continue;
        tile.visible = is_visible;
        emit dataChanged(index(row), index(row), {VisibleRole});
    }
    m_visible_count = std::ranges::count_if(m_tiles, &Tile::visible);
    emit tilesChanged();
}

/** Forget the tiles that weren't used for the longest time */
void MapTileManager::evict() {
    /* a big view up to the horizon needs almost all of them, the ones that were just in view should be kept, too */
    const int max_tiles = std::max(m_max_tiles, 2 * static_cast<int>(m_wanted.size()));
    while (rowCount() > max_tiles || m_bytes > qsizetype(m_max_megabytes) * 1048576) {
        const auto oldest = std::ranges::min_element(m_tiles, {}, &Tile::last_used);
        /* never remove what is in view, there would be holes in the map */
        if (oldest == m_tiles.end() || oldest->visible || oldest->last_used == m_update_count) return;
        removeRow(oldest - m_tiles.begin());
    }
}

int MapTileManager::visibleMeshes() const {
    int ret = 0;
    for (const Tile &tile : m_tiles) {
        if (tile.visible) ret += tile.data->buildings.isEmpty() ? 1 : 2;
    }
    return ret;
}

std::vector<const TileLabel *> MapTileManager::visibleLabels() const {
    std::vector<const TileLabel *> ret;
    const std::vector<TileKey> keys = visibleKeys();
    for (const Tile &tile : m_tiles) {
        if (!tile.visible) continue;
        /* a tile that replaces a missing one is below the tiles next to that one, and so are its labels */
        std::vector<TileKey> above;
        std::ranges::copy_if(keys, std::back_inserter(above), [&](const TileKey &key) {
            return key != tile.data->key && tile.data->key.contains(key);
        });
        for (const TileLabel &label : tile.data->labels) {
            const bool hidden = std::ranges::any_of(above, [&](const TileKey &key) {
                return key.contains(TileKey::at(label.coordinate, TileKey::max_lod));
            });
            if (!hidden) ret.push_back(&label);
        }
    }
    return ret;
}

std::vector<TileKey> MapTileManager::visibleKeys() const {
    std::vector<TileKey> ret;
    for (const Tile &tile : m_tiles) {
        if (tile.visible) ret.push_back(tile.data->key);
    }
    return ret;
}

std::vector<TileMeshes> MapTileManager::meshes() const {
    std::vector<TileMeshes> ret;
    ret.reserve(m_tiles.size());
    for (const Tile &tile : m_tiles)
        ret.push_back({tile.id, tile.data->key, tile.visible, tile.data->ground, tile.data->buildings});
    return ret;
}

int MapTileManager::tileDetail(const TileKey &key) const {
    const auto it = m_rows.find(key);
    return it == m_rows.end() ? -1 : m_tiles[it->second].data->detail;
}

int MapTileManager::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_tiles.size());
}

QVariant MapTileManager::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= rowCount()) return {};
    const Tile &tile = m_tiles[index.row()];
    switch (role) {
        case GroundRole:
            return QVariant::fromValue(tile.data->ground);
        case BuildingsRole:
            return QVariant::fromValue(tile.data->buildings);
        case PositionRole:
            return m_camera ? m_camera->toScene(tile.data->key.origin()) : QVector3D();
        case VisibleRole:
            return tile.visible;
        case LodRole:
            return tile.data->key.lod;
        default:
            return {};
    }
}

QHash<int, QByteArray> MapTileManager::roleNames() const {
    return {
        {GroundRole, "ground"},
        {BuildingsRole, "buildings"},
        {PositionRole, "tilePosition"},
        {VisibleRole, "tileVisible"},
        {LodRole, "tileLod"}};
}
