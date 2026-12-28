#include "map_tile_manager.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_set>
#include <utility>

#include "core/core_thread.h"
#include "tile_selection.h"

/** The longest time for the fading in milliseconds, there are no frames if the window can't be seen */
static constexpr int max_fading = 5000;
/** The longest step of the fading in seconds, it would be a jump if a frame takes too long */
static constexpr double max_fade_step = 0.05;

MapTileManager::MapTileManager(QObject *parent) : QAbstractListModel(parent) {
    setThreads(0);
    m_pool.setThreadPriority(QThread::LowPriority);
    m_upload_timer.setInterval(16);
    connect(&m_upload_timer, &QTimer::timeout, this, &MapTileManager::upload);
    m_wait_timer.setSingleShot(true);
    connect(&m_wait_timer, &QTimer::timeout, this, [this] { m_fade ? finishFade() : showNext(false); });
    connect(this, &MapTileManager::styleChanged, this, &MapTileManager::fadeChanged);
    connect(this, &MapTileManager::limitsChanged, this, &MapTileManager::useLimits);
}

void MapTileManager::setThreads(int threads) {
    m_threads = threads;
    /* leave some processing power to the user interface and the navigation */
    m_pool.setMaxThreadCount(threads > 0 ? threads : std::clamp(QThread::idealThreadCount() - 2, 1, 4));
    emit limitsChanged();
}

MapTileManager::~MapTileManager() {
    cancelJobs();
    /* the maps may be destroyed after this */
    m_pool.waitForDone();
}

void MapTileManager::cancelJobs(Picture &picture) {
    for (auto &[key, job] : picture.jobs) *job.canceled = true;
    picture.jobs.clear();
}

void MapTileManager::cancelJobs() {
    cancelJobs(m_shown);
    cancelJobs(m_next);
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
        reloadMaps();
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
    m_shown.style = std::move(style);
    emit styleChanged();
    scheduleUpdate();
}

void MapTileManager::reloadMaps() {
    if (m_navit) setMaps(m_navit->getNavit().getMaps().maps());
}

/** The jobs that are running end soon, and close the last maps if nobody else needs them */
void MapTileManager::setMaps(std::vector<Map> maps) {
    if (m_builder && m_builder->maps() == maps) return;
    cancelJobs();
    m_builder = std::make_shared<TileBuilder>(std::move(maps));
    m_maps_count++;
    removeOutdated();
    scheduleUpdate();
}

void MapTileManager::loadStyle() {
    std::shared_ptr<const MapStyle> style;
    CoreThread::run(
        [&] {
            if (Layout *layout = m_navit->getNavit().getCurrentLayout()) style = MapStyle::fromLayout(*layout);
        },
        true);
    if (style) setStyle(std::move(style));
}

void MapTileManager::reloadStyle() {
    if (m_navit) loadStyle();
}

void MapTileManager::setStyle(std::shared_ptr<const MapStyle> style) {
    if (m_fade) {
        /* the fading is short, and there would be three pictures in memory */
        m_queued_style = std::move(style);
        return;
    }
    if (m_next.style && *style == *m_next.style) return;
    cancelJobs();
    if (m_next.style) {
        for (int row = rowCount() - 1; row >= 0; row--) {
            if (m_tiles[row].next) removeRow(row);
        }
        m_next = {};
        m_wait_timer.stop();
        emit tilesChanged();
    }
    scheduleUpdate();
    /* there may be nothing to do, for example if the vehicle has left a short tunnel */
    if (!m_shown.style || *style != *m_shown.style) {
        if (m_fade_time > 0 && m_visible_count > 0) {
            m_next.style = std::move(style);
            m_wait_timer.start(m_max_wait);
            return;
        }
        m_shown.style = std::move(style);
    }
    emit styleChanged();
}

