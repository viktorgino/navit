#include "core/core_thread.h"

#include <atomic>
#include <memory>
#include <mutex>

#include <QCoreApplication>
#include <QThread>
#include <QTimer>

#include "core/logging.h"

namespace {
enum class State { NotStarted, Running, Stopped };

/** Ends the thread before it is destroyed, also if the program exits without CoreThread::stop() */
struct ThreadDeleter {
    void operator()(QThread *thread) const {
        thread->quit();
        thread->wait();
        delete thread;
    }
};

std::unique_ptr<QThread, ThreadDeleter> core_thread;
std::atomic<State> state = State::NotStarted;

/**
 * Belongs to the core thread as long as it is running. All tasks are for it, and the timers are its children.
 *
 * It is never destroyed on purpose: tasks can be posted and timers can be destroyed until the end of the program,
 * also by the destructors of other static objects.
 */
QObject *context() {
    static QObject *const object = new QObject;
    return object;
}

bool is_other_thread() { return state == State::Running && QThread::currentThread() != core_thread.get(); }
}  // namespace

void CoreThread::start() {
    if (state == State::Running) return;
    core_thread.reset(new QThread);
    core_thread->setObjectName("core");
    context()->moveToThread(core_thread.get());
    state = State::Running;
    core_thread->start();
    qCDebug(lcCore) << "Started the core thread";
}

void CoreThread::stop() {
    if (state != State::Running) return;
    Q_ASSERT(is_other_thread());

    QThread *const current = QThread::currentThread();
    run(
        [current] {
            /* drop everything that isn't started yet, the objects it is for are about to be destroyed */
            QCoreApplication::removePostedEvents(context());
            const QList<QTimer *> timers = context()->findChildren<QTimer *>(Qt::FindDirectChildrenOnly);
            for (QTimer *timer : timers) timer->stop();
            context()->moveToThread(current);
        },
        true);
    core_thread->quit();
    core_thread->wait();
    state = State::Stopped;
    core_thread.reset();
}

void CoreThread::run(std::function<void()> task, bool wait) {
    if (!is_other_thread())
        task();
    else
        QMetaObject::invokeMethod(
            context(), std::move(task), wait ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

void CoreThread::post(std::function<void()> task) {
    if (state != State::Stopped) QMetaObject::invokeMethod(context(), std::move(task), Qt::QueuedConnection);
}

bool CoreThread::isCurrent() { return !is_other_thread(); }

void CoreThread::adopt(QObject *object) {
    if (is_other_thread()) object->moveToThread(core_thread.get());
}

void CoreObjectDeleter::operator()(QObject *object) const {
    /* The destructor of a receiver would use the object otherwise, while the core thread destroys it. Qt has locks for
     * that, so that the memory is still there, but the class of the object changes meanwhile. */
    object->disconnect();
    CoreThread::run([object] { delete object; });
}

/** The timer doesn't belong to a thread until it is used, because the core thread may be started later */
static void claim_timer(QTimer *timer) {
    if (!timer->thread()) timer->moveToThread(QThread::currentThread());
}

CoreTimer::CoreTimer(std::function<void()> function) : m_timer(new QTimer) {
    QObject::connect(m_timer, &QTimer::timeout, m_timer, std::move(function));
    m_timer->moveToThread(nullptr);
}

CoreTimer::~CoreTimer() {
    CoreThread::run(
        [timer = m_timer] {
            claim_timer(timer);
            timer->stop();
            /* it is still used afterwards if this is called by its function */
            timer->disconnect();
            timer->deleteLater();
        },
        true);
}

void CoreTimer::start(int interval, bool repeat) {
    CoreThread::run([timer = m_timer, interval, repeat] {
        if (state == State::Stopped) return;
        claim_timer(timer);
        timer->setParent(context());
        timer->setSingleShot(!repeat);
        timer->start(interval);
    });
}

void CoreTimer::stop() {
    CoreThread::run(
        [timer = m_timer] {
            claim_timer(timer);
            timer->stop();
        },
        true);
}
