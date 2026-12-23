#include <QTest>
#include <vector>

#include "core/driving_monitor.h"

/** With a clock that only goes on in pass() */
class TestDrivingMonitor : public QObject {
    Q_OBJECT

    using Time = DrivingMonitor::Time;
    static constexpr double unknown = -1;

    DrivingMonitor m_monitor{8};
    Time m_now{0};
    int m_changes = 0; /**< How often the user interface was another one */

    void count(const std::function<void()> &change) {
        const bool before = m_monitor.isReduced();
        change();
        if (m_monitor.isReduced() != before) m_changes++;
    }

    /** Only the time passes, like without a position. pass() is only called when it is necessary. */
    void wait(double seconds) {
        const Time end = m_now + Time(qRound(seconds * 1000));
        while (m_monitor.nextChange() && *m_monitor.nextChange() <= end) {
            m_now = std::max(m_now, *m_monitor.nextChange());
            count([&] { m_monitor.pass(m_now); });
        }
        m_now = end;
    }

    /** A position per second, the first one at once */
    void drive(double seconds, double speed) {
        for (int i = 0; i < qRound(seconds); i++) {
            count([&] { m_monitor.update(speed == unknown ? std::nullopt : std::optional(speed), m_now); });
            wait(1);
        }
    }

   private slots:
    void init() {
        m_monitor = DrivingMonitor(8);
        m_now = Time(1000000);
        m_changes = 0;
    }

    void beginsQuickly() {
        QVERIFY(!m_monitor.isReduced());
        drive(60, 0);
        QVERIFY(!m_monitor.isReduced() && !m_monitor.nextChange());
        /* one wrong position isn't enough */
        drive(1, 40);
        QVERIFY(!m_monitor.isReduced());
        drive(5, 0);
        QCOMPARE(m_changes, 0);
        drive(2, 40);
        QVERIFY(m_monitor.isReduced() && m_monitor.isDriving());
        /* it isn't necessary to look at the clock */
        QVERIFY(!m_monitor.nextChange());

        /* the same for a receiver with 10 positions per second */
        init();
        for (int i = 0; i < 5; i++) {
            m_monitor.update(40, m_now);
            QVERIFY(!m_monitor.isReduced());
            m_now += Time(100);
        }
        m_monitor.update(40, m_now);
        QVERIFY(m_monitor.isReduced());
    }

    void comparesWithTheLimit_data() {
        QTest::addColumn<double>("limit");
        QTest::addColumn<double>("speed");
        QTest::addColumn<bool>("begins"); /**< to be reduced */
        QTest::addColumn<bool>("ends");
        QTest::newRow("walking") << 8. << 5. << false << true;
        QTest::newRow("faster than walking") << 8. << 5.1 << false << false;
        QTest::newRow("limit") << 8. << 8. << false << false;
        QTest::newRow("faster") << 8. << 8.1 << true << false;
        QTest::newRow("higher limit, slow") << 16. << 10. << false << true;
        QTest::newRow("higher limit") << 16. << 15.9 << false << false;
        QTest::newRow("higher limit, faster") << 16. << 16.1 << true << false;
    }
    void comparesWithTheLimit() {
        QFETCH(double, limit);
        QFETCH(double, speed);
        m_monitor = DrivingMonitor(limit);
        drive(30, speed);
        QTEST(m_monitor.isReduced(), "begins");
        drive(5, 50);
        QVERIFY(m_monitor.isReduced());
        drive(30, speed);
        QTEST(!m_monitor.isReduced(), "ends");
    }

    void endsSlowly() {
        drive(10, 50);
        drive(7, 0);
        QVERIFY(m_monitor.isReduced());
        drive(2, 0);
        QVERIFY(!m_monitor.isReduced());

        /* a vehicle that stands gets no more positions after the first one */
        drive(10, 50);
        drive(1, 0);
        QCOMPARE(*m_monitor.nextChange(), m_now + Time(7000));
        wait(6.9);
        QVERIFY(m_monitor.isReduced());
        wait(0.1);
        QVERIFY(!m_monitor.isReduced());
        QCOMPARE(m_changes, 4);
    }

    /** The user interface doesn't change all the time */
    void staysInTraffic() {
        drive(5, 50);
        for (int i = 0; i < 20; i++) {
            drive(7, 0);
            drive(1, 6);
            drive(3, 15);
        }
        QCOMPARE(m_changes, 1);
        /* around the limit */
        for (int i = 0; i < 60; i++) drive(1, i % 2 ? 7 : 9);
        QCOMPARE(m_changes, 1);
        /* a red light */
        drive(40, 0);
        drive(20, 50);
        QCOMPARE(m_changes, 3);
    }

    void losesThePosition() {
        /* nobody has to wait for the first one */
        drive(600, unknown);
        QVERIFY(!m_monitor.isReduced() && !m_monitor.nextChange());

        /* a tunnel */
        drive(10, 80);
        drive(240, unknown);
        QVERIFY(m_monitor.isReduced());
        drive(10, 80);
        QCOMPARE(m_changes, 1);

        /* a garage */
        drive(1, unknown);
        wait(298.9);
        QVERIFY(m_monitor.isReduced());
        wait(0.1);
        QVERIFY(!m_monitor.isReduced());

        /* the vehicle stood already, or it stands when the position is there again */
        drive(10, 50);
        drive(3, 0);
        drive(6, unknown);
        QVERIFY(!m_monitor.isReduced());
        drive(10, 50);
        drive(30, unknown);
        QVERIFY(m_monitor.isReduced());
        drive(9, 0);
        QVERIFY(!m_monitor.isReduced());

        /* it is the same vehicle after the tunnel, but one position is not enough */
        drive(1, 50);
        drive(1, unknown);
        drive(1, 50);
        QVERIFY(!m_monitor.isReduced());
    }

    void passengerUsesEverything() {
        drive(10, 50);
        count([&] { m_monitor.allowPassenger(m_now); });
        QVERIFY(!m_monitor.isReduced() && m_monitor.isDriving());
        drive(599, 50);
        QVERIFY(!m_monitor.isReduced());
        drive(1, 50);
        QVERIFY(m_monitor.isReduced());
        QCOMPARE(m_changes, 3);

        /* the time starts again with each touch of the button */
        m_monitor.allowPassenger(m_now);
        drive(400, 50);
        m_monitor.allowPassenger(m_now);
        drive(400, 50);
        QVERIFY(!m_monitor.isReduced());

        /* a red light changes nothing */
        drive(100, 0);
        QVERIFY(!m_monitor.isDriving());
        drive(5, 50);
        QVERIFY(m_monitor.isDriving() && !m_monitor.isReduced());

        /* the passenger may have left the vehicle */
        m_monitor.allowPassenger(m_now);
        drive(1, 0);
        wait(130);
        QVERIFY(!m_monitor.nextChange());
        drive(2, 50);
        QVERIFY(m_monitor.isReduced());
    }
};

QTEST_GUILESS_MAIN(TestDrivingMonitor)
#include "testDrivingMonitor.moc"