double MapTileManager::night() const {
    const auto is_dark = [](const Picture &picture) { return picture.style && picture.style->isDark() ? 1. : 0.; };
    return m_fade ? std::lerp(is_dark(m_shown), is_dark(m_next), *m_fade) : is_dark(m_shown);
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
    if (!m_camera || !m_builder || !m_shown.style || m_camera->viewport().width() <= 1) return;

    std::vector<TileKey> wanted = select_tiles(m_camera->camera());
    std::vector<TileKey> ahead = tilesAhead(m_camera->camera(), wanted);
    const int detail = detailForZoom(m_camera->camera().zoom, m_detail);
    if (wanted == m_wanted && ahead == m_ahead && detail == m_detail && pendingTiles()) return;
    m_wanted = std::move(wanted);
    m_ahead = std::move(ahead);
    m_detail = detail;
    m_update_count++;

    /* the ones that aren't needed any more */
    std::unordered_set<TileKey> needed(m_wanted.begin(), m_wanted.end());
    needed.insert(m_ahead.begin(), m_ahead.end());
    for (Picture *picture : {&m_shown, &m_next}) {
        std::erase_if(picture->jobs, [&](auto &entry) {
            if (needed.contains(entry.first)) return false;
            *entry.second.canceled = true;
            return true;
        });
    }

    if (isWaiting()) {
        /* What is shown may still be moved. Only holes are filled with the old style, before anything else. */
        for (const TileKey &key : m_wanted) {
            if (!isCovered(key)) requestTile(m_shown, key, 1);
        }
    }
    std::vector<TileKey> keys = m_wanted;
    keys.insert(keys.end(), m_ahead.begin(), m_ahead.end());
    int priority = 0;
    for (const TileKey &key : keys) requestTile(m_next.style ? m_next : m_shown, key, --priority);
    updateVisibility();
    updateNext();
}

/** Whether there is a tile in the current picture that shows a place, also if it has less details */
bool MapTileManager::isCovered(const TileKey &key) const {
    return std::ranges::any_of(m_shown.rows, [&](const auto &entry) { return entry.first.contains(key); });
}

/** Build a tile, unless it is there or on its way */
void MapTileManager::requestTile(Picture &picture, const TileKey &key, int priority) {
    if (const auto it = picture.rows.find(key); it != picture.rows.end()) {
        Tile &tile = m_tiles[it->second];
        tile.last_used = m_update_count;
        /* an old one is shown until the new one is there */
        if (tile.data->style == picture.style && tile.data->detail == m_detail && tile.maps == m_maps_count) return;
    }
    if (const auto job = picture.jobs.find(key); job != picture.jobs.end()) {
        if (job->second.detail == m_detail) return;
        *job->second.canceled = true;
        picture.jobs.erase(job);
    }
    startJob(picture, key, priority);
}

