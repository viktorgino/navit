#ifndef QTGRAPHICSWORKER_H
#define QTGRAPHICSWORKER_H

#include <QObject>
#include <QThread>
#include <glib.h>
#include <QMutex>
#include <QHash>
#include <QPoint>
#include <optional>

#include "navit.h"
extern "C" {
#include "config.h"

#include "callback.h"
#include "debug.h"
#include "event.h"

#include "point.h" /* needs to be before graphics.h */

#include "graphics.h"
#include "item.h"
#include "keys.h"

#include "event.h"
}

#if defined(WINDOWS) || defined(WIN32) || defined(HAVE_API_WIN32_CE)
#include <windows.h>
#endif

#include "graphics_qt.h"
#include <QSocketNotifier>

class QtGraphicsWorker : public QObject {
    Q_OBJECT
   public:
    QtGraphicsWorker(QObject *parent = nullptr);
    struct eventWatch {
        QSocketNotifier *sn;
        struct callback *cb;
        int fd;
    };

    struct eventTimeout {
        int id = 0; /**< Timer id, 0 as long as the timer isn't started */
        struct callback *cb = nullptr;
        bool multi = false;
        bool removed = false; /**< Removed before the timer was started */
    };

    struct eventIdle {
        int id = 0; /**< Timer id, 0 as long as the timer isn't started */
        struct callback *cb = nullptr;
        bool removed = false; /**< Removed before the timer was started */
    };

    QHash<int, struct eventWatch *> m_watches;
    QHash<int, struct eventTimeout *> m_timeouts;
    QHash<int, struct eventIdle *> m_idles;

    void resizeEvent(NavitInstance *navitInstance, int width, int height);
    void mapMove(NavitInstance *navitInstance, QPoint origin, QPoint destination);
    void zoomIn(NavitInstance *navitInstance, int factor, std::optional<QPoint> p);
    void zoomOut(NavitInstance *navitInstance, int factor, std::optional<QPoint> p);
    void zoomToRoute(NavitInstance *navitInstance);
    void setNumAttr(NavitInstance *navitInstance, int type, int value);
    void setPitch(NavitInstance *navitInstance, int pitch);
    void centerOnPosition(NavitInstance *navitInstance);

    void watchEvent(int id);

    void addIdle(struct eventIdle *ei);
    void addTimeout(struct eventTimeout *et, int timeout);
    void removeIdle(struct eventIdle *ei);
    void removeTimeout(struct eventTimeout *et);

    /**
     * @brief Stop handling events
     *
     * Idles and timeouts can still be added and removed afterwards, but won't be called.
     */
    void stop();

   protected:
    void timerEvent(QTimerEvent *event) override;

   private:
    bool m_stopped = false;
};

extern QtGraphicsWorker *qt_timer;

#endif  // QTGRAPHICSWORKER_H
