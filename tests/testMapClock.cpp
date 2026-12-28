#include <QGuiApplication>
#include <QSignalSpy>
#include <QTest>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <random>
#include <utility>
#include <vector>

#include "core/coordinates.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_clock.h"
#include "renderer3d/picture_pacer.h"

/** @brief A screen that shows the last picture that was ready with each refresh, and counts how long each one is seen
 */
class Screen {
   public:
    Screen(double rate, double begin) : m_refresh(1 / rate), m_begin(begin) {}

    double refreshAfter(double time) const {
        return m_begin + (std::floor((time - m_begin) / m_refresh) + 1) * m_refresh;
    }
    void show(double ready) {
        const double seen = refreshAfter(ready);
        if (m_last > 0) times.push_back(static_cast<int>(std::lround((seen - m_last) / m_refresh)));
        m_last = seen;
    }

    std::vector<int> times; /**< In refreshes */

   private:
    double m_refresh, m_begin, m_last = 0;
};

/** @brief Calls a function for each signal. A test can only connect to what is in a library by its name. */
class Listener : public QObject {
    Q_OBJECT

   public:
    Listener(const QObject &sender, const char *signal, std::function<void()> heard) : m_heard(std::move(heard)) {
        connect(&sender, signal, this, SLOT(hear()));
    }

   private slots:
    void hear() const { m_heard(); }

   private:
    std::function<void()> m_heard;
};

/** @brief A car on a straight road, with a clock that only moves on when the test wants it */
class ClockedDrive {
   public:
    using Seconds = std::chrono::duration<double>;
    static constexpr double lat = 53.23, lng = -0.54;

    MapCameraController camera;
    MapClock clock;
    double now = 1000;
    std::vector<double> ticks; /**< The time of each one */
    std::vector<double> steps; /**< How far the car on the screen has moved with each one, in meters */
    int pictures = 0;          /**< That something has asked for */

    explicit ClockedDrive(double refresh_rate, int limit, double speed, double zoom = 16) : m_speed(speed) {
        camera.setClock([this] { return at(now); });
        camera.setViewport({1280, 720});
        camera.setZoomLevel(zoom);
        camera.setFollowVehicle(true);
        clock.setScreen(refresh_rate, [this] { return now; });
        clock.setLimit(limit);
        clock.setCamera(&camera);
        m_next_fix = now;
    }

    void setSpeed(double speed) { m_speed = speed; }
    double driven() const { return m_driven; }

    /** There is no window. What it does with a FrameAnimation is done here, with one call for each refresh. */
    void drive(double seconds) {
        const double end = now + seconds;
        while (now < end) {
            double next = clock.needsEveryPicture() ? now + 1 / rate() : clock.nextTime().value_or(end);
            const bool is_fix = m_next_fix <= next;
            next = std::min(next, m_next_fix);
            m_driven += m_speed / 3.6 * (next - now);
            now = next;
            const double before = place();
            m_asked = false;
            if (is_fix) {
                camera.updateVehicle(position(), 0, m_speed);
                m_next_fix += 1;
                if (m_asked) pictures++;
                continue;
            }
            if (now >= end) break;
            if (clock.needsEveryPicture())
                clock.nextPicture(1 / rate());
            else
                clock.tick();
            ticks.push_back(now);
            steps.push_back(place() - before);
            if (m_asked) pictures++;
        }
    }

    /** How far north the car on the screen is, in meters */
    double place() const {
        const double begin = mercator_from_geo({lat, lng}).y();
        return (camera.vehicleCoordinate().y() - begin) / mercator_scale(begin);
    }

   private:
    double m_speed; /**< In km/h */
    double m_driven = 0;
    double m_next_fix = 0;
    bool m_asked = false;
    Listener m_camera_moves{camera, SIGNAL(cameraChanged()), [this] { m_asked = true; }};
    Listener m_vehicle_moves{camera, SIGNAL(vehicleChanged()), [this] { m_asked = true; }};

    double rate() const { return 60; }
    GeoCoord position() const {
        const QPointF begin = mercator_from_geo({lat, lng});
        return geo_from_mercator(begin + QPointF(0, m_driven * mercator_scale(begin.y())));
    }
    static VehicleMotion::Time at(double seconds) {
        return VehicleMotion::Time(std::chrono::duration_cast<VehicleMotion::Time::duration>(Seconds(seconds)));
    }
};

