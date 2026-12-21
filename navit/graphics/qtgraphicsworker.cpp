#include "qtgraphicsworker.h"

QtGraphicsWorker::QtGraphicsWorker(QObject *parent) : QObject(parent) {}

void QtGraphicsWorker::watchEvent(int id) {
    if (struct eventWatch *watch = m_watches.value(id)) callback_call_0(watch->cb);
}

void QtGraphicsWorker::addIdle(struct eventIdle *ei) {
    if (ei->removed) {
        delete ei;
        return;
    }
    if (m_stopped) return;
    ei->id = startTimer(0);
    m_idles.insert(ei->id, ei);
}

void QtGraphicsWorker::addTimeout(struct eventTimeout *et, int timeout) {
    if (et->removed) {
        delete et;
        return;
    }
    if (m_stopped) return;
    et->id = startTimer(timeout);
    m_timeouts.insert(et->id, et);
}

void QtGraphicsWorker::removeIdle(struct eventIdle *ei) {
    if (!ei->id && !m_stopped) {
        /* addIdle is still queued and takes care of it */
        ei->removed = true;
        return;
    }
    if (!m_stopped) killTimer(ei->id);
    m_idles.remove(ei->id);
    delete ei;
}

void QtGraphicsWorker::removeTimeout(struct eventTimeout *et) {
    if (!et->id && !m_stopped) {
        /* addTimeout is still queued and takes care of it */
        et->removed = true;
        return;
    }
    if (!m_stopped) killTimer(et->id);
    m_timeouts.remove(et->id);
    delete et;
}

void QtGraphicsWorker::stop() {
    for (const struct eventIdle *idle : std::as_const(m_idles)) killTimer(idle->id);
    for (const struct eventTimeout *timeout : std::as_const(m_timeouts)) killTimer(timeout->id);
    for (const struct eventWatch *watch : std::as_const(m_watches)) watch->sn->setEnabled(false);
    m_stopped = true;
}

void QtGraphicsWorker::timerEvent(QTimerEvent *event) {
    const int id = event->timerId();

    if (struct eventIdle *idle = m_idles.value(id)) {
        callback_call_0(idle->cb);
    }
    else if (struct eventTimeout *timeout = m_timeouts.value(id)) {
        callback_call_0(timeout->cb);
        /* the callback may have removed the timeout */
        if (m_timeouts.value(id) == timeout && !timeout->multi) removeTimeout(timeout);
    }
}

void QtGraphicsWorker::resizeEvent(NavitInstance *navitInstance, int width, int height) {
    if (navitInstance) {
        auto &graphics = static_cast<GraphicsQt &>(navitInstance->getGraphics());
        graphics.resize(width, height);
        graphics.resize_callback(width, height);
    }
}
void QtGraphicsWorker::mapMove(NavitInstance *navitInstance, QPoint origin, QPoint destination) {
    if (navitInstance) {
        struct point from = {origin.x(), origin.y()};
        struct point to = {destination.x(), destination.y()};
        navitInstance->getNavit().drag_map(&from, &to);
    }
}
void QtGraphicsWorker::zoomIn(NavitInstance *navitInstance, int factor, std::optional<QPoint> p) {
    if (navitInstance) {
        struct point center = p ? point{p->x(), p->y()} : point{};
        navitInstance->getNavit().zoom_in(factor, p ? &center : nullptr);
    }
}
void QtGraphicsWorker::zoomOut(NavitInstance *navitInstance, int factor, std::optional<QPoint> p) {
    if (navitInstance) {
        struct point center = p ? point{p->x(), p->y()} : point{};
        navitInstance->getNavit().zoom_out(factor, p ? &center : nullptr);
    }
}
void QtGraphicsWorker::setPitch(NavitInstance *navitInstance, int pitch) {
    if (navitInstance) navitInstance->getNavit().setPitch(pitch);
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
