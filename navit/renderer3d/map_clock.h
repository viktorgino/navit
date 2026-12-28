#pragma once

#include <QtQml/qqmlregistration.h>
#include <functional>
#include <optional>

#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include "label_overlay_controller.h"
#include "map_camera_controller.h"
#include "map_tile_manager.h"
#include "picture_pacer.h"

/**
 * @brief Lets everything on the map move, and only as often as needed
 *
 * The camera, the tiles and the labels need a tick for each picture as long as something of them changes. This is where
 * all of them come from, at the same time, so that nothing else asks for a picture in between.
 *
 * Without a limit there is a tick for each refresh of the screen. Something in QML with a FrameAnimation has to call
 * nextPicture() while #everyPicture is set, because Qt draws the whole window for each refresh as long as one runs,
 * also if nothing has changed. So with a #limit, or if hardly any tick changes something, this uses a timer instead.
 *
 * Nothing moves while nobody can see the map: something covers all of it, or the window is hidden or minimized. The
 * position still arrives, and the map is where it belongs before the first picture that can be seen.
 */
class MapClock : public QObject {
    Q_OBJECT
    QML_ELEMENT
    /** The map, to find its window */
    Q_PROPERTY(QQuickItem *view READ view WRITE setView NOTIFY viewChanged)
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY partsChanged)
    Q_PROPERTY(MapTileManager *tiles READ tiles WRITE setTiles NOTIFY partsChanged)
    Q_PROPERTY(LabelOverlayController *labels READ labels WRITE setLabels NOTIFY partsChanged)
    /** The most pictures per second, 0 for each one that the screen can show. See PicturePacer. */
    Q_PROPERTY(int limit READ limit WRITE setLimit NOTIFY limitChanged)
    /** The same while the map is #touched */
    Q_PROPERTY(int touchLimit READ touchLimit WRITE setTouchLimit NOTIFY limitChanged)
    /** Somebody moves the map right now */
    Q_PROPERTY(bool touched READ isTouched WRITE setTouched NOTIFY limitChanged)
    /** Something else hides all of the map */
    Q_PROPERTY(bool covered READ isCovered WRITE setCovered NOTIFY coveredChanged)

    /** Whether anybody can see the map */
    Q_PROPERTY(bool watched READ isWatched NOTIFY watchedChanged)
    /** Whether nextPicture() has to be called for each picture */
    Q_PROPERTY(bool everyPicture READ needsEveryPicture NOTIFY everyPictureChanged)
    /** Whether there are fewer pictures than the screen can show */
    Q_PROPERTY(bool limited READ isLimited NOTIFY limitChanged)

   public:
    explicit MapClock(QObject *parent = nullptr);

    QQuickItem *view() const { return m_view; }
    void setView(QQuickItem *view);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);
    MapTileManager *tiles() const { return m_tiles; }
    void setTiles(MapTileManager *tiles);
    LabelOverlayController *labels() const { return m_labels; }
    void setLabels(LabelOverlayController *labels);

    int limit() const { return m_limit; }
    void setLimit(int limit);
    int touchLimit() const { return m_touch_limit; }
    void setTouchLimit(int limit);
    bool isTouched() const { return m_touched; }
    void setTouched(bool touched);
    bool isCovered() const { return m_covered; }
    void setCovered(bool covered);
    bool isWatched() const { return m_watched; }
    bool needsEveryPicture() const { return m_every_picture; }
    bool isLimited() const { return m_pacer.refreshes() > 1; }

    /** @brief The next picture of the window is prepared
     * @param seconds Since the last one */
    Q_INVOKABLE void nextPicture(double seconds);

    using Time = std::function<double()>;
    /** Use another clock and another screen, for tests. The timer still needs the real time. */
    void setScreen(double refresh_rate, Time clock = {});
    /** When the next tick is due on this clock, nothing if none is needed or if the window tells it */
    std::optional<double> nextTime() const;
    /** Do what is due now, the timer calls it */
    void tick();

   signals:
    void viewChanged();
    void partsChanged();
    void limitChanged();
    void coveredChanged();
    void watchedChanged();
    void everyPictureChanged();
    /** Everything has moved */
    void ticked();
    /** @brief What draws the window, this is known with its first picture
     * @param software Whether that is the processor */
    void graphicsFound(const QString &name, bool software);

   protected:
    bool eventFilter(QObject *object, QEvent *event) override;

   private:
    QPointer<QQuickItem> m_view;
    QPointer<QQuickWindow> m_window;
    QPointer<MapCameraController> m_camera;
    QPointer<MapTileManager> m_tiles;
    QPointer<LabelOverlayController> m_labels;
    int m_limit = 0;
    int m_touch_limit = 0;
    bool m_touched = false;
    bool m_covered = false;
    bool m_watched = true;
    bool m_every_picture = false;
    bool m_was_exposed = false; /**< A window that was never shown is drawn into a picture, for example by a test */

    PicturePacer m_pacer;
    double m_refresh_rate = 0; /**< Of setScreen(), 0 to use the one of the window */
    Time m_clock;
    QTimer m_timer;
    bool m_running = false;
    bool m_moving = false;  /**< During a tick */
    double m_last_time = 0; /**< Of the last tick */
    int m_pictures = 0;     /**< Of the window since the last tick */
    bool m_changed = false; /**< The tick has changed something that can be seen */
    double m_use = 1;       /**< Which part of the last ticks did that */

    void setWindow(QQuickWindow *window);
    void findGraphics();
    void readScreen();
    void updateWatched();
    void update();
    void moveAll(double seconds);
    bool isNeeded() const;
    void setEveryPicture(bool every);
    void startTimer();
};
