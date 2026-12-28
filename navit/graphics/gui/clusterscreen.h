#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QScreen>
#include <QtQml/qqmlregistration.h>

#include "config_loader_navit.h"
#include "navitcontroller.h"

/**
 * @brief Where the small view of the guidance is, see ClusterView.qml and "cluster" in navit.json
 *
 * It is a part of the main window, or it has a window of its own. That one is only shown while its screen is there: Qt
 * would move it to another screen otherwise, where it would cover the map. It comes back together with the screen.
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

    /** @param removed A screen that isn't there any more in a moment */
    void update(const QScreen *removed = nullptr);
    void show(QScreen *screen);
    void tell(const QString &reason);
};
