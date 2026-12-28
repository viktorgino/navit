#include "map_rhi_item.h"

#include <limits>
#include <utility>

namespace {

/** Belongs to the thread that renders, like everything in it */
class MapRhiItemRenderer : public QQuickRhiItemRenderer {
   public:
    explicit MapRhiItemRenderer(std::shared_ptr<std::atomic<quint64>> count) : m_picture_count(std::move(count)) {}

   protected:
    /* the MapRenderer finds out itself what has changed */
    void initialize(QRhiCommandBuffer *) override {}

    /** The thread of the user interface waits for this */
    void synchronize(QQuickRhiItem *item) override {
        if (std::exchange(m_is_new, false)) tellGraphics(static_cast<MapRhiItem *>(item));
        m_renderer.setFrame(static_cast<MapRhiItem *>(item)->nextFrame());
    }

    void render(QRhiCommandBuffer *commands) override {
        m_renderer.render(rhi(), commands, renderTarget());
        ++*m_picture_count;
        if (m_renderer.isWaiting()) update();
    }

   private:
    MapRenderer m_renderer;
    bool m_is_new = true;
    std::shared_ptr<std::atomic<quint64>> m_picture_count;

    void tellGraphics(MapRhiItem *item) const {
        const QRhiDriverInfo info = rhi()->driverInfo();
        const bool is_software = info.deviceType == QRhiDriverInfo::CpuDevice;
        QMetaObject::invokeMethod(
            item,
            [item, name = QString::fromUtf8(info.deviceName), is_software] {
                emit item->graphicsFound(name, is_software);
            },
            Qt::QueuedConnection);
    }
};

}  // namespace

MapRhiItem::MapRhiItem(QQuickItem *parent) : QQuickRhiItem(parent) {
    connect(this, &MapRhiItem::colorsChanged, this, &MapRhiItem::updatePicture);
}

QQuickRhiItemRenderer *MapRhiItem::createRenderer() { return new MapRhiItemRenderer(m_picture_count); }

MapRenderer::Frame MapRhiItem::frame() const {
    MapRenderer::Frame frame;
    frame.horizon = m_horizon_color;
    frame.showBuildings = m_show_buildings;
    frame.fadeBuildings = m_fade_buildings;
    if (m_camera) {
        frame.camera = m_camera->camera();
        if (m_camera->vehicleValid())
            frame.vehicle = {m_camera->vehicleCoordinate(), m_camera->vehicleHeading(), m_camera->vehicleEstimated()};
    }
    if (m_tiles) {
        frame.background = m_tiles->background();
        frame.buildings = m_tiles->buildingColors();
        frame.tiles = m_tiles->meshes();
        if (const MapStyle *next = m_tiles->nextStyle())
            frame.next = {
                .background = next->background,
                .buildings = next->buildings,
                .tiles = m_tiles->nextMeshes(),
                .part = static_cast<float>(m_tiles->fade().value_or(0))};
        frame.uploads = m_tiles->uploadsPerFrame();
    }
    if (m_route) {
        for (const OtherRoute &other : m_route->others())
            frame.routes.push_back({other.ribbon, m_other_route_color, m_other_route_border_color, other.start});
        /* on top of the others */
        if (!m_route->isEmpty())
            frame.routes.push_back({m_route->ribbon(), m_route_color, m_route_border_color, m_route->start(), true});
    }
    if (m_labels) frame.labels = m_labels->streetMesh();
    return frame;
}

MapRenderer::Frame MapRhiItem::nextFrame() {
    MapRenderer::Frame ret = frame();
    if (std::exchange(m_upload_all, false)) ret.uploads = std::numeric_limits<int>::max();
    return ret;
}

void MapRhiItem::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::cameraChanged, this, &MapRhiItem::updatePicture);
        connect(camera, &MapCameraController::vehicleChanged, this, &MapRhiItem::updatePicture);
    }
    updatePicture();
    emit cameraChanged();
}

void MapRhiItem::setTiles(MapTileManager *tiles) {
    if (m_tiles == tiles) return;
    if (m_tiles) disconnect(m_tiles, nullptr, this, nullptr);
    m_tiles = tiles;
    if (tiles) {
        connect(tiles, &MapTileManager::tilesChanged, this, &MapRhiItem::updatePicture);
        connect(tiles, &MapTileManager::fadeChanged, this, &MapRhiItem::updatePicture);
    }
    updatePicture();
    emit tilesChanged();
}

void MapRhiItem::setRoute(MapRoute *route) {
    if (m_route == route) return;
    if (m_route) disconnect(m_route, nullptr, this, nullptr);
    m_route = route;
    if (route) {
        connect(route, &MapRoute::routeChanged, this, &MapRhiItem::updatePicture);
        connect(route, &MapRoute::startChanged, this, &MapRhiItem::updatePicture);
        connect(route, &MapRoute::othersChanged, this, &MapRhiItem::updatePicture);
    }
    updatePicture();
    emit routeChanged();
}

void MapRhiItem::setLabels(LabelOverlayController *labels) {
    if (m_labels == labels) return;
    if (m_labels) disconnect(m_labels, nullptr, this, nullptr);
    m_labels = labels;
    if (labels) connect(labels, &LabelOverlayController::streetsChanged, this, &MapRhiItem::updatePicture);
    updatePicture();
    emit labelsChanged();
}

void MapRhiItem::updatePicture() {
    if (m_watched)
        update();
    else
        m_missed = true;
}

void MapRhiItem::setWatched(bool watched) {
    if (m_watched == watched) return;
    m_watched = watched;
    if (watched && std::exchange(m_missed, false)) {
        m_upload_all = true;
        update();
    }
    emit watchedChanged();
}

void MapRhiItem::setShowBuildings(bool show) {
    if (m_show_buildings == show) return;
    m_show_buildings = show;
    updatePicture();
    emit showBuildingsChanged();
}

void MapRhiItem::setFadeBuildings(bool fade) {
    if (m_fade_buildings == fade) return;
    m_fade_buildings = fade;
    updatePicture();
    emit fadeBuildingsChanged();
}
