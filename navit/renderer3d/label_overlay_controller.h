#pragma once

#include <QtQml/qqmlregistration.h>
#include <vector>

#include <QAbstractListModel>
#include <QPointer>
#include <QRectF>
#include <QTimer>

#include "map_camera_controller.h"
#include "map_tile_manager.h"

/**
 * @brief Chooses the texts and icons to show on top of the map
 *
 * They are placed on the screen, so that they are always upright and sharp. Labels that would overlap a more important
 * one are left out. The positions follow the camera, but what is shown is only updated a few times per second.
 *
 * The labels change together with the map if it fades to another layout, see MapTileManager::fade(). The ones that are
 * in both pictures get the size of the next one when it begins, and its colours step by step. The other ones appear or
 * disappear during that time.
 */
class LabelOverlayController : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(MapTileManager *tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    Q_PROPERTY(int maxLabels MEMBER m_max_labels NOTIFY maxLabelsChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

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

    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);
    MapTileManager *tiles() const { return m_tiles; }
    void setTiles(MapTileManager *tiles);

    int count() const { return static_cast<int>(m_rows.size()); }
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    /**
     * @brief Get the point of interest that is shown at a position
     *
     * @return A map with its `text`, its `coordinate` on the map and its `position` on the screen, empty if there is
     * none
     */
    Q_INVOKABLE QVariantMap poiAt(double x, double y) const;

    /** The size of a text on the screen */
    static QSizeF textSize(const QString &text, int pixels);
    /** The place a label takes on the screen, relative to its position */
    static QRectF labelBox(const TileLabel &label);

    /**
     * @brief Choose the labels that can be shown without overlapping each other
     *
     * @param labels The labels sorted by importance, the most important one first
     * @param camera The view they are shown in
     * @param max_labels Limit for the number of labels
     * @return Indices of the chosen labels
     */
    static std::vector<int> selectLabels(
        const std::vector<const TileLabel *> &labels, const MapCamera &camera, int max_labels);

   signals:
    void cameraChanged();
    void tilesChanged();
    void maxLabelsChanged();
    void countChanged();

   private:
    struct Row {
        TileLabel label;
        QRectF box;
        QPointF position;
        /* what it had before the map has begun to change */
        QColor color, halo;
        double opacity = 1;
        bool leaving = false; /**< Isn't in the next picture. Removed as soon as the map has changed. */
    };

    QPointer<MapCameraController> m_camera;
    QPointer<MapTileManager> m_tiles;
    int m_max_labels = 150;
    std::vector<Row> m_rows;
    QTimer m_select_timer;

    double mix(double from, double to) const;
    QColor mixColor(const QColor &from, const QColor &to) const;
    void beginFade();
    void updatePositions();
    void updateSelection();
    void scheduleSelection();
};
