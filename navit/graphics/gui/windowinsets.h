#ifndef WINDOWINSETS_H
#define WINDOWINSETS_H

#include <QMargins>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>

#include "navitcontroller.h"

/**
 * @brief The space at the edges of a window that isn't usable, because of rounded corners or a frame above the screen
 *
 * It is the larger one of what the system reports (since Qt 6.9) and "screen_insets" of navit.json.
 */
class WindowInsets : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickWindow *window MEMBER m_window WRITE setWindow NOTIFY changed)
    Q_PROPERTY(int left READ left NOTIFY changed)
    Q_PROPERTY(int top READ top NOTIFY changed)
    Q_PROPERTY(int right READ right NOTIFY changed)
    Q_PROPERTY(int bottom READ bottom NOTIFY changed)

   public:
    using QObject::QObject;

    void setWindow(QQuickWindow *window) {
        if (m_window == window) return;
        if (m_window) disconnect(m_window, nullptr, this, nullptr);
        m_window = window;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        if (window) connect(window, &QWindow::safeAreaMarginsChanged, this, &WindowInsets::changed);
#endif
        emit changed();
    }

    int left() const { return margins().left(); }
    int top() const { return margins().top(); }
    int right() const { return margins().right(); }
    int bottom() const { return margins().bottom(); }

   signals:
    void changed();

   private:
    QPointer<QQuickWindow> m_window;

    QMargins margins() const {
        QMargins ret;
        if (const NavitController *navit = NavitController::create(nullptr, nullptr)) ret = navit->screenInsets();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        if (m_window) ret = ret | m_window->safeAreaMargins();
#endif
        return ret;
    }
};

#endif  // WINDOWINSETS_H