class TestMapClock : public QObject {
    Q_OBJECT

   private slots:
    void choosesWholeRefreshes_data() {
        QTest::addColumn<double>("rate");
        QTest::addColumn<double>("limit");
        QTest::addColumn<int>("refreshes");

        QTest::newRow("no limit") << 60. << 0. << 1;
        QTest::newRow("50 Hz") << 50. << 30. << 2;
        QTest::newRow("59.94 Hz") << 59.94 << 30. << 2;
        QTest::newRow("60 Hz") << 60. << 30. << 2;
        QTest::newRow("60.3 Hz") << 60.3 << 30. << 2;
        QTest::newRow("75 Hz") << 75. << 30. << 3;
        QTest::newRow("90 Hz") << 90. << 30. << 3;
        QTest::newRow("120 Hz") << 120. << 30. << 4;
        QTest::newRow("144 Hz") << 144. << 30. << 5;
        QTest::newRow("60 of 144 Hz") << 144. << 60. << 3;
        QTest::newRow("20 of 60 Hz") << 60. << 20. << 3;
        QTest::newRow("slow screen") << 30. << 30. << 1;
        QTest::newRow("more than there are") << 60. << 100. << 1;
    }

    void choosesWholeRefreshes() {
        QFETCH(double, rate);
        QFETCH(double, limit);
        QTEST(PicturePacer::refreshesPerPicture(rate, limit), "refreshes");
    }

    void ignoresNonsenseOfTheSystem() {
        PicturePacer pacer;
        for (const double rate : {0., -1., 1e6, std::nan("")}) {
            pacer.setRate(rate, 30);
            QCOMPARE(pacer.refreshes(), 2);
            QCOMPARE(pacer.interval(), 1 / 30.);
        }
    }

    /** No picture is seen twice as long as the next one, and nearly all of them equally long */
    void showsPicturesEvenly_data() {
        QTest::addColumn<double>("rate");
        QTest::addColumn<double>("told");
        QTest::addColumn<double>("limit");
        for (const double rate : {50., 60., 75., 90., 144.}) {
            for (const double limit : {20., 30.})
                QTest::addRow("%g Hz, %g pictures", rate, limit) << rate << rate << limit;
        }
        /* the system rounds it */
        QTest::newRow("59.94 Hz") << 59.94 << 60. << 30.;
    }

    /** What a system tells isn't always right, and the time until it is found out is short */
    void findsTheRateOfTheScreen_data() {
        QTest::addColumn<double>("rate");
        QTest::addColumn<double>("told");
        const auto row = [](double rate, double told) {
            QTest::addRow("%g Hz, called %g Hz", rate, told) << rate << told;
        };
        row(60, 60);
        row(59.94, 60);
        row(59.94, 59);
        row(60, 59);
        row(60.3, 60);
        row(59.7, 60);
        row(60.5, 60);
        row(49.95, 50);
        row(74.97, 75);
        row(143.98, 143);
        row(143.86, 144);
    }
    void findsTheRateOfTheScreen() {
        QFETCH(double, rate);
        QFETCH(double, told);
        std::mt19937 random(1);
        const auto late = [&] { return 0.0002 + 0.0008 * static_cast<double>(random() % 10000) / 10000; };
        const Screen screen(rate, 0);
        PicturePacer pacer;
        pacer.setRate(told, 30);
        double now = 100, last = now, stop = 160;
        int refreshes = 0;
        while (now < 700) {
            if (now > stop) {
                /* the vehicle stops from time to time, that doesn't undo what is known */
                now += 100.0037;
                stop = now + 60;
                last = now;
            }
            for (; pacer.needsRefreshes(now); refreshes++) {
                last = now = screen.refreshAfter(now) + late();
                pacer.addRefresh(now);
            }
            now = last = std::max(now, pacer.nextTime(last, now));
            /* each one begins in the first half of a refresh, the last half is the reserve */
            const double part = std::fmod(now * rate, 1.);
            if (now > 105)
                QVERIFY2(part < 0.5, qPrintable(QString("%1 of a refresh after %2 s").arg(part).arg(now - 100)));
        }
        QVERIFY2(refreshes < 300, qPrintable(QString::number(refreshes)));
    }

