/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2017 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(WINDOWS) || defined(WIN32) || defined(HAVE_API_WIN32_CE)
#include <windows.h>
#endif

#include "event_qt.h"
#include "graphics_qt.h"
#include <QSocketNotifier>
#include "qtgraphicsworker.h"

static void event_qt_remove_timeout(struct event_timeout *to);

QtGraphicsWorker *qt_timer = nullptr;
QThread *qt_event_thread = nullptr;

static void event_qt_main_loop_run(void) { qDebug() << "Starting mainloop"; }

static void event_qt_main_loop_quit(void) {
    qDebug() << "Quitting mainloop";

    exit(0);
}

static struct event_watch *event_qt_add_watch(int fd, enum event_watch_cond cond, struct callback *cb) {
    Q_UNUSED(cond);
    qDebug() << "Adding watch : " << fd;
    struct QtGraphicsWorker::eventWatch *ew =
        (QtGraphicsWorker::eventWatch *)malloc(sizeof(struct QtGraphicsWorker::eventWatch));
    ew->fd = fd;
    ew->cb = cb;

    qt_timer->m_watches.insert(fd, ew);
    ew->sn = new QSocketNotifier(fd, QSocketNotifier::Read, qt_timer);
    QObject::connect(ew->sn, &QSocketNotifier::activated, qt_timer, [fd](QSocketDescriptor, QSocketNotifier::Type) {
        if (qt_timer) qt_timer->watchEvent(fd);
    });
    return (event_watch *)ew;
}

static void event_qt_remove_watch(struct event_watch *ew) {
    QtGraphicsWorker::eventWatch *watch = (QtGraphicsWorker::eventWatch *)ew;
    qDebug() << "Removing watch : " << watch->fd;
    qt_timer->m_watches.remove(watch->fd);
    delete (watch->sn);
    g_free(watch);
}

static struct event_timeout *event_qt_add_timeout(int timeout, int multi, struct callback *cb) {
    struct QtGraphicsWorker::eventTimeout *et =
        (QtGraphicsWorker::eventTimeout *)malloc(sizeof(struct QtGraphicsWorker::eventTimeout));
    et->type = !!multi;
    et->cb = cb;

    emit qt_timer->addTimeout(et, timeout);
    return (event_timeout *)et;
}

static void event_qt_remove_timeout(struct event_timeout *et) {
    QtGraphicsWorker::eventTimeout *timeout = (QtGraphicsWorker::eventTimeout *)et;
    qDebug() << "Removing timeout : " << timeout->id;
    emit qt_timer->removeTimeout(timeout);
}

static struct event_idle *event_qt_add_idle(int priority, struct callback *cb) {
    Q_UNUSED(priority);
    struct QtGraphicsWorker::eventIdle *et =
        (QtGraphicsWorker::eventIdle *)malloc(sizeof(struct QtGraphicsWorker::eventIdle));
    et->cb = cb;

    emit qt_timer->addIdle(et);
    return (struct event_idle *)et;
}

static struct event_thread *event_qt_add_thread(struct callback *cb) {
    Q_UNUSED(cb);
    return nullptr;
}

static void event_qt_remove_idle(struct event_idle *ev) {
    QtGraphicsWorker::eventIdle *idle = (QtGraphicsWorker::eventIdle *)ev;
    qDebug() << "Removing idle : " << idle->id;
    emit qt_timer->removeIdle(idle);
}

static void event_qt_call_callback(struct callback_list *cb) {
    Q_UNUSED(cb);
    qDebug() << "event_qt_call_callback";
}

static struct event_methods event_qt_methods = {
    event_qt_main_loop_run, event_qt_main_loop_quit, event_qt_add_watch, event_qt_remove_watch,
    event_qt_add_timeout,   event_qt_remove_timeout, event_qt_add_idle,  event_qt_remove_idle,
    event_qt_add_thread,    event_qt_call_callback,
};
static struct event_priv *event_qt_new(struct event_methods *meth) {
    QThread::currentThread()->setObjectName("main");
    *meth = event_qt_methods;

    qDebug() << "Starting event thread : " << QThread::currentThread();

    if (!qt_timer) {
        qt_timer = new QtGraphicsWorker();
    }

    if (!qt_event_thread) {
        qt_event_thread = new QThread;
        qt_event_thread->setObjectName("event thread");
        qt_event_thread->start();
    }
    if (qt_timer) {
        qt_timer->moveToThread(qt_event_thread);
    }
    return nullptr;
}

void qt_event_init(void) { plugin_register_category(plugin_category_event, "qt", (void *)event_qt_new); }
