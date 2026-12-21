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
#include "core/logging.h"
#include "graphics_qt.h"
#include <QCoreApplication>
#include <QSocketNotifier>
#include "qtgraphicsworker.h"

QtGraphicsWorker *qt_timer = nullptr;
static QThread *qt_event_thread = nullptr;

void qt_event_run(std::function<void()> task, bool wait) {
    if (!qt_event_thread || QThread::currentThread() == qt_event_thread)
        task();
    else
        QMetaObject::invokeMethod(
            qt_timer, std::move(task), wait ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

void qt_event_post(std::function<void()> task) {
    if (qt_event_thread) QMetaObject::invokeMethod(qt_timer, std::move(task), Qt::QueuedConnection);
}

void qt_event_stop() {
    if (!qt_event_thread) return;
    Q_ASSERT(QThread::currentThread() != qt_event_thread);

    QThread *main_thread = QThread::currentThread();
    qt_event_run(
        [main_thread] {
            /* drop everything that isn't started yet, the objects it is for are about to be destroyed */
            QCoreApplication::removePostedEvents(qt_timer);
            qt_timer->stop();
            qt_timer->moveToThread(main_thread);
        },
        true);
    qt_event_thread->quit();
    qt_event_thread->wait();
    delete qt_event_thread;
    qt_event_thread = nullptr;
}

static void event_qt_main_loop_run(void) { qCDebug(lcCore) << "Starting mainloop"; }

static void event_qt_main_loop_quit(void) {
    qCDebug(lcCore) << "Quitting mainloop";
    QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
}

static struct event_watch *event_qt_add_watch(int fd, enum event_watch_cond cond, struct callback *cb) {
    Q_UNUSED(cond);
    auto *watch = new QtGraphicsWorker::eventWatch{nullptr, cb, fd};
    qt_event_run(
        [watch] {
            const int fd = watch->fd;
            qt_timer->m_watches.insert(fd, watch);
            watch->sn = new QSocketNotifier(fd, QSocketNotifier::Read, qt_timer);
            QObject::connect(watch->sn, &QSocketNotifier::activated, qt_timer, [fd] { qt_timer->watchEvent(fd); });
        },
        true);
    return (event_watch *)watch;
}

/* The remove functions wait for the event thread, so that the caller can free the callback afterwards. */

static void event_qt_remove_watch(struct event_watch *ew) {
    auto *watch = (QtGraphicsWorker::eventWatch *)ew;
    qt_event_run(
        [watch] {
            qt_timer->m_watches.remove(watch->fd);
            delete watch->sn;
            delete watch;
        },
        true);
}

static struct event_timeout *event_qt_add_timeout(int timeout, int multi, struct callback *cb) {
    auto *et = new QtGraphicsWorker::eventTimeout;
    et->multi = multi;
    et->cb = cb;
    qt_event_run([et, timeout] { qt_timer->addTimeout(et, timeout); }, false);
    return (event_timeout *)et;
}

static void event_qt_remove_timeout(struct event_timeout *et) {
    qt_event_run([et] { qt_timer->removeTimeout((QtGraphicsWorker::eventTimeout *)et); }, true);
}

static struct event_idle *event_qt_add_idle(int priority, struct callback *cb) {
    Q_UNUSED(priority);
    auto *ei = new QtGraphicsWorker::eventIdle;
    ei->cb = cb;
    qt_event_run([ei] { qt_timer->addIdle(ei); }, false);
    return (struct event_idle *)ei;
}

static struct event_thread *event_qt_add_thread(struct callback *cb) {
    Q_UNUSED(cb);
    return nullptr;
}

static void event_qt_remove_idle(struct event_idle *ei) {
    qt_event_run([ei] { qt_timer->removeIdle((QtGraphicsWorker::eventIdle *)ei); }, true);
}

static void event_qt_call_callback(struct callback_list *cb) {
    Q_UNUSED(cb);
    qCDebug(lcCore) << "event_qt_call_callback";
}

static struct event_methods event_qt_methods = {
    event_qt_main_loop_run, event_qt_main_loop_quit, event_qt_add_watch, event_qt_remove_watch,
    event_qt_add_timeout,   event_qt_remove_timeout, event_qt_add_idle,  event_qt_remove_idle,
    event_qt_add_thread,    event_qt_call_callback,
};
static struct event_priv *event_qt_new(struct event_methods *meth) {
    QThread::currentThread()->setObjectName("main");
    *meth = event_qt_methods;

    qCDebug(lcCore) << "Starting event thread : " << QThread::currentThread();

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
