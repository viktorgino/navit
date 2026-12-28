#include "clusterscreen.h"

#include <QEvent>
#include <QGuiApplication>

#include "core/logging.h"

ClusterScreen::ClusterScreen(QObject *parent) : QObject(parent) {
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this] { update(); });
    /* directly, Qt moves the windows of this screen to another one after it */
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &ClusterScreen::update);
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
        connect(window, &QWindow::screenChanged, this, [this] { update(); });
        window->installEventFilter(this);
    }
    emit mainWindowChanged();
    update();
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

bool ClusterScreen::eventFilter(QObject *object, QEvent *event) {
    if (event->type() == QEvent::Close) {
        if (object == m_window) m_is_closed = true;
        /* Navit ends with its last window, and this one can't be used for anything */
        if (object == m_main_window && m_window) m_window->hide();
    }
    return QObject::eventFilter(object, event);
}

void ClusterScreen::update(const QScreen *removed) {
    if (!m_window || !m_main_window || !isSeparate() || m_is_closed) return;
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
        screen = find(screens, m_settings.screen);
        if (!screen) {
            m_window->hide();
            QStringList names;
            for (const QScreen *other : std::as_const(screens)) names << other->name();
            tell(QStringLiteral("There is no screen \"%1\", only: %2").arg(m_settings.screen, names.join(", ")));
            return;
        }
        /* It is the wrong one then. If the screen of the map is switched off later, Qt moves the map to this one, and
         * the driver still needs what he sees here. */
        if (m_settings.show == "screen" && !m_window->isVisible() && m_main_window->screen() == screen) {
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
    if (screen) m_window->setScreen(screen);
    if (is_full) {
        m_window->setGeometry(screen->geometry());
        m_window->showFullScreen();
    }
    else {
        const QSize size(m_settings.width, m_settings.height);
        m_window->resize(size);
        if (screen) m_window->setPosition(screen->availableGeometry().center() - QRect(QPoint(), size).center());
        m_window->showNormal();
    }
    qCInfo(lcGui) << "The cluster view is on the screen" << m_window->screen()->name();
}

void ClusterScreen::tell(const QString &reason) {
    if (m_has_told) return;
    m_has_told = true;
    qCWarning(lcGui).noquote() << "The cluster view isn't shown:" << reason;
}
