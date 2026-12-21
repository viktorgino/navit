#include "qtgraphicsworker.h"

QtGraphicsWorker::QtGraphicsWorker(QObject *parent) : QObject(parent) {
    dbg(lvl_debug, "qt_navit_timer object created")

        connect(this, &QtGraphicsWorker::addIdle, this, &QtGraphicsWorker::addIdleHandler);
    connect(this, &QtGraphicsWorker::addTimeout, this, &QtGraphicsWorker::addTimeoutHandler);
    connect(this, &QtGraphicsWorker::removeIdle, this, &QtGraphicsWorker::removeIdleHandler);
    connect(this, &QtGraphicsWorker::removeTimeout, this, &QtGraphicsWorker::removeTimeoutHandler);
}

void QtGraphicsWorker::watchEvent(int id) {
    struct eventWatch *ret = m_watches[id];
    if (ret) {
        qDebug() << "Watch event : " << id;
        callback_call_0(ret->cb);
    }
}

void QtGraphicsWorker::addIdleHandler(struct eventIdle *ei) {
    ei->id = startTimer(0);
    m_idles.insert(ei->id, ei);
    qDebug() << "Added idle : " << ei->id << " thread : " << QThread::currentThread();
}
void QtGraphicsWorker::addTimeoutHandler(struct eventTimeout *et, int timeout) {
    et->id = startTimer(timeout);
    m_timeouts.insert(et->id, et);
    qDebug() << "Added timeout : " << et->id << " thread : " << QThread::currentThread();
}
void QtGraphicsWorker::removeIdleHandler(struct eventIdle *ei) {
    killTimer(ei->id);
    m_idles.remove(ei->id);
    free(ei);
}
void QtGraphicsWorker::removeTimeoutHandler(struct eventTimeout *et) {
    killTimer(et->id);
    m_timeouts.remove(et->id);
    free(et);
}

void QtGraphicsWorker::timerEvent(QTimerEvent *event) {
    int id = event->timerId();

    struct callback *cb = nullptr;
    struct eventTimeout *et = nullptr;

    if (m_idles.contains(id)) {
        cb = m_idles[id]->cb;
        //        qDebug() << "Idle event : " << id << " thread : " << QThread::currentThread();
    }
    else if (m_timeouts.contains(id)) {
        et = m_timeouts[id];
        //        qDebug() << "Timeout event : " << id << " thread : " << QThread::currentThread();
        cb = et->cb;
    }

    if (cb) callback_call_0(cb);

    if (et && et->type == 0) {
        removeTimeoutHandler(et);
        //        qDebug() << "Oneshot timeout removed : " << id;
    }
}

void QtGraphicsWorker::resizeEvent(NavitInstance *navitInstance, int width, int height) {
    if (navitInstance) {
        navitInstance->getGraphics().resize_callback(width, height);
    }
}
void QtGraphicsWorker::mapMove(NavitInstance *navitInstance, struct point *origin, struct point *destination) {
    if (navitInstance) {
        // qDebug() << "Map move thread : " << QThread::currentThread();
        navitInstance->getNavit().drag_map(origin, destination);
    }
}
void QtGraphicsWorker::zoomIn(NavitInstance *navitInstance, int zoomLevel, struct point *p) {
    if (navitInstance) {
        navitInstance->getNavit().zoom_in(zoomLevel, p);
    }
}
void QtGraphicsWorker::zoomOut(NavitInstance *navitInstance, int zoomLevel, struct point *p) {
    if (navitInstance) {
        navitInstance->getNavit().zoom_out(zoomLevel, p);
    }
}
void QtGraphicsWorker::zoomToRoute(NavitInstance *navitInstance) {
    if (navitInstance) {
        navitInstance->getNavit().zoom_to_route(1);
    }
}
void QtGraphicsWorker::setNumAttr(NavitInstance *navitInstance, int type, int value) {
    if (navitInstance) {
        struct attr attr;

        attr.type = static_cast<enum attr_type>(type);
        attr.u.num = value;
        navitInstance->getNavit().set_attr(&attr);
    }
}

void QtGraphicsWorker::centerOnPosition(NavitInstance *navitInstance) {
    if (navitInstance) {
        navitInstance->getNavit().set_center_cursor_draw();
    }
}
