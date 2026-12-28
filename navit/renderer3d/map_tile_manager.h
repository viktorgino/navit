#pragma once

#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include "label_selection.h"
#include "map_camera_controller.h"
#include "tile_builder.h"
#include "tile_key.h"

/**
 * @brief Provides the tiles for the view of a camera
 *
 * Tiles are built by background threads. This is a model of the tiles that are in memory, tiles that aren't in view are
 * kept for a while in case they are needed again.
 *
 * The map keeps its colours when the layout changes, until all tiles in view were built with the new one. Then the view
 * has #fadeTime to change from the old picture to the new one, by calling tick() for each frame while #fading is set.
 * The tiles are replaced one by one instead if both pictures need more memory than allowed, or if it takes too long to
 * build them, see #maxWait.
 *
 * With other maps the last tiles are also shown until there are new ones, so the map is never empty in between.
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
    /** Time to change to another layout in milliseconds. The tiles are replaced one by one if it is 0. */
    Q_PROPERTY(int fadeTime MEMBER m_fade_time NOTIFY limitsChanged)
    /** The longest time in milliseconds to keep the colours of the last layout until the fading begins. The new tiles
     * may never be complete while the map is moved, and a slow computer shouldn't dazzle the driver for longer. */
    Q_PROPERTY(int maxWait MEMBER m_max_wait NOTIFY limitsChanged)
    /** How many tiles are built at the same time, 0 if it depends on the number of cores */
    Q_PROPERTY(int threads READ threads WRITE setThreads NOTIFY limitsChanged)
    /** Whether tick() has to be called */
    Q_PROPERTY(bool fading READ isFading NOTIFY fadeChanged)

    Q_PROPERTY(int visibleTiles READ visibleTiles NOTIFY tilesChanged)
    Q_PROPERTY(int pendingTiles READ pendingTiles NOTIFY tilesChanged)
    Q_PROPERTY(double megabytes READ megabytes NOTIFY tilesChanged)
    /** Number of meshes that are drawn */
    Q_PROPERTY(int visibleMeshes READ visibleMeshes NOTIFY tilesChanged)

    Q_PROPERTY(QColor background READ background NOTIFY styleChanged)
    /** Of buildings with their height */
    Q_PROPERTY(QColor roofColor READ roofColor NOTIFY styleChanged)
    Q_PROPERTY(QColor wallColor READ wallColor NOTIFY styleChanged)
    /** 1 if the map has the colours for the night and 0 if not, or between them while it changes. For everything that
     * has to have the same colours at the same time. */
    Q_PROPERTY(double night READ night NOTIFY fadeChanged)

   public:
    enum Role { GroundRole = Qt::UserRole, BuildingsRole, PositionRole, VisibleRole, LodRole };

    explicit MapTileManager(QObject *parent = nullptr);
    ~MapTileManager() override;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);

    int visibleTiles() const { return m_visible_count; }
    int pendingTiles() const { return static_cast<int>(m_shown.jobs.size() + m_next.jobs.size()); }
    double megabytes() const { return m_bytes / 1048576.0; }
    int visibleMeshes() const;
    QColor background() const { return m_shown.style ? m_shown.style->background : QColor(); }
    BuildingColors buildingColors() const { return m_shown.style ? m_shown.style->buildings : BuildingColors(); }
    QColor roofColor() const { return buildingColors().roof; }
    QColor wallColor() const { return buildingColors().wall; }
    int uploadsPerFrame() const { return m_uploads_per_frame; }
    double night() const;
    int threads() const { return m_threads; }
    void setThreads(int threads);

    /** With `true`, new tiles only appear in uploadNext(). It has to be called for each picture while isUploading() is
     * set. Otherwise they appear by themselves, which can need more pictures than there may be. */
    void setPaced(bool paced);
    /** Whether tiles are ready and wait for uploadNext() */
    bool isUploading() const { return m_uploading; }
    /** Show a few new tiles, see #uploadsPerFrame. Does nothing if this isn't set with setPaced(). */
    void uploadNext() {
        if (m_paced && m_uploading) upload();
    }
    /**
     * @brief Whether anybody can see the map
     *
     * The tiles for the place of the camera are still built while this is `false`, so that the first picture afterwards
     * is complete. It moves only once per second then, with each position of the vehicle. The tiles are also replaced
     * if the layout or the maps change. The picture has the right colours at once, nothing fades. But nothing is
     * prepared for where the camera may move to, that isn't needed for a picture.
     */
    void setWatched(bool watched);

    bool isFading() const { return m_fade.has_value(); }
    /** How much of the next picture can be seen, from 0 to 1. There is no value if it isn't fading. */
    std::optional<double> fade() const { return m_fade; }
    /** The style of the next picture, `nullptr` if there is none */
    const MapStyle *nextStyle() const { return m_next.style.get(); }

    /** The tiles whose labels are visible, the ones of the next picture as soon as it is fading */
    LabelSource labelSource() const;
    /** Their labels. They exist until the tiles change. */
    std::vector<const TileLabel *> visibleLabels() const { return labelSource().labels(); }
    /** The tiles that are shown, they can overlap while some are loaded, see replace_missing_tiles() */
    std::vector<TileKey> visibleKeys() const;
    /** The geometry of all tiles in memory, without the ones of the next picture */
    std::vector<TileMeshes> meshes() const { return meshes(false); }
    /** The geometry of the next picture. It is given to the renderer before it can be seen. */
    std::vector<TileMeshes> nextMeshes() const { return meshes(true); }
    /** The order of the layout that a tile was built for, -1 if it isn't in memory */
    int tileDetail(const TileKey &key) const;
    /** The order of the layout that the map is drawn with */
    int currentDetail() const { return m_detail; }
    /** The style that a tile was built with, `nullptr` if it isn't in memory */
    const MapStyle *tileStyle(const TileKey &key) const;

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

    /** Build all tiles from other maps, the current ones are shown until then. Needs a style and maps to replace. */
    void setMaps(std::vector<Map> maps);
    /** Build all tiles with another style, the current ones are shown until then */
    void setStyle(std::shared_ptr<const MapStyle> style);
    /** Use the current layout of Navit if it has changed */
    Q_INVOKABLE void reloadStyle();
    /** Continue with the change to the next picture, to be called for each frame while it is fading */
    Q_INVOKABLE void tick(double seconds);

   signals:
    void navitChanged();
    void cameraChanged();
    void limitsChanged();
    void tilesChanged();
    /** Another style is the one that is shown */
    void styleChanged();
    /** The next picture is there and begins to replace the current one, the first tick() follows */
    void fadeStarted();
    void fadeChanged();
    void uploadingChanged();

   private:
    struct Tile {
        std::shared_ptr<const TileMeshData> data; /**< The labels are chosen by another thread */
        quint64 id = 0;                           /**< See TileMeshes::id */
        qsizetype bytes = 0;
        bool next = false;    /**< Belongs to m_next, and to m_shown otherwise */
        bool visible = false; /**< In its picture, see isShown() */
        int maps = 0;         /**< The value of m_maps_count when it was built */
        quint64 last_used = 0;
    };
    struct Job {
        std::shared_ptr<std::atomic<bool>> canceled = std::make_shared<std::atomic<bool>>(false);
        int detail = 0;                       /**< The order of the layout it is built for */
        std::unique_ptr<TileMeshData> result; /**< Waits for the upload once it is set */
    };
    /** The view with one style */
    struct Picture {
        std::shared_ptr<const MapStyle>
            style; /**< Tiles are built with it. There can still be some with another one. */
        std::unordered_map<TileKey, int> rows;
        std::unordered_map<TileKey, Job> jobs;
    };

    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::shared_ptr<TileBuilder> m_builder;
    int m_maps_count = 0; /**< Is increased each time there are other maps */
    int m_max_tiles = 96;
    int m_max_megabytes = 128;
    int m_uploads_per_frame = 3;
    int m_fade_time = 0;
    int m_max_wait = 3000;
    int m_threads = 0;
    bool m_paced = false;
    bool m_uploading = false;
    bool m_watched = true;

    std::vector<Tile> m_tiles; /**< The rows of the model */
    Picture m_shown;
    Picture m_next;                                 /**< Without a style if there is none */
    std::optional<double> m_fade;                   /**< See fade() */
    std::shared_ptr<const MapStyle> m_queued_style; /**< Set while fading, this is what comes afterwards */
    QTimer m_wait_timer;                            /**< Ends the waiting or the fading if it takes too long */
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

    /** There is a next picture, but it isn't complete */
    bool isWaiting() const { return m_next.style && !m_fade; }
    bool isShown(const Tile &tile) const { return tile.visible && tile.next == isFading(); }
    std::vector<TileMeshes> meshes(bool next) const;
    void scheduleUpdate();
    void updateTiles();
    std::vector<TileKey> tilesAhead(const MapCamera &camera, const std::vector<TileKey> &wanted);
    bool isCovered(const TileKey &key) const;
    void requestTile(Picture &picture, const TileKey &key, int priority);
    void startJob(Picture &picture, const TileKey &key, int priority);
    void finishJob(const TileKey &key, const std::atomic<bool> *job, std::unique_ptr<TileMeshData> data);
    static void cancelJobs(Picture &picture);
    void cancelJobs();
    void setUploading(bool uploading);
    void upload();
    void updateNext();
    void startFade();
    void finishFade();
    void showNext(bool replace);
    void addTile(Picture &picture, std::unique_ptr<TileMeshData> data);
    void removeRow(int row);
    void removeOutdated();
    void useLimits();
    void updateVisibility();
    void evict();
    bool isTooLarge() const { return m_bytes > qsizetype(m_max_megabytes) * 1048576; }
    void clear();
    void loadStyle();
    void reloadMaps();
};