    /** Some screens refresh when there is a picture. It isn't tried again and again to find out when that is. */
    void screenWithoutAFixedRate() {
        std::mt19937 random(1);
        PicturePacer pacer;
        pacer.setRate(60, 30);
        int refreshes = 0;
        double now = 100;
        for (double last = now; now < 400; last = now) {
            while (pacer.needsRefreshes(now)) {
                pacer.addRefresh(now += 0.01 + static_cast<double>(random() % 1000) / 1e5);
                refreshes++;
            }
            now = std::max(now, pacer.nextTime(last, now));
        }
        QVERIFY2(refreshes < 300, qPrintable(QString::number(refreshes)));
    }

    void showsPicturesEvenly() {
        QFETCH(double, rate);
        QFETCH(double, told);
        QFETCH(double, limit);
        std::mt19937 random(1);
        const auto between = [&](double from, double to) {
            return from + (to - from) * static_cast<double>(random() % 10000) / 10000;
        };
        /* the grid can begin anywhere between two refreshes */
        for (int part = 0; part < 8; part++) {
            const double refresh = 1 / rate;
            Screen screen(rate, 100 + part * refresh / 8);
            PicturePacer pacer;
            pacer.setRate(told, limit);
            double now = 100.1;
            double last = now;
            int count = 0;
            while (count < 30 * limit) {
                /* the window waits for the screen for a few refreshes, the map only gets some of its pictures */
                for (int i = 1; pacer.needsRefreshes(now); i++) {
                    now = screen.refreshAfter(now) + between(0.0002, 0.0015);
                    pacer.addRefresh(now);
                    if (i % pacer.refreshes() != 0) continue;
                    last = now;
                    screen.show(now + between(0.002, 0.5 * refresh));
                }
                now = std::max(now, pacer.nextTime(last, now)) + between(0, 0.0015);
                last = now;
                screen.show(now + between(0.002, 0.5 * refresh));
                count++;
            }
            const int wanted = pacer.refreshes();
            for (std::size_t i = 10; i < screen.times.size(); i++) {
                const int time = screen.times[i], before = screen.times[i - 1];
                QVERIFY2(
                    time < 2 * before && before < 2 * time,
                    qPrintable(
                        QString("%1 after %2 refreshes, picture %3, part %4").arg(time).arg(before).arg(i).arg(part)));
            }
            /* a refresh more or less can't be seen if there are many, and timers aren't better than that at 144 Hz */
            const auto usual = std::ranges::count(screen.times, wanted);
            const double least = wanted <= 3 ? 0.97 : 0.7;
            QVERIFY2(usual > least * screen.times.size(), qPrintable(QString::number(usual)));
        }
    }

    /** A picture that takes too long isn't followed by several ones at once */
    void goesOnAfterADelay() {
        PicturePacer pacer;
        pacer.setRate(60, 30);
        const double first = pacer.nextTime(10, 10);
        QVERIFY(first > 10);
        const double late = pacer.nextTime(first, first + 0.5);
        QVERIFY(late >= first + 0.5);
        QVERIFY(late < first + 0.5 + 1 / 30.);
        const double next = pacer.nextTime(late, late);
        QVERIFY(std::abs(next - late - 1 / 30.) < 1e-6);
    }

    /** The car is where it is at this time in each picture, however many there are */
    void movesSmoothlyWithALimit_data() {
        QTest::addColumn<double>("rate");
        QTest::addColumn<double>("pictures");
        QTest::newRow("50 Hz") << 50. << 25.;
        QTest::newRow("60 Hz") << 60. << 30.;
        QTest::newRow("75 Hz") << 75. << 25.;
        QTest::newRow("144 Hz") << 144. << 28.8;
    }

    void movesSmoothlyWithALimit() {
        QFETCH(double, rate);
        QFETCH(double, pictures);
        ClockedDrive drive(rate, 30, 50);
        drive.drive(5);
        drive.ticks.clear();
        drive.steps.clear();
        drive.pictures = 0;
        drive.drive(10);
        QVERIFY(std::abs(static_cast<double>(drive.ticks.size()) - 10 * pictures) <= 2);
        /* a position that arrives doesn't make another picture between them */
        QVERIFY(drive.pictures <= static_cast<int>(drive.ticks.size()) + 10);
        const double usual = 50 / 3.6 / pictures;
        for (const double step : drive.steps)
            QVERIFY2(std::abs(step - usual) < 0.1 * usual, qPrintable(QString("%1, usually %2").arg(step).arg(usual)));
    }

