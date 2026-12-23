#include <QGuiApplication>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include "graphics/gui/returntimer.h"

/** With a clock that only goes on in pass() */
class TestReturnTimer : public QObject {
    Q_OBJECT

    std::chrono::steady_clock::time_point m_now;
    std::unique_ptr<ReturnTimer> m_timer;
    std::unique_ptr<QQuickWindow> m_window;
    int m_timeouts = 0;

    Q_SLOT void countTimeout() { m_timeouts++; }

    /** Like in the program: a position per second */
    void pass(double seconds, double speed) {
        for (int i = 0; i < qRound(seconds * 10); i++) {
            if (i % 10 == 0) m_timer->addSpeed(speed);
            wait(0.1);
        }
    }
    void wait(double seconds) {
        for (int i = 0; i < qRound(seconds * 10); i++) {
            m_now += std::chrono::milliseconds(100);
            m_timer->update();
        }
    }
    /** @return the seconds until it is time, or -1 if it isn't within a minute */
    double timeLeft(double speed = 50) {
        const int before = m_timeouts;
        for (int i = 0; i < 600; i++) {
            if (i % 10 == 0) m_timer->addSpeed(speed);
            wait(0.1);
            if (m_timeouts > before) return (i + 1) / 10.;
        }
        return -1;
    }

   private slots:
    void init() {
        m_window = std::make_unique<QQuickWindow>();
        m_window->resize(200, 200);
        m_timer = std::make_unique<ReturnTimer>();
        m_timer->setClock([this] { return m_now; });
        m_timer->setWindow(m_window.get());
        m_timer->setDelay(10);
        m_timeouts = 0;
        /* the class belongs to a plugin, and doesn't export its signals */
        QVERIFY(connect(m_timer.get(), SIGNAL(timeout()), this, SLOT(countTimeout())));
    }

    void waitsWhileDriving() {
        pass(20, 50);
        QCOMPARE(m_timeouts, 0); /* the map is at the vehicle */
        m_timer->setActive(true);
        QCOMPARE(m_timer->remaining(), 1.);
        pass(5, 50);
        QVERIFY(std::abs(m_timer->remaining() - 0.5) < 0.02);
        QCOMPARE(m_timeouts, 0);
        const double left = timeLeft();
        QVERIFY2(std::abs(left - 5) < 0.2, qPrintable(QString::number(left)));
        /* something is opened and closed again */
        pass(8, 50);
        m_timer->setActive(false);
        QCOMPARE(m_timer->remaining(), 1.);
        pass(20, 50);
        QCOMPARE(m_timeouts, 1);
        m_timer->setActive(true);
        QVERIFY(std::abs(timeLeft() - 10) < 0.2);
    }

    void delayCanBeChanged() {
        m_timer->setActive(true);
        m_timer->setDelay(0);
        QCOMPARE(timeLeft(), -1.);
        QCOMPARE(m_timer->remaining(), 1.);
        m_timer->setDelay(2);
        QVERIFY(std::abs(timeLeft() - 2) < 0.2);
    }

    void parkedDriverMayLook() {
        m_timer->setActive(true);
        QCOMPARE(timeLeft(0), -1.);
        QCOMPARE(timeLeft(2.5), -1.); /* of a receiver that isn't exact */
        QCOMPARE(m_timer->remaining(), 1.);
        QVERIFY(std::abs(timeLeft(5) - 10) < 0.2);
    }

    void redLightStopsTheTime() {
        m_timer->setActive(true);
        pass(4, 50);
        const double remaining = m_timer->remaining();
        QCOMPARE(timeLeft(0), -1.);
        QCOMPARE(m_timer->remaining(), remaining);
        QVERIFY(std::abs(timeLeft() - 6) < 0.2);

        /* not at the moment when the vehicle starts */
        pass(9.5, 50);
        pass(30, 0);
        QCOMPARE(m_timeouts, 1);
        QVERIFY(std::abs(timeLeft() - 3) < 0.2);
        /* but it does go back in stop-and-go traffic */
        for (int i = 0; i < 4 && m_timeouts < 3; i++) {
            pass(4, 10);
            pass(5, 0);
        }
        QCOMPARE(m_timeouts, 3);
        /* a short time doesn't get longer */
        m_timer->setDelay(1);
        pass(5, 0);
        QVERIFY(std::abs(timeLeft() - 1) < 0.2);
    }

    void lostPositionStopsTheTime() {
        m_timer->setActive(true);
        pass(2, 50);
        wait(30);
        QCOMPARE(m_timeouts, 0);
        QVERIFY(m_timer->remaining() > 0.3);
        QVERIFY(timeLeft() > 2.9);
        /* the computer has slept */
        pass(1, 50);
        m_now += std::chrono::hours(1);
        m_timer->update();
        QCOMPARE(m_timeouts, 1);
        QVERIFY(m_timer->remaining() > 0.8);
    }

    void touchStartsTheTimeAgain() {
        m_timer->setActive(true);
        const std::unique_ptr<QPointingDevice> screen(QTest::createTouchDevice());
        const auto starts_again = [&](const char *what) {
            QVERIFY2(m_timer->remaining() == 1, what);
            const double left = timeLeft();
            QVERIFY2(std::abs(left - 10) < 0.2, qPrintable(QString("%1: %2").arg(what).arg(left)));
        };
        /* nothing happens as long as it isn't released, also if nothing moves */
        pass(8, 50);
        QTest::mousePress(m_window.get(), Qt::LeftButton, {}, {50, 50});
        QCOMPARE(timeLeft(), -1.);
        QTest::mouseMove(m_window.get(), {60, 60});
        QTest::mouseRelease(m_window.get(), Qt::LeftButton, {}, {60, 60});
        starts_again("mouse");
        if (QTest::currentTestFailed()) return;

        pass(8, 50);
        QTest::touchEvent(m_window.get(), screen.get()).press(0, QPoint(50, 50)).press(1, QPoint(90, 50));
        QCOMPARE(timeLeft(), -1.);
        QTest::touchEvent(m_window.get(), screen.get()).move(0, QPoint(50, 50)).release(1, QPoint(90, 50));
        QCOMPARE(timeLeft(), -1.);
        QTest::touchEvent(m_window.get(), screen.get()).release(0, QPoint(50, 50));
        starts_again("fingers");
        if (QTest::currentTestFailed()) return;

        pass(8, 50);
        QWheelEvent wheel({50, 50}, {50, 50}, {}, {0, 120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(m_window.get(), &wheel);
        starts_again("wheel");
        if (QTest::currentTestFailed()) return;

        /* the system takes the fingers, for example to change to another program */
        QTest::touchEvent(m_window.get(), screen.get()).press(0, QPoint(50, 50));
        QCOMPARE(timeLeft(), -1.);
        QTouchEvent cancel(QEvent::TouchCancel, screen.get());
        QCoreApplication::sendEvent(m_window.get(), &cancel);
        starts_again("canceled");
        if (QTest::currentTestFailed()) return;

        /* a mouse that is only moved isn't a touch */
        pass(8, 50);
        QTest::mouseMove(m_window.get(), {70, 70});
        QVERIFY(std::abs(timeLeft() - 2) < 0.2);
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    TestReturnTimer test;
    return QTest::qExec(&test, argc, argv);
}

#include "testReturnTimer.moc"
