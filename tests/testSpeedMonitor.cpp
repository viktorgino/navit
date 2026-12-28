#include <QTest>
#include <vector>

#include "config_loader_navit.h"
#include "core/speed_monitor.h"

/** A speed and a limit in km/h, and what the driver sees then */
struct Step {
    double speed;
    int limit;
    SpeedReading expected;
};
Q_DECLARE_METATYPE(std::vector<Step>)

class TestSpeedMonitor : public QObject {
    Q_OBJECT

    using Time = SpeedMonitor::Time;

    static NavitSpeedWarningConfig config(double tolerance, double minimum) {
        NavitSpeedWarningConfig ret;
        ret.tolerance = tolerance;
        ret.minimum = minimum;
        return ret;
    }

   private slots:
    void warns_data() {
        QTest::addColumn<double>("tolerance");
        QTest::addColumn<double>("minimum");
        QTest::addColumn<bool>("imperial");
        QTest::addColumn<std::vector<Step>>("steps");
        const auto metric = [](const char *name, double tolerance, double minimum, const std::vector<Step> &steps) {
            QTest::newRow(name) << tolerance << minimum << false << steps;
        };
        const auto miles = [](const char *name, const std::vector<Step> &steps) {
            QTest::newRow(name) << 5.0 << 3.0 << true << steps;
        };

        /* the limit itself, 3 km/h are more than 5 % of it */
        metric(
            "low limit", 5, 3,
            {{0, 30, {0, 30, false}},
             {30, 30, {30, 30, false}},
             {33, 30, {33, 30, false}},
             {33.2, 30, {33, 30, true}},
             {90, 30, {90, 30, true}}});
        /* 5 % are more than 3 km/h */
        metric(
            "high limit", 5, 3,
            {{125, 120, {125, 120, false}}, {126, 120, {126, 120, false}}, {126.6, 120, {127, 120, true}}});
        /* both are the same */
        metric("limit of 60", 5, 3, {{63, 60, {63, 60, false}}, {63.1, 60, {63, 60, true}}});
        metric("more tolerance", 10, 3, {{109, 100, {109, 100, false}}, {111, 100, {111, 100, true}}});
        metric("only the minimum", 0, 8, {{138, 130, {138, 130, false}}, {139, 130, {139, 130, true}}});
        metric(
            "no tolerance", 0, 0,
            {{50, 50, {50, 50, false}},
             {50.1, 50, {50, 50, true}},
             {48.1, 50, {48, 50, true}},
             {48, 50, {48, 50, false}}});

        metric(
            "hysteresis", 5, 3,
            {{53.5, 50, {54, 50, true}},
             {52.9, 50, {53, 50, true}},
             {51.1, 50, {51, 50, true}},
             {51, 50, {51, 50, false}},
             {52.9, 50, {53, 50, false}},
             {53.1, 50, {53, 50, true}},
             {0, 50, {0, 50, false}}});
        /* exactly as fast as it is allowed, with the noise of GPS */
        metric(
            "noise", 5, 3,
            {{52.8, 50, {53, 50, false}},
             {53.1, 50, {53, 50, true}},
             {52.7, 50, {53, 50, true}},
             {53.2, 50, {53, 50, true}},
             {52.6, 50, {53, 50, true}},
             {53, 50, {53, 50, true}}});

        metric(
            "unknown limit", 5, 3, {{200, -1, {200, -1, false}}, {200, 0, {200, -1, false}}, {0, -1, {0, -1, false}}});
        /* the last limit isn't used any more */
        metric(
            "limit gets unknown", 5, 3,
            {{60, 50, {60, 50, true}}, {60, -1, {60, -1, false}}, {60, 50, {60, 50, true}}, {60, 0, {60, -1, false}}});
        metric(
            "another limit", 5, 3,
            {{60, 50, {60, 50, true}}, {60, 80, {60, 80, false}}, {60, 30, {60, 30, true}}, {60, 50, {60, 50, true}}});
        /* a warning for the old limit doesn't begin the one for the new limit */
        metric(
            "hysteresis isn't for another limit", 5, 3,
            {{56, 50, {56, 50, true}},
             {62, 60, {62, 60, false}},
             {63.5, 60, {64, 60, true}},
             {62, 60, {62, 60, true}}});

        /* maptool rounds the limits in mph down to km/h */
        miles(
            "mph", {{0, 48, {0, 30, false}},
                    {48.28, 48, {30, 30, false}},
                    {51.2, 48, {32, 30, false}},
                    {51.3, 48, {32, 30, true}},
                    {112, 112, {70, 70, false}},
                    {118.2, 112, {73, 70, false}},
                    {118.3, 112, {74, 70, true}},
                    {118.3, -1, {74, -1, false}}});
        std::vector<Step> signs;
        for (int mph = 5; mph <= 85; mph += 5)
            signs.push_back({mph * 1.609344, static_cast<int>(mph * 1.609344), {mph, mph, false}});
        miles("all signs with mph", signs);
    }

