#include "clusterscreen.h"

#include <algorithm>

#include <QEvent>
#include <QGuiApplication>

#include "core/logging.h"

/** In milliseconds. Windows moves the windows of a screen before it tells that the screen is gone, and at the start the
 * main window gets its place after it was created. */
static constexpr int settling_time = 100;

/** In milliseconds, see ClusterScreen::isStarting() */
static constexpr int starting_time = 2000;

ClusterScreen::ClusterScreen(QObject *parent) : QObject(parent) {
    m_settle.setSingleShot(true);
    m_settle.setInterval(settling_time);
    connect(&m_settle, &QTimer::timeout, this, &ClusterScreen::settle);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this] { m_settle.start(); });
    /* directly, Qt moves the windows of this screen to another one after it */
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &ClusterScreen::removeScreen);
}

void ClusterScreen::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_navit = navit;
    setSettings(navit ? navit->getNavit().getCluster() : NavitClusterConfig());
    emit navitChanged();
}

void ClusterScreen::setMainWindow(QQuickWindow *window) {
    if (m_main_window == window) return;
    if (m_main_window) {
        disconnect(m_main_window, nullptr, this, nullptr);
        m_main_window->removeEventFilter(this);
    }
    m_main_window = window;
    if (window) {
        connect(window, &QWindow::screenChanged, this, [this] { m_settle.start(); });
        connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (visible && !m_is_ready) m_start.setRemainingTime(starting_time);
            m_settle.start();
        });
        window->installEventFilter(this);
        m_start.setRemainingTime(starting_time);
        m_settle.start();
    }
    m_is_ready = m_is_map_displaced = false;
    emit mainWindowChanged();
}

void ClusterScreen::setWindow(QQuickWindow *window) {
    if (m_window == window) return;
    if (m_window) m_window->removeEventFilter(this);
    m_window = window;
    if (window) window->installEventFilter(this);
    emit windowChanged();
    update();
}

void ClusterScreen::setSettings(const NavitClusterConfig &settings) {
    m_settings = settings;
    m_is_closed = m_has_told = false;
    m_screen = nullptr;
    m_screen_id.clear();
    m_other_ids.clear();
    if (m_window) m_window->hide();
    emit settingsChanged();
    update();
}

QScreen *ClusterScreen::find(const QList<QScreen *> &screens, const QString &name) {
    for (QScreen *screen : screens) {
        if (!name.isEmpty() && screen->name().compare(name, Qt::CaseInsensitive) == 0) return screen;
    }
    return screens.value(name.toInt() - 1);
}

QString ClusterScreen::idOf(const QScreen *screen) { return screen->name() + '\n' + screen->serialNumber(); }

/** @return The screen from the settings, `nullptr` if it isn't there now */
QScreen *ClusterScreen::findOwn(const QList<QScreen *> &screens) {
    if (screens.contains(m_screen.data())) return m_screen;
    const auto same = std::ranges::find_if(screens, [this](const QScreen *screen) {
        /* there can be two of the same kind, and the map is on the other one */
        const bool is_other = m_other_ids.contains(m_screen_id) && screen == m_main_window->screen();
        return idOf(screen) == m_screen_id && !is_other;
    });
    QScreen *ret = same != screens.end() ? *same : find(screens, m_settings.screen);
    /* It can be replaced by another one, but not by one that was already there and only has its number now */
    if (ret && same == screens.end() && m_other_ids.contains(idOf(ret))) ret = nullptr;
    if (!ret) return nullptr;
    m_screen = ret;
    m_screen_id = idOf(ret);
    m_other_ids.clear();
    for (const QScreen *screen : screens) {
        if (screen != ret) m_other_ids << idOf(screen);
    }
    return ret;
}

void ClusterScreen::removeScreen(const QScreen *screen) {
    if (m_main_window && !m_is_map_displaced && (screen == m_map_screen || screen == m_main_window->screen())) {
        m_is_map_displaced = true;
        m_map_screen_id = idOf(screen);
    }
    update(screen);
    m_settle.start();
}

/** The windows and the screens are where they stay now */
void ClusterScreen::settle() {
    if (!m_main_window || !m_main_window->isVisible()) return;
    if (isStarting()) {
        m_is_ready = true;
        /* Its last place can be from a time without its own screen. In a car nobody could move it away from there. */
        const QList<QScreen *> screens = QGuiApplication::screens();
        QScreen *own = m_settings.show == "screen" ? findOwn(screens) : nullptr;
        const auto other = std::ranges::find_if(screens, [own](const QScreen *screen) { return screen != own; });
        if (own && own == m_main_window->screen() && other != screens.end()) moveMapTo(*other);
    }
    if (m_is_map_displaced) {
        const bool is_covered = m_settings.show == "screen" && m_window && m_window->isVisible() &&
                                m_window->screen() == m_main_window->screen();
        const QList<QScreen *> screens = QGuiApplication::screens();
        const auto own = std::ranges::find_if(screens, [this](const QScreen *screen) {
            return idOf(screen) == m_map_screen_id && screen != m_main_window->screen();
        });
        /* it can stay where it can be seen, or where the user has moved it since then */
        const bool is_moved = m_map_screen && m_map_screen != m_main_window->screen();
        if (own != screens.end() || !is_covered || is_moved) m_is_map_displaced = false;
        if (own != screens.end() && is_covered) moveMapTo(*own);
    }
    m_map_screen = m_main_window->screen();
    update();
}

