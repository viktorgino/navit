#pragma once

#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <memory>

#include <QColor>
#include <QPointer>
#include <QQuickRhiItem>

#include "label_overlay_controller.h"
#include "map_camera_controller.h"
#include "map_renderer.h"
#include "map_route.h"
#include "map_tile_manager.h"

/**
 * @brief Shows the map in Qt Quick, drawn by MapRenderer
 *
 * Set #sampleCount to 4 for smooth edges. The tiles, the route and the camera belong to the thread of the user
 * interface, the MapRenderer to the one that renders. They are only copied while the user interface waits, see
 * QQuickRhiItemRenderer::synchronize().
 */
class MapRhiItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(MapTileManager *tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    Q_PROPERTY(MapRoute *route READ route WRITE setRoute NOTIFY routeChanged)
    /** Has the names and numbers along the streets */
    Q_PROPERTY(LabelOverlayController *labels READ labels WRITE setLabels NOTIFY labelsChanged)
    Q_PROPERTY(QColor routeColor MEMBER m_route_color NOTIFY colorsChanged)
    Q_PROPERTY(QColor routeBorderColor MEMBER m_route_border_color NOTIFY colorsChanged)
    /** Of the routes that can be chosen instead */
    Q_PROPERTY(QColor otherRouteColor MEMBER m_other_route_color NOTIFY colorsChanged)
    Q_PROPERTY(QColor otherRouteBorderColor MEMBER m_other_route_border_color NOTIFY colorsChanged)
    /** Colour of what is far away if the map is tilted */
    Q_PROPERTY(QColor horizonColor MEMBER m_horizon_color NOTIFY colorsChanged)
    /** Whether anybody can see the map. It isn't drawn as long as this is `false`, and then once if it has changed. */
    Q_PROPERTY(bool watched READ isWatched WRITE setWatched NOTIFY watchedChanged)
    /** Show buildings with their height if the map is tilted */
    Q_PROPERTY(bool showBuildings READ showBuildings WRITE setShowBuildings NOTIFY showBuildingsChanged)

    /** They get lower far away, and transparent where they hide the route or the vehicle */
    Q_PROPERTY(bool fadeBuildings READ fadeBuildings WRITE setFadeBuildings NOTIFY fadeBuildingsChanged)

   public:
    explicit MapRhiItem(QQuickItem *parent = nullptr);

    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);
    MapTileManager *tiles() const { return m_tiles; }
    void setTiles(MapTileManager *tiles);
    MapRoute *route() const { return m_route; }
    void setRoute(MapRoute *route);
    LabelOverlayController *labels() const { return m_labels; }
    void setLabels(LabelOverlayController *labels);
    bool isWatched() const { return m_watched; }
    void setWatched(bool watched);
    bool showBuildings() const { return m_show_buildings; }
    void setShowBuildings(bool show);
    bool fadeBuildings() const { return m_fade_buildings; }
    void setFadeBuildings(bool fade);

    /** Everything that is drawn, a copy that can be given to the thread that renders */
    MapRenderer::Frame frame() const;
    /** The same for the picture that is drawn next, this can only be called once for each */
    MapRenderer::Frame nextFrame();

    /** How often the map was drawn, to find out whether that was needed. Can be called from any thread. */
    quint64 pictureCount() const { return *m_picture_count; }

   signals:
    void cameraChanged();
    void tilesChanged();
    void routeChanged();
    void labelsChanged();
    void colorsChanged();
    void watchedChanged();
    /** @brief What draws the map, this is known with the first picture
     * @param software Whether that is the processor */
    void graphicsFound(const QString &name, bool software);
    void showBuildingsChanged();
    void fadeBuildingsChanged();

   protected:
    QQuickRhiItemRenderer *createRenderer() override;

   private:
    QPointer<MapCameraController> m_camera;
    QPointer<MapTileManager> m_tiles;
    QPointer<MapRoute> m_route;
    QPointer<LabelOverlayController> m_labels;
    QColor m_route_color;
    QColor m_route_border_color;
    QColor m_other_route_color;
    QColor m_other_route_border_color;
    QColor m_horizon_color;
    bool m_watched = true;
    bool m_missed = false;     /**< Something has changed that nobody could see */
    bool m_upload_all = false; /**< The next picture needs all of its tiles, there is no last one that is right */
    bool m_show_buildings = true;
    bool m_fade_buildings = true;
    /** The thread that renders counts them, and can exist a bit longer than this */
    std::shared_ptr<std::atomic<quint64>> m_picture_count = std::make_shared<std::atomic<quint64>>(0);

    void updatePicture();
};
