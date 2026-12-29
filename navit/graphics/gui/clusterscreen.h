#pragma once

#include <QDeadlineTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include "config_loader_navit.h"
#include "navitcontroller.h"

/**
 * @brief Where the small view of the guidance is, see ClusterView.qml and "cluster" in navit.json
 *
 * It is a part of the main window, or it has a window of its own. That one is only shown while its screen is there: Qt
 * would move it to another screen otherwise, where it would cover the map. It comes back together with the screen.
 *
 * If the screen of the map is switched off, Qt moves the map to another one, and that can be the one of this view. It
 * stays there then, because the driver needs it more than the map, and the map goes back as soon as its screen is there
 * again. At the start the map makes room for this view, and if the user moves it there later, this view does.
 */
class ClusterScreen : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The one with the map */
    Q_PROPERTY(QQuickWindow *mainWindow READ mainWindow WRITE setMainWindow NOTIFY mainWindowChanged)
    /** The one that this shows and hides. It is only needed if #separate is set. */
    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    /** Whether the view has a window of its own */
    Q_PROPERTY(bool separate READ isSeparate NOTIFY settingsChanged)
    /** Whether the view is beside the map, in the main window */
    Q_PROPERTY(bool split READ isSplit NOTIFY settingsChanged)
    /** Only for #split */
    Q_PROPERTY(bool atRight READ isAtRight NOTIFY settingsChanged)
    /** In pixels, only for #split */
    Q_PROPERTY(int width READ width NOTIFY settingsChanged)
    /** What can't be used at each edge, as a part of the shorter side */
    Q_PROPERTY(qreal margin READ margin NOTIFY settingsChanged)

   public:
    explicit ClusterScreen(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QQuickWindow *mainWindow() const { return m_main_window; }
    void setMainWindow(QQuickWindow *window);
    QQuickWindow *window() const { return m_window; }
    void setWindow(QQuickWindow *window);

    bool isSeparate() const { return m_settings.show == "screen" || m_settings.show == "window"; }
    bool isSplit() const { return m_settings.show == "split"; }
    bool isAtRight() const { return m_settings.side == "right"; }
    int width() const { return m_settings.width; }
    qreal margin() const { return m_settings.margin / 100.; }

    /**
     * @return Whether the window with the map has only just appeared. It isn't the user who moves it then, but its
     * place from the last time or the window system, and that can take a while on a slow computer.
     */
    bool isStarting() const { return m_main_window && (!m_is_ready || !m_start.hasExpired()); }

    /** Use other ones than navit.json has */
    void setSettings(const NavitClusterConfig &settings);

    /**
     * @brief Find a screen by its name or its number
     *
     * @param name The number of the first one is 1. The name can be written in small letters.
     * @return `nullptr` if there is none
     */
    static QScreen *find(const QList<QScreen *> &screens, const QString &name);

    bool eventFilter(QObject *object, QEvent *event) override;

   signals:
    void navitChanged();
    void mainWindowChanged();
    void windowChanged();
    void settingsChanged();

   private:
    QPointer<NavitController> m_navit;
    QPointer<QQuickWindow> m_main_window;
    QPointer<QQuickWindow> m_window;
    NavitClusterConfig m_settings;
    bool m_is_closed = false; /**< The user doesn't want to see it any more */
    bool m_has_told = false;  /**< Why there is none, a bad cable would fill the log otherwise */

    /* A number is only looked up once: the screens behind one that is switched off get other numbers */
    QPointer<QScreen> m_screen;
    QString m_screen_id;     /**< See idOf(), empty as long as it was never there */
    QStringList m_other_ids; /**< The ones that were there together with it */

    /* Where the map is. All of it is only known after the window has its place from the last time, and has moved. */
    QTimer m_settle;
    bool m_is_ready = false;
    QDeadlineTimer m_start; /**< See isStarting() */
    QPointer<QScreen> m_map_screen;
    bool m_is_map_displaced = false; /**< Its own screen isn't there */
    QString m_map_screen_id;         /**< The own one, if it is displaced */

    /** @return What a screen has in common with itself after it was switched off and on */
    static QString idOf(const QScreen *screen);
    QScreen *findOwn(const QList<QScreen *> &screens);
    void settle();
    void moveMapTo(QScreen *screen);
    void removeScreen(const QScreen *screen);
    /** @param removed A screen that isn't there any more in a moment */
    void update(const QScreen *removed = nullptr);
    void show(QScreen *screen);
    void tell(const QString &reason);
};