    /** Somebody touches the map while he drives, and stops again */
    void changesTheLimitWhileDriving() {
        ClockedDrive drive(60, 30, 50);
        drive.drive(5);
        const double meters = 50 / 3.6;
        for (int i = 0; i < 6; i++) {
            const bool touched = i % 2 == 0;
            drive.clock.setTouched(touched);
            drive.ticks.clear();
            drive.steps.clear();
            const double begin = drive.place();
            drive.drive(2);
            QCOMPARE(drive.clock.isLimited(), !touched);
            QVERIFY(std::abs(static_cast<double>(drive.ticks.size()) - (touched ? 120 : 60)) <= 3);
            QVERIFY2(
                std::abs(drive.place() - begin - 2 * meters) < 1, qPrintable(QString::number(drive.place() - begin)));
            /* the first one is still for the time since the last picture before */
            const double longest = *std::max_element(drive.steps.begin() + 1, drive.steps.end());
            QVERIFY2(longest < 1.5 * meters / (touched ? 60 : 30), qPrintable(QString::number(longest)));
        }
        /* it can also be limited then */
        drive.clock.setTouchLimit(20);
        drive.clock.setTouched(true);
        drive.ticks.clear();
        drive.drive(2);
        QVERIFY(std::abs(static_cast<double>(drive.ticks.size()) - 40) <= 2);
    }

    /** With a limit for that, a finger doesn't make more pictures although it tells its place more often */
    void movesTheMapWithTheLimit() {
        ClockedDrive drive(60, 30, 0);
        drive.camera.updateVehicle(GeoCoord{drive.lat, drive.lng}, 0, 0);
        drive.camera.setCenter({drive.lat, drive.lng});
        drive.clock.setTouchLimit(30);
        drive.clock.setTouched(true);
        while (const std::optional<double> next = drive.clock.nextTime()) {
            drive.now = *next;
            drive.clock.tick();
        }
        const QSignalSpy spy(&drive.camera, SIGNAL(cameraChanged()));
        drive.camera.grab({600, 300});
        for (int i = 1; i <= 120; i++) {
            const double event = drive.now + 1 / 120.;
            drive.camera.moveGrabbed(QPointF(600 + i, 300));
            for (auto next = drive.clock.nextTime(); next && *next < event; next = drive.clock.nextTime()) {
                drive.now = *next;
                drive.clock.tick();
            }
            drive.now = event;
        }
        QVERIFY2(spy.count() >= 28 && spy.count() <= 32, qPrintable(QString::number(spy.count())));
        while (const std::optional<double> next = drive.clock.nextTime()) {
            drive.now = *next;
            drive.clock.tick();
        }
        /* the last one is there, too */
        const std::optional<QPointF> place = drive.camera.camera().screenToGround({720, 300});
        const QPoint grabbed = drive.camera.coordinateAt(720, 300);
        QVERIFY(place && (QPointF(grabbed) - *place).manhattanLength() < 2);
        QVERIFY(!drive.camera.animating());
    }

    /** The map doesn't follow it, and it comes into view from the place of the driver */
    void showsACarFromBehindTheCamera() {
        ClockedDrive drive(60, 0, 100);
        drive.camera.setSmallestStep(0.25);
        drive.drive(1);
        drive.camera.setFollowVehicle(false);
        drive.camera.setPitch(60);
        drive.camera.setYaw(0);
        const QPointF begin = mercator_from_geo({drive.lat, drive.lng});
        drive.camera.setCenter(geo_from_mercator(begin + QPointF(0, 2500 * mercator_scale(begin.y()))));
        drive.drive(2);
        int seen = 0, told = 0;
        const auto place = [&] { return drive.camera.camera().groundToScreen(drive.camera.vehicleCoordinate()); };
        const Listener listener(drive.camera, SIGNAL(vehicleChanged()), [&] { told += place().has_value(); });
        QVERIFY(!place());
        const QRectF screen(QPointF(0, 0), drive.camera.camera().viewport);
        const Listener pictures(
            drive.clock, SIGNAL(ticked()), [&] { seen += place() && screen.contains(*place()) ? 1 : 0; });
        drive.drive(100);
        QVERIFY2(
            seen > 200,
            qPrintable(
                QString("%1, driven %2 m, pitch %3").arg(seen).arg(drive.driven()).arg(drive.camera.currentPitch())));
        /* far away it moves by less than the step */
        QVERIFY2(told > seen / 4, qPrintable(QString("%1 of %2").arg(told).arg(seen)));
    }

