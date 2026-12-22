#include "map_rhi_item.h"

#include "map_renderer.h"

namespace {

/** Belongs to the thread that renders, like everything in it */
class MapRhiItemRenderer : public QQuickRhiItemRenderer {
   protected:
    /* the MapRenderer finds out itself what has changed */
    void initialize(QRhiCommandBuffer *) override {}

    /** The thread of the user interface waits for this */
    void synchronize(QQuickRhiItem *item) override {
        const auto *map = static_cast<MapRhiItem *>(item);
        MapRenderer::Frame frame;
        if (map->camera()) frame.camera = map->camera()->camera();
        if (map->tiles()) {
            frame.background = map->tiles()->background();
            frame.tiles = map->tiles()->meshes();
        }
        frame.showBuildings = map->showBuildings();
        m_renderer.setFrame(std::move(frame));
    }

    void render(QRhiCommandBuffer *commands) override { m_renderer.render(rhi(), commands, renderTarget()); }

   private:
    MapRenderer m_renderer;
};

}  // namespace

QQuickRhiItemRenderer *MapRhiItem::createRenderer() { return new MapRhiItemRenderer; }

void MapRhiItem::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) connect(camera, &MapCameraController::cameraChanged, this, &QQuickItem::update);
    update();
    emit cameraChanged();
}

void MapRhiItem::setTiles(MapTileManager *tiles) {
    if (m_tiles == tiles) return;
    if (m_tiles) disconnect(m_tiles, nullptr, this, nullptr);
    m_tiles = tiles;
    if (tiles) {
        connect(tiles, &MapTileManager::tilesChanged, this, &QQuickItem::update);
        connect(tiles, &MapTileManager::styleChanged, this, &QQuickItem::update);
    }
    update();
    emit tilesChanged();
}

void MapRhiItem::setShowBuildings(bool show) {
    if (m_show_buildings == show) return;
    m_show_buildings = show;
    update();
    emit showBuildingsChanged();
}