void ClusterScreen::moveMapTo(QScreen *screen) {
    const Qt::WindowStates states = m_main_window->windowStates();
    /* the place of a window that fills the screen isn't used */
    if (states != Qt::WindowNoState) m_main_window->setWindowStates(Qt::WindowNoState);
    const QRect free = screen->availableGeometry().marginsRemoved(m_main_window->frameMargins());
    QRect place(QPoint(), m_main_window->size().boundedTo(free.size()));
    place.moveCenter(free.center());
    m_main_window->setScreen(screen);
    m_main_window->setGeometry(place);
    if (states != Qt::WindowNoState) m_main_window->setWindowStates(states);
}

bool ClusterScreen::eventFilter(QObject *object, QEvent *event) {
    if (event->type() == QEvent::Close) {
        if (object == m_window) m_is_closed = true;
        /* Navit ends with its last window, and this one can't be used for anything */
        if (object == m_main_window && m_window) m_window->hide();
    }
    return QObject::eventFilter(object, event);
}

void ClusterScreen::update(const QScreen *removed) {
    if (!m_is_ready || !m_window || !m_main_window || !isSeparate() || m_is_closed) return;
    /* these show one window on each screen, and Qt ends the program if there is another one */
    static const QStringList without_windows = {
        QStringLiteral("eglfs"), QStringLiteral("linuxfb"), QStringLiteral("vkkhrdisplay"), QStringLiteral("directfb")};
    if (m_settings.show == "window" && without_windows.contains(QGuiApplication::platformName())) {
        tell(QStringLiteral("There are no windows without a window system, it needs a screen of its own"));
        return;
    }

    QList<QScreen *> screens = QGuiApplication::screens();
    screens.removeIf([removed](const QScreen *screen) { return screen == removed; });
    QScreen *screen = nullptr;
    if (!m_settings.screen.isEmpty()) {
        screen = findOwn(screens);
        if (!screen) {
            m_window->hide();
            QStringList names;
            for (const QScreen *other : std::as_const(screens)) names << other->name();
            tell(QStringLiteral("There is no screen \"%1\", only: %2").arg(m_settings.screen, names.join(", ")));
            return;
        }
        if (m_settings.show == "screen" && m_main_window->screen() == screen && !m_is_map_displaced) {
            /* the user has moved the map there, so he should know why this disappears */
            if (m_window->isVisible()) m_has_told = false;
            m_window->hide();
            tell(QStringLiteral("The screen \"%1\" already has the map").arg(screen->name()));
            return;
        }
    }
    if (!m_window->isVisible() || (screen && m_window->screen() != screen)) show(screen);
}

void ClusterScreen::show(QScreen *screen) {
    /* It never gets the keys, they are for the map */
    Qt::WindowFlags flags = Qt::Window | Qt::WindowDoesNotAcceptFocus;
    const bool is_full = m_settings.show == "screen";
    if (is_full) flags |= Qt::FramelessWindowHint;
    m_window->setFlags(flags);
    /* Windows makes a new window the active one nevertheless. This is what Qt uses for Qt::WA_ShowWithoutActivating. */
    m_window->setProperty("_q_showWithoutActivating", true);
    if (screen) m_window->setScreen(screen);
    if (is_full) {
        m_window->setGeometry(screen->geometry());
        /* showFullScreen() also wants the keys */
        m_window->setWindowStates(Qt::WindowFullScreen);
        m_window->setVisible(true);
    }
    else {
        const QSize size(m_settings.width, m_settings.height);
        m_window->resize(size);
        if (screen) m_window->setPosition(screen->availableGeometry().center() - QRect(QPoint(), size).center());
        m_window->showNormal();
        /* a new window is in front of the other ones */
        if (m_window->screen() == m_main_window->screen()) m_main_window->raise();
    }
    qCInfo(lcGui) << "The cluster view is on the screen" << m_window->screen()->name();
}

void ClusterScreen::tell(const QString &reason) {
    if (m_has_told) return;
    m_has_told = true;
    qCWarning(lcGui).noquote() << "The cluster view isn't shown:" << reason;
}
