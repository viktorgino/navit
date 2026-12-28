#include "map_clock.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include <QGuiApplication>
#include <QScreen>

#ifdef NAVIT_HAVE_QRHI
#include <rhi/qrhi.h>
#endif

/** How much one tick counts for MapClock::m_use */
static constexpr double use_weight = 0.1;
/** Below the first one the timer is used, and above the second one there is a tick for each refresh again */
static constexpr double rarely = 0.7, mostly = 0.95;

static double steady_time() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

MapClock::MapClock(QObject *parent) : QObject(parent), m_clock(&steady_time) {
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &MapClock::tick);
    if (qGuiApp) connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, &MapClock::updateWatched);
}

void MapClock::setView(QQuickItem *view) {
    if (m_view == view) return;
    if (m_view) disconnect(m_view, nullptr, this, nullptr);
    m_view = view;
    if (view) connect(view, &QQuickItem::windowChanged, this, &MapClock::setWindow);
    setWindow(view ? view->window() : nullptr);
    emit viewChanged();
}

void MapClock::setWindow(QQuickWindow *window) {
    if (m_window == window) return;
    if (m_window) {
        disconnect(m_window, nullptr, this, nullptr);
        m_window->removeEventFilter(this);
    }
    m_window = window;
    m_was_exposed = window && window->isExposed();
    if (window) {
        window->installEventFilter(this);
        connect(window, &QWindow::screenChanged, this, &MapClock::readScreen);
        findGraphics();
    }
    readScreen();
    updateWatched();
}

/** Only the thread that renders can ask for it, before one of the next pictures */
void MapClock::findGraphics() {
#ifdef NAVIT_HAVE_QRHI
    connect(
        m_window, &QQuickWindow::beforeSynchronizing, this,
        [this, window = m_window.data()] {
            /* the thread of the user interface waits meanwhile, so that both still exist */
            const QRhi *rhi = window->rhi();
            if (!rhi) return;
            const QRhiDriverInfo info = rhi->driverInfo();
            const bool is_software = info.deviceType == QRhiDriverInfo::CpuDevice;
            QMetaObject::invokeMethod(
                this,
                [this, name = QString::fromUtf8(info.deviceName), is_software] {
                    emit graphicsFound(name, is_software);
                },
                Qt::QueuedConnection);
        },
        static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
#endif
}

bool MapClock::eventFilter(QObject *object, QEvent *event) {
    switch (event->type()) {
        case QEvent::Expose:
        case QEvent::Hide:
        case QEvent::Show:
        case QEvent::WindowStateChange:
            /* The window draws at once if it can be seen again, everything has to be at its place before that. It may
             * not know yet that it is hidden. */
            updateWatched();
            QMetaObject::invokeMethod(this, &MapClock::updateWatched, Qt::QueuedConnection);
            break;
        default:
            break;
    }
    return QObject::eventFilter(object, event);
}

void MapClock::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::animatingChanged, this, &MapClock::update);
        connect(camera, &MapCameraController::cameraChanged, this, [this] { m_changed = true; });
        connect(camera, &MapCameraController::vehicleChanged, this, [this] { m_changed = true; });
        camera->setWatched(m_watched);
    }
    readScreen();
    emit partsChanged();
}

void MapClock::setTiles(MapTileManager *tiles) {
    if (m_tiles == tiles) return;
    if (m_tiles) disconnect(m_tiles, nullptr, this, nullptr);
    m_tiles = tiles;
    if (tiles) {
        connect(tiles, &MapTileManager::fadeChanged, this, [this] {
            m_changed = true;
            update();
        });
        connect(tiles, &MapTileManager::uploadingChanged, this, &MapClock::update);
        connect(tiles, &MapTileManager::tilesChanged, this, [this] { m_changed = true; });
        tiles->setWatched(m_watched);
    }
    readScreen();
    emit partsChanged();
}

void MapClock::setLabels(LabelOverlayController *labels) {
    if (m_labels == labels) return;
    if (m_labels) disconnect(m_labels, nullptr, this, nullptr);
    m_labels = labels;
    if (labels) {
        connect(labels, &LabelOverlayController::changingChanged, this, &MapClock::update);
        connect(labels, &LabelOverlayController::streetsChanged, this, [this] { m_changed = true; });
        labels->setWatched(m_watched);
    }
    readScreen();
    emit partsChanged();
}

void MapClock::setLimit(int limit) {
    if (m_limit == limit) return;
    m_limit = limit;
    readScreen();
}

void MapClock::setTouchLimit(int limit) {
    if (m_touch_limit == limit) return;
    m_touch_limit = limit;
    readScreen();
}

void MapClock::setTouched(bool touched) {
    if (m_touched == touched) return;
    m_touched = touched;
    readScreen();
}

void MapClock::setCovered(bool covered) {
    if (m_covered == covered) return;
    m_covered = covered;
    emit coveredChanged();
    updateWatched();
}