    void drawsNothingForAParkedCar() {
        ClockedDrive drive(60, 0, 0);
        drive.camera.setSmallestStep(0.1);
        drive.drive(10);
        drive.pictures = 0;
        drive.ticks.clear();
        drive.drive(30);
        QCOMPARE(drive.pictures, 0);
        QCOMPARE(drive.ticks.size(), std::size_t(0));
        QVERIFY(!drive.clock.needsEveryPicture());
    }

    /** Far away, a car that moves slowly is at the same pixel for several refreshes */
    void drawsLessIfNothingCanBeSeen() {
        /* at zoom 12 a pixel has about 2.4 m, this is a quarter of a pixel per refresh of 5 Hz */
        ClockedDrive drive(60, 0, 10, 12);
        drive.drive(5);
        drive.pictures = 0;
        drive.drive(10);
        QVERIFY(drive.pictures > 550);
        QVERIFY(drive.clock.needsEveryPicture());

        drive.camera.setSmallestStep(0.25);
        drive.drive(5);
        /* the window isn't drawn for each refresh any more */
        QVERIFY(!drive.clock.needsEveryPicture());
        drive.pictures = 0;
        const double begin = drive.place(), driven = drive.driven();
        drive.drive(10);
        QVERIFY2(drive.pictures > 20 && drive.pictures < 100, qPrintable(QString::number(drive.pictures)));
        QVERIFY(std::abs(drive.place() - begin - (drive.driven() - driven)) < 1);

        /* it is there again as soon as the car is fast */
        drive.setSpeed(250);
        drive.drive(5);
        QVERIFY(drive.clock.needsEveryPicture());
    }

    /** The last picture of a movement is exact, however little is missing */
    void endsExactly() {
        ClockedDrive drive(60, 0, 0);
        drive.drive(1);
        drive.camera.setFollowVehicle(false);
        drive.camera.setSmallestStep(1);
        MapCamera told;
        const Listener listener(drive.camera, SIGNAL(cameraChanged()), [&] { told = drive.camera.camera(); });
        drive.camera.zoomIn(2);
        drive.drive(5);
        QVERIFY(!drive.camera.animating());
        QVERIFY(told == drive.camera.camera());
        QCOMPARE(told.zoom, 17.);
    }

    /** Nothing moves while something hides the map, and it is at the right place before it can be seen */
    void standsStillWhileCovered() {
        ClockedDrive drive(60, 0, 50);
        drive.drive(5);
        const QSignalSpy watched(&drive.clock, SIGNAL(watchedChanged()));
        drive.clock.setCovered(true);
        QVERIFY(!drive.clock.isWatched());
        QVERIFY(!drive.clock.needsEveryPicture() && !drive.clock.nextTime());
        drive.ticks.clear();
        drive.pictures = 0;
        drive.drive(60);
        QCOMPARE(drive.ticks.size(), std::size_t(0));
        /* others still get to know what the map shows, with each position */
        QCOMPARE(drive.pictures, 60);
        QVERIFY(std::abs(drive.place() - drive.driven()) < 30);

        /* half a second after the last position */
        drive.drive(0.5);
        std::vector<double> places;
        const Listener listener(drive.camera, SIGNAL(cameraChanged()), [&] { places.push_back(drive.place()); });
        drive.clock.setCovered(false);
        QCOMPARE(watched.count(), 2);
        QCOMPARE(places.size(), std::size_t(1));
        QVERIFY2(
            std::abs(places[0] - drive.driven()) < 2,
            qPrintable(QString("%1 of %2 m").arg(places[0]).arg(drive.driven())));
        const MapCamera first = drive.camera.camera();
        const std::optional<QPointF> vehicle = first.groundToScreen(drive.camera.vehicleCoordinate());
        QVERIFY(vehicle);

        /* and nothing jumps or glides afterwards, it only drives on */
        drive.steps.clear();
        drive.drive(0.3);
        const MapCamera next = drive.camera.camera();
        QVERIFY(std::abs(next.zoom - first.zoom) < 0.02 && std::abs(next.pitch - first.pitch) < 0.2);
        for (const double step : drive.steps) QVERIFY(step > 0 && step < 1);
    }

