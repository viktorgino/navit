#pragma once

#include <QtQml/qqmlregistration.h>
#include <QPointer>
#include <QQuickRhiItem>

#include "map_camera_controller.h"
#include "map_tile_manager.h"

/**
 * @brief Shows the map in Qt Quick, drawn by MapRenderer
 *
 * The tiles and the camera belong to the thread of the user interface, the MapRenderer to the one that renders. They
 * are only copied while the user interface waits, see QQuickRhiItemRenderer::synchronize().
 */
class MapRhiItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(MapTileManager *tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    /** Show buildings with their height if the map is tilted */
    Q_PROPERTY(bool showBuildings READ showBuildings WRITE setShowBuildings NOTIFY showBuildingsChanged)

   public:
    using QQuickRhiItem::QQuickRhiItem;

    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);
    MapTileManager *tiles() const { return m_tiles; }
    void setTiles(MapTileManager *tiles);
    bool showBuildings() const { return m_show_buildings; }
    void setShowBuildings(bool show);

   signals:
    void cameraChanged();
    void tilesChanged();
    void showBuildingsChanged();

   protected:
    QQuickRhiItemRenderer *createRenderer() override;

   private:
    QPointer<MapCameraController> m_camera;
    QPointer<MapTileManager> m_tiles;
    bool m_show_buildings = true;
};
