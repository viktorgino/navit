#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <atomic>
#include <memory>
#include <vector>

#include "NavitSignals.h"
#include "core/core_thread.h"

extern "C" {
#include "callback.h"
#include "event.h"
}

struct TimeoutTest {
    struct event_timeout *timeout = nullptr;
    int calls = 0;
};

static void count_call(TimeoutTest *test) { test->calls++; }

static void count_and_remove(TimeoutTest *test) {
    test->calls++;
    event_remove_timeout(test->timeout);
    test->timeout = nullptr;
}

class TestCoreThread : public QObject {
    Q_OBJECT

    static QThread *coreThread() {
        QThread *ret = nullptr;
        CoreThread::run([&] { ret = QThread::currentThread(); }, true);
        return ret;
    }

    /** Wait until everything that is queued has been handled */
    static void flush() {
        CoreThread::run([] {}, true);
    }

   private slots:
    void init() { CoreThread::start(); }
    void cleanup() { CoreThread::stop(); }

    void runsTasksOnItsThread() {
        QVERIFY(coreThread() != QThread::currentThread());
        QCOMPARE(coreThread(), coreThread());

        QThread *nested = nullptr;
        CoreThread::run([&] { nested = coreThread(); }, true); /* would block forever if it wasn't run directly */
        QCOMPARE(nested, coreThread());
    }

    void keepsOrderOfTasks() {
        std::vector<int> order;
        CoreThread::run([&] {
            CoreThread::post([&] { order.push_back(2); });
            CoreThread::run([&] { order.push_back(1); });
        });
        flush();
        flush(); /* the posted task is behind the first one */
        QCOMPARE(order, (std::vector<int>{1, 2}));
    }

    void handlesWhatWasPostedBeforeStart() {
        /* only possible in a new process, see main() */
        QVERIFY(s_posted_thread);
        QCOMPARE(s_posted_early.load(), 1);
        QVERIFY(s_timer_early > 1);
        QVERIFY(s_posted_thread != QThread::currentThread());
        s_early_timer.reset();
    }

    void dropsTasksAfterStop() {
        CoreThread::stop();
        bool called = false;
        CoreThread::post([&] { called = true; });
        QCoreApplication::processEvents();
        CoreThread::start();
        flush();
        QVERIFY(!called);

        CoreThread::stop();
        CoreThread::stop();
        QCOMPARE(coreThread(), QThread::currentThread());
    }

    void stopFinishesCurrentTask() {
        std::atomic<bool> started = false, finished = false, next = false;
        CoreThread::post([&] {
            started = true;
            QThread::msleep(50);
            finished = true;
        });
        while (!started) QThread::yieldCurrentThread();
        CoreThread::post([&] { next = true; });
        CoreThread::stop();
        QVERIFY(finished);
        QVERIFY(next); /* it was queued before */
    }

    void timerRepeats() {
        std::atomic<int> calls = 0;
        std::atomic<QThread *> thread = nullptr;
        CoreTimer timer([&] {
            thread = QThread::currentThread();
            calls++;
        });
        QTest::qWait(20);
        QCOMPARE(calls.load(), 0);
        timer.start(1, true);
        QTRY_VERIFY(calls > 3);
        QCOMPARE(thread.load(), coreThread());

        timer.stop();
        const int count = calls;
        QTest::qWait(30);
        QCOMPARE(calls.load(), count);
        timer.start(0, true);
        QTRY_VERIFY(calls > count);
    }

    void timerIsCalledOnce() {
        std::atomic<int> calls = 0;
        CoreTimer timer([&] { calls++; });
        timer.start(1, false);
        QTRY_COMPARE(calls.load(), 1);
        QTest::qWait(30);
        QCOMPARE(calls.load(), 1);
    }

    void timerIsNotCalledAfterDestruction() {
        for (int i = 0; i < 200; i++) {
            auto alive = std::make_unique<std::atomic<bool>>(true);
            std::atomic<bool> failed = false;
            {
                CoreTimer timer([&] {
                    if (!*alive) failed = true;
                });
                timer.start(0, true);
                if (i % 2) QThread::yieldCurrentThread();
            }
            *alive = false;
            flush();
            QVERIFY(!failed);
        }
    }

