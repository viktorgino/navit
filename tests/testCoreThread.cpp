#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <atomic>
#include <memory>
#include <vector>

#include "NavitSignals.h"
#include "core/core_thread.h"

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

    void adoptedObjectIsDestroyedByItsThread() {
        std::atomic<QThread *> thread = nullptr;
        struct Object : QObject {
            explicit Object(std::atomic<QThread *> &destroyed_by) : thread(destroyed_by) {}
            ~Object() override { thread = QThread::currentThread(); }
            std::atomic<QThread *> &thread;
        };
        const auto create = [&] {
            std::unique_ptr<QObject, CoreObjectDeleter> ret(new Object(thread));
            CoreThread::adopt(ret.get());
            return ret;
        };
        QThread *const core = coreThread();

        auto object = create();
        object.reset();
        flush();
        QCOMPARE(thread.load(), core);

        /* stop() waits for what is queued before it, instead of dropping it */
        thread = nullptr;
        object = create();
        std::atomic<bool> started = false, proceed = false;
        CoreThread::post([&] {
            started = true;
            while (!proceed) QThread::yieldCurrentThread();
        });
        while (!started) QThread::yieldCurrentThread();
        object.reset();
        const bool queued = !thread;
        proceed = true;
        QVERIFY(queued);
        CoreThread::stop();
        QCOMPARE(thread.load(), core);

        /* there is nothing to wait for without the thread */
        thread = nullptr;
        object = create();
        object.reset();
        QCOMPARE(thread.load(), QThread::currentThread());
    }

    /** A receiver may be destroyed right after the object, it must not use it any more */
    void adoptedObjectIsDisconnectedAtOnce() {
        std::unique_ptr<NavitSignals, CoreObjectDeleter> object(new NavitSignals);
        QObject receiver;
        const QMetaObject::Connection connection =
            connect(object.get(), &NavitSignals::layoutChanged, &receiver, [] {});
        QVERIFY(connection);
        CoreThread::adopt(object.get());
        std::atomic<bool> started = false, proceed = false;
        CoreThread::post([&] {
            started = true;
            while (!proceed) QThread::yieldCurrentThread();
        });
        while (!started) QThread::yieldCurrentThread();
        object.reset(); /* it is still there, the thread is busy */
        const bool connected = static_cast<bool>(connection);
        proceed = true;
        flush(); /* the thread must not look at the variables any more when they are gone */
        QVERIFY(!connected);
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