    /** What the user has asked for while the map was covered is done at once */
    void showsWhatWasAskedForWhileCovered() {
        ClockedDrive drive(60, 0, 0);
        drive.drive(5);
        drive.camera.showAt(QPoint(0, 0), {640, 360});
        drive.clock.setCovered(true);
        drive.camera.returnToVehicle();
        drive.camera.setPitch(45);
        QVERIFY(!drive.clock.needsEveryPicture());
        drive.clock.setCovered(false);
        QCOMPARE(drive.camera.camera().pitch, 45.);
        const std::optional<QPointF> vehicle = drive.camera.camera().groundToScreen(drive.camera.vehicleCoordinate());
        QVERIFY(vehicle && QRectF(0, 0, 1280, 720).contains(*vehicle));
        QVERIFY(!drive.camera.animating());
    }

    /** A window that is hidden or minimized shows nothing. One that was never shown is drawn into a picture. */
    void standsStillWithoutAWindow() {
        QQuickWindow window;
        QQuickItem item(window.contentItem());
        MapClock clock;
        clock.setView(&item);
        QVERIFY(clock.isWatched());
        window.setGeometry(100, 100, 200, 100);
        window.show();
        if (!QTest::qWaitForWindowExposed(&window)) QSKIP("There is no screen");
        QCoreApplication::processEvents();
        QVERIFY(clock.isWatched());
        int first = -1;
        connect(
            &window, &QQuickWindow::beforeSynchronizing, &window,
            [&] {
                if (first < 0) first = clock.isWatched();
            },
            Qt::DirectConnection);
        for (const bool minimize : {false, true}) {
            minimize ? window.showMinimized() : window.hide();
            QTRY_VERIFY(!clock.isWatched());
            /* it stays like that */
            QTest::qWait(50);
            QVERIFY(!clock.isWatched());
            first = -1;
            window.showNormal();
            window.update();
            QTRY_VERIFY(clock.isWatched());
            /* everything is at its place in the first picture already */
            QTRY_VERIFY(first >= 0);
            QCOMPARE(first, 1);
        }
    }

    /** The window is drawn for some refreshes to find out when they are, the map still only gets every second one */
    void countsTheRefreshesOfTheWindow() {
        QQuickWindow window;
        QQuickItem item(window.contentItem());
        window.setGeometry(100, 100, 200, 100);
        window.show();
        if (!QTest::qWaitForWindowExposed(&window)) QSKIP("There is no screen");
        double now = 1000;
        MapCameraController camera;
        camera.setClock([&] {
            return VehicleMotion::Time(
                std::chrono::duration_cast<VehicleMotion::Time::duration>(std::chrono::duration<double>(now)));
        });
        camera.setViewport({1280, 720});
        MapClock clock;
        clock.setScreen(60, [&] { return now; });
        clock.setLimit(30);
        clock.setView(&item);
        clock.setCamera(&camera);
        camera.updateVehicle(GeoCoord{53.23, -0.54}, 0, 50);
        QVERIFY(clock.needsEveryPicture());
        std::vector<double> ticks;
        const Listener listener(clock, SIGNAL(ticked()), [&] { ticks.push_back(now); });
        std::optional<double> due;
        for (int refresh = 1; refresh < 1200; refresh++) {
            now = 1000 + refresh / 60.;
            if (refresh % 30 == 0) camera.updateVehicle(GeoCoord{53.23 + refresh * 2.08e-6, -0.54}, 0, 50);
            if (clock.needsEveryPicture()) {
                clock.nextPicture(1 / 60.);
            }
            else if (due && *due <= now + 0.5 / 60) {
                /* the timer, it is a bit later than the refresh */
                now = *due;
                clock.tick();
            }
            else {
                continue;
            }
            due = clock.nextTime();
        }
        QVERIFY2(ticks.size() > 500, qPrintable(QString::number(ticks.size())));
        for (std::size_t i = 1; i < ticks.size(); i++) {
            const int refreshes = static_cast<int>(std::lround((ticks[i] - ticks[i - 1]) * 60));
            QVERIFY2(refreshes == 2, qPrintable(QString("%1 before the picture %2").arg(refreshes).arg(i)));
        }
    }
};

QTEST_MAIN(TestMapClock)
#include "testMapClock.moc"