/** The tiles that come into view next, see select_tiles_ahead(). Has to be called once for each move of the camera. */
std::vector<TileKey> MapTileManager::tilesAhead(const MapCamera &camera, const std::vector<TileKey> &wanted) {
    const double seconds = m_move_timer.isValid() ? m_move_timer.restart() / 1000.0 : 0;
    if (!m_move_timer.isValid()) m_move_timer.start();
    const QPointF moved = camera.center - m_last_center;
    m_last_center = camera.center;
    if (!m_watched) return {};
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

void MapTileManager::startJob(Picture &picture, const TileKey &key, int priority) {
    Job &job = picture.jobs[key];
    job.detail = m_detail;
    m_pool.start(
        [this, key, builder = m_builder, style = picture.style, canceled = job.canceled, detail = job.detail] {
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
    for (Picture *picture : {&m_shown, &m_next}) {
        const auto it = picture->jobs.find(key);
        if (it == picture->jobs.end() || it->second.canceled.get() != canceled) continue;
        it->second.result = std::move(data);
        setUploading(true);
        return;
    }
}

void MapTileManager::setUploading(bool uploading) {
    /* there are no pictures to wait for if nobody sees the map */
    if (!uploading || (m_paced && m_watched))
        m_upload_timer.stop();
    else if (!m_upload_timer.isActive())
        m_upload_timer.start();
    if (std::exchange(m_uploading, uploading) != uploading) emit uploadingChanged();
}

void MapTileManager::setPaced(bool paced) {
    if (std::exchange(m_paced, paced) != paced) setUploading(m_uploading);
}

void MapTileManager::setWatched(bool watched) {
    if (std::exchange(m_watched, watched) == watched) return;
    setUploading(m_uploading);
    if (!watched && m_fade) finishFade();
    /* not with the next event, there could be a picture before that */
    updateTiles();
}

/** Uploading many tiles at once would delay a frame */
void MapTileManager::upload() {
    int count = 0;
    std::vector<TileKey> keys = m_wanted;
    keys.insert(keys.end(), m_ahead.begin(), m_ahead.end());
    for (Picture *picture : {&m_shown, &m_next}) {
        for (const TileKey &key : keys) {
            const auto it = picture->jobs.find(key);
            if (it == picture->jobs.end() || !it->second.result) continue;
            if (count++ == m_uploads_per_frame) {
                /* there can be more of them with each picture, for example on a motorway */
                evict();
                return;
            }
            std::unique_ptr<TileMeshData> data = std::move(it->second.result);
            picture->jobs.erase(it);
            addTile(*picture, std::move(data));
        }
    }
    setUploading(false);
    if (count) {
        evict();
        updateVisibility();
        updateNext();
    }
}

/** Find out whether the next picture can be shown */
void MapTileManager::updateNext() {
    if (!isWaiting()) return;
    if (isTooLarge()) evict();
    if (isTooLarge()) return showNext(false);
    const bool complete = std::ranges::all_of(m_wanted, [this](const TileKey &key) {
        const auto it = m_next.rows.find(key);
        if (it == m_next.rows.end()) return false;
        const Tile &tile = m_tiles[it->second];
        return tile.data->detail == m_detail && tile.maps == m_maps_count;
    });
    if (complete) startFade();
}

void MapTileManager::startFade() {
    if (!m_watched) return showNext(true);
    m_wait_timer.start(max_fading);
    cancelJobs(m_shown);
    m_fade = 0;
    updateVisibility();
    emit dataChanged(index(0), index(rowCount() - 1), {VisibleRole});
    emit fadeStarted();
    emit fadeChanged();
}

void MapTileManager::tick(double seconds) {
    if (!m_fade) return;
    *m_fade += std::min(seconds, max_fade_step) * 1000 / std::max(m_fade_time, 1);
    /* the sum of the steps isn't exact, 24 steps of 1/60 s would need one more frame */
    if (*m_fade < 1 - 1e-6)
        emit fadeChanged();
    else
        finishFade();
}

void MapTileManager::finishFade() {
    showNext(true);
    if (m_queued_style) setStyle(std::exchange(m_queued_style, nullptr));
}

/**
 * @brief Make the next picture the current one
 *
 * @param replace Whether all of the current one is removed. Otherwise only the tiles that are there twice are, and the
 * other ones are shown until they are built again.
 */
void MapTileManager::showNext(bool replace) {
    m_wait_timer.stop();
    cancelJobs(m_shown);
    m_fade.reset();
    for (int row = rowCount() - 1; row >= 0; row--) {
        const Tile &tile = m_tiles[row];
        if (!tile.next && (replace || m_next.rows.contains(tile.data->key))) removeRow(row);
    }
    for (Tile &tile : m_tiles) tile.next = false;
    m_next.rows.merge(m_shown.rows);
    m_shown = std::exchange(m_next, {});
    updateVisibility();
    if (!m_tiles.empty()) emit dataChanged(index(0), index(rowCount() - 1), {VisibleRole});
    emit styleChanged();
}

void MapTileManager::addTile(Picture &picture, std::unique_ptr<TileMeshData> data) {
    const TileKey key = data->key;
    if (const auto it = picture.rows.find(key); it != picture.rows.end()) removeRow(it->second);

    /* a renderer may get the tiles of another manager, too */
    static quint64 last_id = 0;
    Tile tile;
    tile.id = ++last_id;
    tile.bytes = data->bytes();
    tile.data = std::move(data);
    tile.next = &picture == &m_next;
    tile.last_used = m_update_count;
    tile.maps = m_maps_count;

    const int row = rowCount();
    m_bytes += tile.bytes;
    beginInsertRows({}, row, row);
    m_tiles.push_back(std::move(tile));
    picture.rows[key] = row;
    endInsertRows();
    updateVisibility();
}

void MapTileManager::removeRow(int row) {
    beginRemoveRows({}, row, row);
    Tile tile = std::move(m_tiles[row]);
    m_tiles.erase(m_tiles.begin() + row);
    (tile.next ? m_next : m_shown).rows.erase(tile.data->key);
    for (Picture *picture : {&m_shown, &m_next}) {
        for (auto &[key, other] : picture->rows) {
            if (other > row) other--;
        }
    }
    endRemoveRows();
    m_bytes -= tile.bytes;
}

/** Tiles of other maps are only useful as long as they are in view */
void MapTileManager::removeOutdated() {
    for (int row = rowCount() - 1; row >= 0; row--) {
        if (!m_tiles[row].visible && m_tiles[row].maps != m_maps_count) removeRow(row);
    }
}

void MapTileManager::clear() {
    while (!m_tiles.empty()) removeRow(rowCount() - 1);
    m_wanted.clear();
    m_ahead.clear();
    m_visible_count = 0;
    /* there is nothing left that has to be shown until the next style is there */
    m_wait_timer.stop();
    m_fade.reset();
    Picture next = std::exchange(m_next, {});
    if (m_queued_style) next.style = std::exchange(m_queued_style, nullptr);
    if (next.style) {
        m_shown.style = std::move(next.style);
        emit styleChanged();
    }
    emit tilesChanged();
}

void MapTileManager::updateVisibility() {
    std::unordered_set<TileKey> visible[2];
    for (const Picture *picture : {&m_shown, &m_next}) {
        const std::vector<TileKey> shown =
            replace_missing_tiles(m_wanted, [&](const TileKey &key) { return picture->rows.contains(key); });
        visible[picture == &m_next].insert(shown.begin(), shown.end());
    }
    for (int row = 0; row < rowCount(); row++) {
        Tile &tile = m_tiles[row];
        const bool is_visible = visible[tile.next].contains(tile.data->key);
        if (is_visible) tile.last_used = m_update_count;
        if (tile.visible == is_visible) continue;
        tile.visible = is_visible;
        emit dataChanged(index(row), index(row), {VisibleRole});
    }
    removeOutdated();
    m_visible_count = std::ranges::count_if(m_tiles, [this](const Tile &tile) { return isShown(tile); });
    emit tilesChanged();
}

/** There can be fewer tiles than before, and a parked vehicle doesn't need any other ones */
void MapTileManager::useLimits() {
    const int count = rowCount();
    evict();
    /* the graphics hardware only forgets them with the next picture */
    if (rowCount() != count) emit tilesChanged();
}

/** Forget the tiles that weren't used for the longest time */
void MapTileManager::evict() {
    /* a big view up to the horizon needs almost all of them, the ones that were just in view should be kept, too */
    const int max_tiles = std::max(m_max_tiles, 2 * static_cast<int>(m_wanted.size()));
    while (rowCount() > max_tiles || isTooLarge()) {
        const auto oldest = std::ranges::min_element(m_tiles, {}, &Tile::last_used);
        /* never remove what is in view, there would be holes in the map */
        if (oldest == m_tiles.end() || oldest->visible || oldest->last_used == m_update_count) return;
        removeRow(oldest - m_tiles.begin());
    }
}

int MapTileManager::visibleMeshes() const {
    int ret = 0;
    for (const Tile &tile : m_tiles) {
        if (isShown(tile)) ret += tile.data->buildings.isEmpty() ? 1 : 2;
    }
    return ret;
}

LabelSource MapTileManager::labelSource() const {
    LabelSource ret;
    const std::vector<TileKey> keys = visibleKeys();
    for (const Tile &tile : m_tiles) {
        if (!isShown(tile)) continue;
        /* a tile that replaces a missing one is below the tiles next to that one, and so are its labels */
        std::vector<TileKey> above;
        std::ranges::copy_if(keys, std::back_inserter(above), [&](const TileKey &key) {
            return key != tile.data->key && tile.data->key.contains(key);
        });
        ret.tiles.push_back({tile.data, std::move(above)});
    }
    return ret;
}

std::vector<TileKey> MapTileManager::visibleKeys() const {
    std::vector<TileKey> ret;
    for (const Tile &tile : m_tiles) {
        if (isShown(tile)) ret.push_back(tile.data->key);
    }
    return ret;
}

std::vector<TileMeshes> MapTileManager::meshes(bool next) const {
    std::vector<TileMeshes> ret;
    ret.reserve(m_tiles.size());
    for (const Tile &tile : m_tiles) {
        if (tile.next == next)
            ret.push_back({tile.id, tile.data->key, tile.visible, tile.data->ground, tile.data->buildings});
    }
    return ret;
}

int MapTileManager::tileDetail(const TileKey &key) const {
    const auto it = m_shown.rows.find(key);
    return it == m_shown.rows.end() ? -1 : m_tiles[it->second].data->detail;
}

const MapStyle *MapTileManager::tileStyle(const TileKey &key) const {
    const auto it = m_shown.rows.find(key);
    return it == m_shown.rows.end() ? nullptr : m_tiles[it->second].data->style.get();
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
            return isShown(tile);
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