void MapClock::setScreen(double refresh_rate, Time clock) {
    m_refresh_rate = refresh_rate;
    if (clock) m_clock = std::move(clock);
    readScreen();
}

/** How often there are pictures now */
void MapClock::readScreen() {
    double rate = m_refresh_rate;
    if (rate == 0 && m_window && m_window->screen()) rate = m_window->screen()->refreshRate();
    m_pacer.setRate(rate, m_touched ? m_touch_limit : m_limit);
    if (m_camera) {
        m_camera->setFrameInterval(m_pacer.interval());
        /* a finger moves it at any time, but it is only shown with the next tick */
        m_camera->setCalm(m_touched && isLimited());
    }
    if (m_tiles) m_tiles->setPaced(isLimited());
    if (m_labels) m_labels->setPaced(isLimited());
    emit limitChanged();
    update();
}

void MapClock::updateWatched() {
    /* not each system tells that nobody can see a minimized window */
    const bool is_minimized = m_window && m_window->windowStates().testFlag(Qt::WindowMinimized);
    const bool is_exposed = m_window && m_window->isExposed() && !is_minimized;
    m_was_exposed |= is_exposed;
    const bool is_suspended = qGuiApp && QGuiApplication::applicationState() == Qt::ApplicationSuspended;
    const bool watched = !m_covered && (is_exposed || !m_was_exposed) && !is_suspended;
    if (m_watched == watched) return;
    m_watched = watched;
    /* first the camera, the others look where it is */
    if (m_camera) m_camera->setWatched(watched);
    if (m_tiles) m_tiles->setWatched(watched);
    if (m_labels) m_labels->setWatched(watched);
    emit watchedChanged();
    update();
}

bool MapClock::isNeeded() const {
    if (!m_watched) return false;
    return (m_camera && m_camera->animating()) || (m_tiles && (m_tiles->isFading() || m_tiles->isUploading())) ||
           (m_labels && m_labels->isChanging());
}

void MapClock::setEveryPicture(bool every) {
    if (m_every_picture == every) return;
    m_every_picture = every;
    /* the last picture of the map was at the refresh before, whatever was left of the last time */
    m_pictures = 0;
    emit everyPictureChanged();
}

/** Something has begun or stopped to move, or there can be more or fewer pictures */
void MapClock::update() {
    if (m_moving) return;
    const bool needed = isNeeded();
    if (needed != m_running) {
        m_running = needed;
        m_pictures = 0;
        m_use = 1;
        /* the first tick is due at once, but not if there has just been another one */
        if (needed) m_last_time = std::max(m_last_time, m_clock() - m_pacer.interval());
    }
    if (!needed) {
        m_timer.stop();
        setEveryPicture(false);
        return;
    }
    if (isLimited()) {
        /* The window is drawn for some refreshes to find out when they are. The map still only gets its pictures. */
        const bool can_refresh = m_window && m_window->isExposed();
        setEveryPicture(can_refresh && m_pacer.needsRefreshes(m_clock()));
    }
    else {
        setEveryPicture(m_use > (m_every_picture ? rarely : mostly));
    }
    if (m_every_picture)
        m_timer.stop();
    else if (!m_timer.isActive())
        startTimer();
}

std::optional<double> MapClock::nextTime() const {
    if (!m_running || m_every_picture) return std::nullopt;
    return m_pacer.nextTime(m_last_time, m_clock());
}

void MapClock::startTimer() {
    if (const std::optional<double> next = nextTime())
        m_timer.start(std::max(0, static_cast<int>(std::ceil((*next - m_clock()) * 1000))));
}

void MapClock::nextPicture(double seconds) {
    if (!m_every_picture) return;
    /* Qt waits for the screen before it lets the animations move on. This is the only time when that is known. */
    if (isLimited()) m_pacer.addRefresh(m_clock());
    if (++m_pictures < m_pacer.refreshes()) return update();
    m_pictures = 0;
    moveAll(isLimited() ? m_pacer.interval() : seconds);
}

void MapClock::tick() {
    if (!m_running || m_every_picture) return;
    const double now = m_clock();
    /* The first one is for one picture, whatever was before. A timer isn't exact, but the pictures are. */
    const double passed = now - m_last_time, interval = m_pacer.interval();
    moveAll(std::abs(passed - interval) < 0.5 / 60 ? interval : passed);
    if (m_running && !m_every_picture) startTimer();
}

void MapClock::moveAll(double seconds) {
    m_last_time = m_clock();
    m_changed = false;
    m_moving = true;
    if (m_camera) m_camera->tick(seconds);
    if (m_tiles) {
        m_tiles->tick(seconds);
        m_tiles->uploadNext();
    }
    /* they have already followed the camera otherwise */
    if (m_labels && m_labels->isChanging()) m_labels->tick();
    m_moving = false;
    m_use += ((m_changed ? 1 : 0) - m_use) * use_weight;
    emit ticked();
    update();
}
