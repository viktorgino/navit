#pragma once

#include <QtQml/qqmlregistration.h>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QPointer>
#include <QRectF>
#include <QThreadPool>
#include <QTimer>

#include "label_selection.h"
#include "map_camera_controller.h"
#include "map_tile_manager.h"
#include "street_labels.h"

/**
 * @brief Chooses the texts and icons to show on top of the map
 *
 * They are placed on the screen, so that they are always upright and sharp. Labels that would overlap a more important
 * one are left out. The positions follow the camera, but what is shown is only updated a few times per second.
 *
 * The labels change together with the map if it fades to another layout, see MapTileManager::fade(). The ones that are
 * in both pictures get the size of the next one when it begins, and its colours step by step. The other ones appear or
 * disappear during that time.
 *
 * With #alongStreets the names of streets follow them, and the numbers of roads are on shields. They aren't in this
 * model, but in streetMesh() for a renderer that can draw them. All labels are chosen by another thread then, nothing
 * overlaps in any picture, and what disappears stays away for a moment.
 */
class LabelOverlayController : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(MapTileManager *tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    Q_PROPERTY(int maxLabels MEMBER m_max_labels NOTIFY maxLabelsChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    /** How far a finger can be from the middle of a symbol to select it, in pixels */
    Q_PROPERTY(double reach MEMBER m_reach NOTIFY reachChanged)
    /** Only if the renderer draws streetMesh(), there wouldn't be any names of streets otherwise */
    Q_PROPERTY(bool alongStreets READ alongStreets WRITE setAlongStreets NOTIFY alongStreetsChanged)
    /** The number of names and shields along the streets */
    Q_PROPERTY(int streetCount READ streetCount NOTIFY streetsChanged)
    /** Whether tick() has to be called for each frame, something appears or disappears */
    Q_PROPERTY(bool changing READ isChanging NOTIFY changingChanged)

   public:
    enum Role {
        XRole = Qt::UserRole,
        YRole,
        TextRole,
        IconRole,
        IconSizeRole,
        TextSizeRole,
        RadiusRole,
        ColorRole,
        HaloRole,
        CenteredRole,
        OpacityRole
    };

    explicit LabelOverlayController(QObject *parent = nullptr);
    ~LabelOverlayController() override;

    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);
    MapTileManager *tiles() const { return m_tiles; }
    void setTiles(MapTileManager *tiles);

    bool alongStreets() const { return m_along_streets; }
    void setAlongStreets(bool along);
    int streetCount() const { return m_streets.count(); }
    bool isChanging() const { return m_changing || m_ready || m_appearing; }
    /** What is along the streets, for the next picture. The camera has to be the one of the controller. */
    LabelMesh streetMesh();
    const StreetLabels &streets() const { return m_streets; }

    Q_INVOKABLE void tick();
    /** With `true`, what is chosen is only shown in tick(), and new rows appear by their #OpacityRole. Otherwise that
     * can need more pictures than there may be. Nothing changes for the rows that are there already. */
    Q_PROPERTY(bool paced READ isPaced NOTIFY pacedChanged)
    bool isPaced() const { return m_paced; }
    void setPaced(bool paced);
    /** Whether anybody can see the map. Nothing is chosen or moved as long as this is `false`. */
    void setWatched(bool watched);
    /** Choose the labels now. It happens a few times per second anyway if something has changed. */
    void updateSelection();
    /** Whether the other thread is busy with it, the result is shown by the event loop */
    bool isChoosing() const { return m_job_running; }
    /** Use another clock than the one of the computer, in seconds */
    void setClock(std::function<double()> clock) { m_clock = std::move(clock); }

    int count() const { return static_cast<int>(m_rows.size()); }
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /**
     * @brief Get the point of interest that is shown at a position
     *
     * A finger on its symbol or its text is always right. A symbol is much smaller than a finger, so everything that is
     * not further away than the #reach from its middle counts as well. Of several ones it is the closest one, and the
     * one that is drawn above the others if the finger is on all of them.
     *
     * @return A map with its `symbol` for PlaceController::selectSymbol(), its `position` on the screen, and `exact`
     * if the finger is on what is drawn. Empty if there is none.
     */
    Q_INVOKABLE QVariantMap poiAt(double x, double y) const;

    /** The place that a row takes on the screen */
    QRectF boxOf(int row) const { return m_rows[row].box.translated(m_rows[row].position); }

    /** The size of a text on the screen */
    static QSizeF textSize(const QString &text, int pixels) { return label_text_size(text, pixels); }

    struct Selected {
        int label;      /**< Its index */
        bool only_icon; /**< There is no space for its text */

        bool operator==(const Selected &) const = default;
    };
    /**
     * @brief Choose the labels that can be shown without overlapping each other
     *
     * See select_labels(), this is without the streets along their lines.
     *
     * @param labels The labels sorted by importance, the most important one first
     * @param camera The view they are shown in
     * @param max_labels Limit for the number of labels
     */
    static std::vector<Selected> selectLabels(
        const std::vector<const TileLabel *> &labels, const MapCamera &camera, int max_labels);

   signals:
    void cameraChanged();
    void tilesChanged();
    void maxLabelsChanged();
    void countChanged();
    void reachChanged();
    void alongStreetsChanged();
    /** There is something new in streetMesh() */
    void streetsChanged();
    void changingChanged();
    void pacedChanged();

   private:
    struct Row {
        TileLabel label;
        QRectF box;
        QPointF position;
        /* what it had before the map has begun to change */
        QColor color, halo;
        double opacity = 1;
        bool only_icon = false; /**< See Selected */
        bool leaving = false;   /**< Isn't in the next picture. Removed as soon as the map has changed. */
        int rank = 0;           /**< See LabelChoice::Label */
        /* nobody has seen it yet, or its name */
        bool is_new = false, name_is_new = false;
        double since = 0; /**< The time when it became a row */
        /** Its #OpacityRole lets it appear since then, the user interface does it otherwise. See setPaced(). */
        bool paced = false;
    };
    /** What only the other thread uses */
    struct Worker {
        LabelShapes shapes;
        std::shared_ptr<const StreetNetwork> network;
        std::vector<std::shared_ptr<const TileMeshData>> tiles; /**< What it was made of */

        LabelChoice choose(LabelRequest request);
    };

    QPointer<MapCameraController> m_camera;
    QPointer<MapTileManager> m_tiles;
    int m_max_labels = 150;
    double m_reach = 0;
    std::vector<Row> m_rows;
    /** What was chosen just outside of the screen, see select_labels(). It becomes a row when it comes into view, so
     * that the user interface has nothing to do for it before. */
    std::vector<LabelRequest::Shown> m_outside;
    QTimer m_select_timer;
    bool m_along_streets = false;
    bool m_changing = false;
    bool m_job_running = false;
    bool m_job_wanted = false; /**< Something has changed while the last one was running */
    int m_job_count = 0;       /**< A result is only used if it is from the last one */
    bool m_paced = false;
    bool m_watched = true;
    std::shared_ptr<const LabelChoice> m_ready; /**< Waits for the next tick() */
    bool m_appearing = false;                   /**< Some rows aren't there completely, see setPaced() */
    StreetLabels m_streets;
    std::function<double()> m_clock;
    std::shared_ptr<Worker> m_worker = std::make_shared<Worker>();
    /** The camera some time ago, to find out how it moves */
    struct Seen {
        MapCamera camera;
        double time = 0;
    };
    std::optional<Seen> m_seen, m_seen_before;
    QThreadPool m_pool; /**< With one thread */

    double now() const { return m_clock(); }
    LabelRequest request() const;
    void startJob();
    void apply(const LabelChoice &choice);
    void show(std::shared_ptr<const LabelChoice> choice);
    void showReady();
    double appeared(const Row &row) const;
    void updateAppearing();
    void updateStreets();
    std::vector<StreetLabels::Other> others() const;
    std::vector<QRectF> obstacles() const;
    void removeRow(int row);
    void removeJumps();
    std::optional<MapCamera> cameraAhead();
    double mix(double from, double to) const;
    QColor mixColor(const QColor &from, const QColor &to) const;
    void beginFade();
    void updatePositions();
    void scheduleSelection();
};
