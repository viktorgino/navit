#pragma once

#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <list>
#include <memory>
#include <unordered_map>

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include "map_camera_controller.h"
#include "mesh_geometry.h"
#include "tile_builder.h"
#include "tile_key.h"

/**
 * @brief Provides the tiles for the view of a camera
 *
 * Tiles are built by background threads. This is a model of the tiles that are in memory, tiles that aren't in view are
 * kept for a while in case they are needed again.
 */
class MapTileManager : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    /** Tiles to keep in memory */
    Q_PROPERTY(int maxTiles MEMBER m_max_tiles NOTIFY limitsChanged)
    /** Size of the geometry to keep in memory in megabytes */
    Q_PROPERTY(int maxMegabytes MEMBER m_max_megabytes NOTIFY limitsChanged)
    /** Tiles to upload to the graphics memory for each frame */
    Q_PROPERTY(int uploadsPerFrame MEMBER m_uploads_per_frame NOTIFY limitsChanged)

    Q_PROPERTY(int visibleTiles READ visibleTiles NOTIFY tilesChanged)
    Q_PROPERTY(int pendingTiles READ pendingTiles NOTIFY tilesChanged)
    Q_PROPERTY(double megabytes READ megabytes NOTIFY tilesChanged)
    /** Number of meshes that are drawn */
    Q_PROPERTY(int visibleMeshes READ visibleMeshes NOTIFY tilesChanged)

    Q_PROPERTY(QColor background READ background NOTIFY styleChanged)
    Q_PROPERTY(bool dark READ isDark NOTIFY styleChanged)

   public:
    enum Role { GroundRole = Qt::UserRole, BuildingsRole, PositionRole, VisibleRole, LodRole };

    explicit MapTileManager(QObject *parent = nullptr);
    ~MapTileManager() override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);

    int visibleTiles() const { return m_visible_count; }
    int pendingTiles() const { return static_cast<int>(m_jobs.size()); }
    double megabytes() const { return m_bytes / 1048576.0; }
    int visibleMeshes() const;
    QColor background() const { return m_style ? m_style->background : QColor(); }
    bool isDark() const { return m_style && m_style->isDark(); }

    /** The labels of all visible tiles */
    std::vector<const TileLabel *> visibleLabels() const;
    /** The tiles that are shown, they can overlap while some are loaded, see replace_missing_tiles() */
    std::vector<TileKey> visibleKeys() const;
    /** The order of the layout that a tile was built for, -1 if it isn't in memory */
    int tileDetail(const TileKey &key) const;
    /** The order of the layout that the map is drawn with */
    int currentDetail() const { return m_detail; }

    /**
     * @brief Get the order of the layout to draw the map with
     *
     * It is the zoom rounded to a whole number. All tiles are built again when it changes, so it stays at the
     * current one if the zoom is only a bit closer to another one.
     */
    static int detailForZoom(double zoom, int current);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /** Use a style and maps without an instance of Navit */
    void setSource(std::shared_ptr<TileBuilder> builder, std::shared_ptr<const MapStyle> style);

    /** Build all tiles again because the layout has changed. The current ones are shown until then. */
    Q_INVOKABLE void reloadStyle();

   signals:
    void navitChanged();
    void cameraChanged();
    void limitsChanged();
    void tilesChanged();
    void styleChanged();

   private:
    struct Tile {
        std::unique_ptr<TileMeshData> data; /**< Without the vertices, they belong to the geometries */
        MeshGeometry *ground = nullptr;     /**< Its parent is the manager, like the one of the buildings */
        MeshGeometry *buildings = nullptr;
        qsizetype bytes = 0;
        bool visible = false;
        quint64 last_used = 0;
    };
    struct Job {
        std::shared_ptr<std::atomic<bool>> canceled = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<const MapStyle> style;
        int detail = 0;                       /**< The order of the layout it is built for */
        std::unique_ptr<TileMeshData> result; /**< Waits for the upload once it is set */
    };

    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::shared_ptr<TileBuilder> m_builder;
    std::shared_ptr<const MapStyle> m_style;
    int m_max_tiles = 96;
    int m_max_megabytes = 128;
    int m_uploads_per_frame = 3;

    std::vector<Tile> m_tiles; /**< The rows of the model */
    std::unordered_map<TileKey, int> m_rows;
    std::unordered_map<TileKey, Job> m_jobs;
    std::vector<TileKey> m_wanted;
    std::vector<TileKey> m_ahead; /**< Not in view yet, but they will be soon if the camera keeps moving */
    QPointF m_velocity;           /**< Of the center of the camera, in units per second */
    QPointF m_last_center;
    QElapsedTimer m_move_timer;
    int m_detail = -1; /**< Order of the layout for the zoom of the camera, all tiles are drawn with it */
    int m_visible_count = 0;
    qsizetype m_bytes = 0;
    quint64 m_update_count = 0;

    QTimer m_upload_timer;
    bool m_update_queued = false;

    QThreadPool m_pool;

    void scheduleUpdate();
    void updateTiles();
    std::vector<TileKey> tilesAhead(const MapCamera &camera, const std::vector<TileKey> &wanted);
    void startJob(const TileKey &key, int priority);
    void finishJob(const TileKey &key, const std::atomic<bool> *job, std::unique_ptr<TileMeshData> data);
    void cancelJobs();
    void upload();
    void addTile(std::unique_ptr<TileMeshData> data);
    void removeRow(int row);
    void updateVisibility();
    void evict();
    void clear();
    void loadStyle();
    void loadMaps();
    void reloadMaps();
};