    void warns() {
        QFETCH(double, tolerance);
        QFETCH(double, minimum);
        QFETCH(bool, imperial);
        QFETCH(std::vector<Step>, steps);
        SpeedMonitor monitor(config(tolerance, minimum));
        monitor.setImperial(imperial);
        for (const Step &step : steps) {
            const SpeedReading reading = monitor.update(step.speed, step.limit);
            QVERIFY2(
                reading == step.expected, qPrintable(QString("%1 with a limit of %2: %3, %4, %5")
                                                         .arg(step.speed)
                                                         .arg(step.limit)
                                                         .arg(reading.speed)
                                                         .arg(reading.limit)
                                                         .arg(reading.tooFast)));
        }
    }

    /** The driver sees the limit in a tunnel, but no speed and no warning */
    void knowsNoSpeed() {
        SpeedMonitor monitor({});
        QCOMPARE(monitor.update(80, 50), (SpeedReading{80, 50, true}));
        QCOMPARE(monitor.update(std::nullopt, 50), (SpeedReading{0, 50, false, false}));
        QCOMPARE(monitor.update(80, 50), (SpeedReading{80, 50, true}));
    }

    /** Once for each warning, and not for one that ends at once */
    void needsSound() {
        SpeedMonitor monitor({});
        Time now{1000000};
        const auto sounds = [&](std::vector<Step> steps) {
            int ret = 0;
            for (const Step &step : steps) {
                monitor.update(step.speed, step.limit);
                ret += monitor.needsSound(now);
                now += Time{1000};
            }
            return ret;
        };
        QCOMPARE(sounds({{50, 50, {}}, {50, 50, {}}, {50, 50, {}}, {50, 50, {}}}), 0);
        QCOMPARE(sounds({{60, 50, {}}, {60, 50, {}}}), 0);
        QCOMPARE(sounds({{60, 50, {}}}), 1);
        QCOMPARE(sounds({{70, 50, {}}, {70, 50, {}}, {70, 30, {}}, {70, 30, {}}, {52, 50, {}}, {53, 50, {}}}), 0);
        QCOMPARE(sounds({{50, 50, {}}, {60, 50, {}}, {60, 50, {}}, {60, 50, {}}, {60, 50, {}}}), 1);

        /* a street beside the motorway is matched for a moment again and again, or it has no limit there */
        std::vector<Step> steps;
        for (int i = 0; i < 20; i++) {
            steps.push_back({120, 130, {}});
            steps.push_back({120, i % 2 ? 50 : -1, {}});
        }
        QCOMPARE(sounds(steps), 0);
        /* the limit changes with every position, but it is always too fast */
        steps.assign({{120, 130, {}}});
        for (int i = 0; i < 20; i++) steps.push_back({120, i % 2 ? 50 : 30, {}});
        QCOMPARE(sounds(steps), 1);
    }
};

QTEST_GUILESS_MAIN(TestSpeedMonitor)
#include "testSpeedMonitor.moc"