    void timerCanBeStoppedAndDestroyedByItsFunction() {
        std::atomic<int> calls = 0;
        CoreTimer *stopped = nullptr;
        CoreTimer first([&] {
            calls++;
            stopped->stop();
        });
        stopped = &first;
        first.start(0, true);
        QTRY_COMPARE(calls.load(), 1);
        QTest::qWait(20);
        QCOMPARE(calls.load(), 1);

        std::unique_ptr<CoreTimer> second;
        second = std::make_unique<CoreTimer>([&, text = std::string(100, 'x')] {
            second.reset();
            if (text == std::string(100, 'x')) calls++; /* the function still exists */
        });
        second->start(0, true);
        QTRY_COMPARE(calls.load(), 2);
        QTest::qWait(20);
        QCOMPARE(calls.load(), 2);
    }

    void timerIsNotCalledAfterStop() {
        std::atomic<int> calls = 0;
        CoreTimer timer([&] { calls++; });
        timer.start(0, true);
        QTRY_VERIFY(calls > 0);
        CoreThread::stop();
        const int count = calls;
        QTest::qWait(20);
        timer.start(0, true);
        QTest::qWait(20);
        QCOMPARE(calls.load(), count);
    }

    void signalsAreDeliveredToTheThreadOfTheReceiver() {
        NavitSignals navit;
        QObject here;
        auto *there = new QObject;
        QThread *thread_here = nullptr;
        std::atomic<QThread *> thread_there = nullptr;
        connect(&navit, &NavitSignals::layoutChanged, &here, [&] { thread_here = QThread::currentThread(); });
        connect(&navit, &NavitSignals::layoutChanged, there, [&] { thread_there = QThread::currentThread(); });
        CoreThread::adopt(there);

        CoreThread::run([&] { emit navit.layoutChanged(); }, true);
        QCOMPARE(thread_there.load(), coreThread());
        QVERIFY(!thread_here);
        QTRY_COMPARE(thread_here, QThread::currentThread());
        CoreThread::run([there] { delete there; }, true);
    }

    void timeoutForC() {
        TimeoutTest once, repeated, removed;
        struct callback *callbacks[] = {
            callback_new_1(callback_cast(count_call), &once),
            callback_new_1(callback_cast(count_call), &repeated),
            callback_new_1(callback_cast(count_and_remove), &removed),
        };
        CoreThread::run(
            [&] {
                once.timeout = event_add_timeout(1, 0, callbacks[0]);
                repeated.timeout = event_add_timeout(1, 1, callbacks[1]);
                removed.timeout = event_add_timeout(1, 0, callbacks[2]);
            },
            true);
        const auto calls = [](const TimeoutTest &test) {
            int ret;
            CoreThread::run([&] { ret = test.calls; }, true);
            return ret;
        };
        QTRY_VERIFY(calls(repeated) > 3);
        QTRY_COMPARE(calls(once), 1);
        QTRY_COMPARE(calls(removed), 1);
        CoreThread::run([&] { event_remove_timeout(repeated.timeout); }, true);
        const int count = calls(repeated);
        QTest::qWait(20);
        QCOMPARE(calls(repeated), count);
        QCOMPARE(calls(once), 1);
        QCOMPARE(calls(removed), 1);
        for (struct callback *callback : callbacks) callback_destroy(callback);
    }

    void idleForC() {
        TimeoutTest test;
        struct callback *callback = callback_new_1(callback_cast(count_call), &test);
        struct event_idle *idle = nullptr;
        CoreThread::run([&] { idle = event_add_idle(50, callback); }, true);
        QTest::qWait(20);
        CoreThread::run([&] { event_remove_idle(idle); }, true);
        const int count = test.calls;
        QVERIFY(count > 1);
        QTest::qWait(20);
        QCOMPARE(test.calls, count);
        callback_destroy(callback);
    }

   public:
    static inline std::atomic<int> s_posted_early = 0, s_timer_early = 0;
    static inline std::atomic<QThread *> s_posted_thread = nullptr;
    static inline std::unique_ptr<CoreTimer> s_early_timer;
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    CoreThread::post([] {
        TestCoreThread::s_posted_early++;
        TestCoreThread::s_posted_thread = QThread::currentThread();
    });
    TestCoreThread::s_early_timer = std::make_unique<CoreTimer>([] { TestCoreThread::s_timer_early++; });
    TestCoreThread::s_early_timer->start(1, true);
    CoreThread::start();
    CoreThread::run([] {}, true);
    /* the timer is stopped after the first test */
    while (TestCoreThread::s_timer_early < 2) QThread::yieldCurrentThread();

    TestCoreThread test;
    return QTest::qExec(&test, argc, argv);
}

#include "testCoreThread.moc"
