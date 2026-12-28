#include "map_rhi_item.h"

namespace {

/** Belongs to the thread that renders, like everything in it */
class MapRhiItemRenderer : public QQuickRhiItemRenderer {
   protected:
    /* the MapRenderer finds out itself what has changed */
    void initialize(QRhiCommandBuffer *) override {}

    /** The thread of the user interface waits for this */
    void synchronize(QQuickRhiItem *item) override {
        m_renderer.setFrame(static_cast<const MapRhiItem *>(item)->frame());
    }

    void render(QRhiCommandBuffer *commands) override {
        m_renderer.render(rhi(), commands, renderTarget());
        if (m_renderer.isWaiting()) update();
    }

   private:
    MapRenderer m_renderer;
};

}  // namespace

MapRhiItem::MapRhiItem(QQuickItem *parent) : QQuickRhiItem(parent) {
    connect(this, &MapRhiItem::colorsChanged, this, &QQuickItem::update);
}

QQuickRhiItemRenderer *MapRhiItem::createRenderer() { return new MapRhiItemRenderer; }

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

void MapRhiItem::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::cameraChanged, this, &QQuickItem::update);
        connect(camera, &MapCameraController::vehicleChanged, this, &QQuickItem::update);
    }
    update();
    emit cameraChanged();
}

void MapRhiItem::setTiles(MapTileManager *tiles) {
    if (m_tiles == tiles) return;
    if (m_tiles) disconnect(m_tiles, nullptr, this, nullptr);
    m_tiles = tiles;
    if (tiles) {
        connect(tiles, &MapTileManager::tilesChanged, this, &QQuickItem::update);
        connect(tiles, &MapTileManager::fadeChanged, this, &QQuickItem::update);
    }
    update();
    emit tilesChanged();
}

void MapRhiItem::setRoute(MapRoute *route) {
    if (m_route == route) return;
    if (m_route) disconnect(m_route, nullptr, this, nullptr);
    m_route = route;
    if (route) {
        connect(route, &MapRoute::routeChanged, this, &QQuickItem::update);
        connect(route, &MapRoute::startChanged, this, &QQuickItem::update);
        connect(route, &MapRoute::othersChanged, this, &QQuickItem::update);
    }
    update();
    emit routeChanged();
}

void MapRhiItem::setLabels(LabelOverlayController *labels) {
    if (m_labels == labels) return;
    if (m_labels) disconnect(m_labels, nullptr, this, nullptr);
    m_labels = labels;
    if (labels) connect(labels, &LabelOverlayController::streetsChanged, this, &QQuickItem::update);
    update();
    emit labelsChanged();
}

void MapRhiItem::setShowBuildings(bool show) {
    if (m_show_buildings == show) return;
    m_show_buildings = show;
    update();
    emit showBuildingsChanged();
}

void MapRhiItem::setFadeBuildings(bool fade) {
    if (m_fade_buildings == fade) return;
    m_fade_buildings = fade;
    update();
    emit fadeBuildingsChanged();
}
