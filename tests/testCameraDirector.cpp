#include <QTest>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include "renderer3d/camera_director.h"
#include "renderer3d/map_camera.h"

namespace {

using Mode = CameraDirector::Mode;

/** Speeds in km/h, one per second */
class Trip {
   public:
    std::vector<double> speeds;

    Trip &drive(double speed, int seconds) {
        speeds.insert(speeds.end(), seconds, speed);
        return *this;
    }
    /** @param change In km/h per second */
    Trip &change(double speed, double change) {
        while (std::abs(speeds.back() - speed) > change)
            speeds.push_back(speeds.back() + std::copysign(change, speed - speeds.back()));
        speeds.push_back(speed);
        return *this;
    }
    Trip &repeat(int times) {
        const std::vector<double> once = speeds;
        for (int i = 1; i < times; i++) speeds.insert(speeds.end(), once.begin(), once.end());
        return *this;
    }
};

/** What is shown during a trip */
struct Shown {
    std::vector<double> zooms; /**< After each second */
    double fastest = 0;        /**< Change of the zoom in a frame, in levels per second */
    double jerk = 0;           /**< Change of that from one frame to the next */

    explicit Shown(const Trip &trip) {
        constexpr double frame = 1 / 60.0;
        CameraDirector director;
        director.setMode(Mode::Cruise);
        director.setAutoZoom(true);
        director.setAutoPitch(true);
        director.resetSpeed(trip.speeds.front());
        double before = *director.zoom(), change = 0;
        for (const double speed : trip.speeds) {
            director.addSpeed(speed, 1);
            for (int i = 0; i < 60; i++) {
                director.advance(frame);
                const double next = (*director.zoom() - before) / frame;
                fastest = std::max(fastest, std::abs(next));
                jerk = std::max(jerk, std::abs(next - change));
                change = next;
                before = *director.zoom();
            }
            zooms.push_back(before);
        }
    }

    /** The way that the zoom has gone, forwards and backwards */
    double way(size_t from = 0) const {
        double ret = 0;
        for (size_t i = from + 1; i < zooms.size(); i++) ret += std::abs(zooms[i] - zooms[i - 1]);
        return ret;
    }
};

double zoom_for(double speed) { return CameraDirector::viewForSpeed(speed).zoom; }

/** What the controller makes of a view: the vehicle is as far below the middle as MapCameraController shows it */
double seconds_ahead(double speed, bool tilted) {
    const CameraDirector::View view = CameraDirector::viewForSpeed(speed);
    MapCamera camera;
    camera.viewport = {1280, 720};
    camera.zoom = view.zoom;
    camera.pitch = tilted ? view.pitch : 0;
    const double lead = tilted ? 0.25 * std::min(1.0, camera.pitch / 60) : view.lead;
    const QPointF vehicle = *camera.screenToGround({640, 720 * (0.5 + lead)});
    return (camera.screenToGround({640, 0}).value().y() - vehicle.y()) / (speed / 3.6);
}

}  // namespace

class TestCameraDirector : public QObject {
    Q_OBJECT

   private slots:
    void viewDependsOnTheSpeed_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("zoom");
        QTest::addColumn<double>("pitch");
        QTest::addColumn<double>("lead");
        QTest::newRow("standing") << 0. << 17. << 45. << 0.;
        QTest::newRow("houses") << 30. << 17. << 45. << 0.;
        QTest::newRow("town") << 48. << 16.4 << 49. << 0.04;
        QTest::newRow("country road") << 75. << 15.5 << 55. << 0.1;
        QTest::newRow("motorway") << 120. << 14. << 65. << 0.2;
        QTest::newRow("faster") << 250. << 14. << 65. << 0.2;
    }
    void viewDependsOnTheSpeed() {
        QFETCH(double, speed);
        const CameraDirector::View view = CameraDirector::viewForSpeed(speed);
        QTEST(view.zoom, "zoom");
        QTEST(view.pitch, "pitch");
        QTEST(view.lead, "lead");
    }

    void curvesAreContinuous() {
        for (double speed = 0; speed < 200; speed += 0.1) {
            const CameraDirector::View a = CameraDirector::viewForSpeed(speed);
            const CameraDirector::View b = CameraDirector::viewForSpeed(speed + 0.1);
            QVERIFY(b.zoom <= a.zoom && a.zoom - b.zoom < 0.01);
            QVERIFY(b.pitch >= a.pitch && b.pitch - a.pitch < 0.1);
            QVERIFY(b.lead >= a.lead && b.lead - a.lead < 0.001);
        }
    }

    /** Not only in meters, there is also more time to see what comes */
    void moreOfTheRoadIsVisibleAtHighSpeed() {
        for (const bool tilted : {false, true}) {
            for (double speed = 50; speed < 120; speed += 5) {
                const double seconds = seconds_ahead(speed, tilted), faster = seconds_ahead(speed + 5, tilted);
                QVERIFY2(faster > seconds, qPrintable(QString("%1: %2 %3").arg(speed).arg(seconds).arg(faster)));
            }
            qInfo() << (tilted ? "tilted:" : "flat:") << seconds_ahead(50, tilted) << "s at 50 km/h,"
                    << seconds_ahead(120, tilted) << "s at 120 km/h";
        }
    }

    void mapDoesNotPump_data() {
        QTest::addColumn<Trip>("trip");
        QTest::addColumn<double>("way");
        QTest::newRow("lights in town") << Trip().drive(50, 20).change(0, 8).drive(0, 30).change(50, 6).repeat(6) << 0.;
        QTest::newRow("gentle") << Trip().drive(60, 20).change(0, 6).drive(0, 5).change(60, 4).repeat(6) << 0.;
        QTest::newRow("lights outside") << Trip().drive(80, 20).change(0, 7).drive(0, 90).change(80, 5).repeat(6) << 0.;
        QTest::newRow("a bend") << Trip().drive(90, 20).change(45, 8).drive(45, 3).change(90, 6).repeat(6) << 0.;
        QTest::newRow("queue") << Trip().drive(0, 10).change(30, 4).drive(30, 8).change(0, 6).repeat(20) << 0.;
        QTest::newRow("queue to 50") << Trip().drive(50, 8).change(0, 6).drive(0, 10).change(50, 4).repeat(20) << 0.;
        /* once back and forth, it is known afterwards */
        QTest::newRow("waves") << Trip().drive(60, 8).change(10, 6).drive(10, 15).change(60, 4).repeat(20) << 2.;
        QTest::newRow("large waves") << Trip().drive(80, 8).change(20, 6).drive(20, 10).change(80, 4).repeat(20) << 3.4;
        QTest::newRow("motorway") << Trip().drive(112, 30).change(20, 6).drive(20, 5).change(112, 4).repeat(20) << 5.5;
        /* that is forgotten later than the next one begins */
        QTest::newRow("rare waves") << Trip().drive(80, 90).change(30, 6).drive(30, 14).change(80, 4).repeat(20) << 3.4;
    }
    /** Red lights and stop-and-go traffic */
    void mapDoesNotPump() {
        QFETCH(Trip, trip);
        QFETCH(double, way);
        const double shown = Shown(trip).way();
        QVERIFY2(shown <= way + 0.05, qPrintable(QString::number(shown)));
    }

    void junctionAfterAMotorwayIsShownFromClose_data() {
        QTest::addColumn<Trip>("before");
        QTest::addColumn<double>("braking");
        QTest::addColumn<int>("standing");
        const Trip steady = Trip().drive(112, 150);
        const Trip wave = Trip().drive(112, 60).change(80, 5).drive(80, 16).change(112, 3).drive(112, 30);
        /* the slow streets on the way to the motorway don't count */
        const Trip street =
            Trip().drive(48, 20).change(20, 6).drive(20, 15).change(48, 4).repeat(4).change(112, 5).drive(112, 30);
        for (const double braking : {5., 6., 8.}) {
            const std::string name = std::to_string(int(braking)) + " km/h per second";
            QTest::addRow("%s", name.c_str()) << steady << braking << 30;
            QTest::addRow("%s, short light", name.c_str()) << steady << braking << 12;
            QTest::addRow("%s, after a wave", name.c_str()) << wave << braking << 30;
            QTest::addRow("%s, short motorway", name.c_str()) << street << braking << 30;
        }
        QTest::newRow("no light") << steady << 6. << 0;
        QTest::newRow("no light, after a wave") << wave << 6. << 0;
    }
    /** The exit of the motorway, a red light at its end, and the first street of the town */
    void junctionAfterAMotorwayIsShownFromClose() {
        QFETCH(Trip, before);
        QFETCH(double, braking);
        QFETCH(int, standing);
        Trip trip = before;
        const size_t exit = trip.speeds.size();
        if (standing)
            trip.change(0, braking).drive(0, standing).change(48, 5);
        else
            trip.change(48, braking);
        trip.drive(48, 30);
        const Shown shown(trip);
        const auto close =
            std::ranges::find_if(shown.zooms.begin() + exit, shown.zooms.end(), [](double zoom) { return zoom > 16; });
        const auto seconds = close - shown.zooms.begin() - exit;
        QVERIFY2(seconds <= 30, qPrintable(QString("close after %1 s").arg(seconds)));
        /* and it stays there */
        QVERIFY(std::all_of(close, shown.zooms.end(), [](double zoom) { return zoom > 16; }));
    }

    /** Some receivers and tracks have a position every few seconds */
    void viewDoesNotDependOnTheReceiver() {
        const auto time_until_close = [](double from, double to, double interval) {
            CameraDirector director;
            director.setMode(Mode::Cruise);
            director.setAutoZoom(true);
            director.resetSpeed(from);
            double seconds = 0;
            for (; seconds < 200 && *director.zoom() < zoom_for(to + 10); seconds += interval) {
                director.addSpeed(to, interval);
                director.advance(interval);
            }
            return seconds;
        };
        for (const double to : {50., 80.}) {
            const double expected = time_until_close(120, to, 1);
            for (const double interval : {0.1, 0.5, 2., 3., 5.}) {
                const double seconds = time_until_close(120, to, interval);
                QVERIFY2(
                    std::abs(seconds - expected) <= 1 + 1.5 * interval,
                    qPrintable(QString("%1 km/h, each %2 s: %3 s instead of %4")
                                   .arg(to)
                                   .arg(interval)
                                   .arg(seconds)
                                   .arg(expected)));
            }
        }
    }

    void noiseOfTheSpeedIsIgnored() {
        std::mt19937 random(1);
        std::normal_distribution<double> noise(0, 3);
        for (const double speed : {40., 50., 80., 100.}) {
            Trip trip;
            for (int i = 0; i < 600; i++) trip.speeds.push_back(speed + noise(random));
            const Shown shown(trip);
            QVERIFY2(shown.way(30) < 0.15, qPrintable(QString::number(shown.way(30))));
            QVERIFY(std::abs(shown.zooms.back() - zoom_for(speed)) < 0.25);
        }
    }

    void viewFollowsTheSpeed() {
        /* together with the speed when it gets faster */
        const Shown faster(Trip().drive(30, 5).change(120, 6).drive(120, 10));
        QVERIFY(faster.zooms[5] > 16.8);
        QCOMPARE_LT(faster.zooms[4 + 15 + 5], 14.2);
        QCOMPARE_LT(std::abs(faster.zooms.back() - 14), 0.05);
        QVERIFY(std::ranges::is_sorted(faster.zooms, std::greater()));

        /* after a while when it gets slower, like after a motorway */
        const Shown slower(Trip().drive(120, 20).change(50, 6).drive(50, 40));
        QCOMPARE(slower.zooms[29], 14.);
        QVERIFY(std::ranges::is_sorted(slower.zooms));
        QCOMPARE_GT(slower.zooms[20 + 12 + 15], 15.5);
        QCOMPARE_LT(std::abs(slower.zooms.back() - zoom_for(50)), 0.25);

        /* also in a town with a light at each corner */
        const Shown town(Trip().drive(30, 4).change(0, 6).drive(0, 10).change(30, 5).repeat(8));
        QCOMPARE(town.zooms.back(), 17.);
        Trip trip = Trip().drive(120, 20).change(0, 7);
        const Trip corners = Trip().drive(0, 20).change(30, 5).drive(30, 4).change(0, 6).repeat(8);
        trip.speeds.insert(trip.speeds.end(), corners.speeds.begin(), corners.speeds.end());
        QCOMPARE_GT(Shown(trip).zooms.back(), 16.5);

        /* there is nothing that could be seen as a jump, neither at the start nor with each position */
        for (const Shown &shown : {faster, slower}) {
            QCOMPARE_LT(shown.fastest, 0.4);
            QCOMPARE_LT(shown.jerk, 0.02);
        }
    }

    /** The frames don't come at the same interval on each device */
    void viewDoesNotDependOnTheFrames() {
        std::vector<double> zooms;
        for (const int frames : {4, 60, 144}) {
            CameraDirector director;
            director.setMode(Mode::Cruise);
            director.setAutoZoom(true);
            for (const double speed : {40., 50., 60., 70.}) {
                director.addSpeed(speed, 1);
                for (int i = 0; i < frames; i++) director.advance(1. / frames);
            }
            zooms.push_back(*director.zoom());
        }
        QVERIFY(zooms[0] < 17);
        QCOMPARE(zooms[1], zooms[0]);
        QCOMPARE(zooms[2], zooms[0]);
    }

    void nothingMovesWhileStanding() {
        CameraDirector director;
        director.setMode(Mode::Cruise);
        director.setAutoZoom(true);
        director.setAutoPitch(true);
        director.resetSpeed(100);
        QCOMPARE(*director.zoom(), zoom_for(100));
        QVERIFY(!director.advance(0.1));
        for (int i = 0; i < 1000; i++) {
            director.addSpeed(i % 3, 1);
            QVERIFY(!director.advance(0.1));
        }
        QCOMPARE(*director.zoom(), zoom_for(100));
        /* another place, like after a start of the program there */
        director.resetSpeed(0);
        QVERIFY(!director.advance(0.1));
        QCOMPARE(*director.zoom(), 17.);
    }

    void modesDecideWhatDependsOnTheSpeed_data() {
        QTest::addColumn<Mode>("mode");
        QTest::addColumn<bool>("autoZoom");
        QTest::addColumn<bool>("autoPitch");
        QTest::addColumn<bool>("zoom");
        QTest::addColumn<bool>("pitch");
        QTest::newRow("cruise") << Mode::Cruise << true << true << true << true;
        QTest::newRow("cruise, flat") << Mode::Cruise << true << false << true << false;
        QTest::newRow("cruise, own zoom") << Mode::Cruise << false << true << false << false;
        QTest::newRow("free") << Mode::Free << true << true << false << false;
        QTest::newRow("overview") << Mode::Overview << true << true << false << false;
    }
    void modesDecideWhatDependsOnTheSpeed() {
        QFETCH(Mode, mode);
        QFETCH(bool, autoZoom);
        QFETCH(bool, autoPitch);
        for (const Mode before : {Mode::Cruise, Mode::Free, Mode::Overview}) {
            CameraDirector director;
            QCOMPARE(director.mode(), Mode::Free);
            director.setAutoZoom(autoZoom);
            director.setAutoPitch(autoPitch);
            director.resetSpeed(30);
            director.setMode(before);
            director.setMode(mode);
            QCOMPARE(director.mode(), mode);
            QTEST(director.zoom().has_value(), "zoom");
            QTEST(director.pitch().has_value(), "pitch");
            director.addSpeed(80, 1);
            QTEST(director.advance(0.1), "zoom");
            QTEST(director.lead() > 0, "zoom");
        }
    }

    /** The speed goes on to change while the user looks at something else */
    void cruiseContinuesWithTheCurrentSpeed() {
        CameraDirector director;
        director.setAutoZoom(true);
        director.setMode(Mode::Cruise);
        director.resetSpeed(30);
        for (const Mode mode : {Mode::Free, Mode::Overview}) {
            director.setMode(mode);
            for (int i = 0; i < 60; i++) {
                director.addSpeed(mode == Mode::Free ? 110 : 50, 1);
                QVERIFY(!director.advance(1));
            }
            director.setMode(Mode::Cruise);
            QVERIFY(std::abs(*director.zoom() - zoom_for(mode == Mode::Free ? 110 : 55)) < 0.05);
            QVERIFY(!director.advance(1));
        }
        /* the same if the user has chosen the zoom */
        director.setAutoZoom(false);
        for (int i = 0; i < 60; i++) director.addSpeed(120, 1);
        director.setAutoZoom(true);
        QVERIFY(std::abs(*director.zoom() - 14) < 0.02);
    }

    void areaFitsIntoTheView() {
        const QSizeF viewport(800, 600);
        for (const QSizeF area : {QSizeF(8000, 100), {100, 8000}, {300000, 200000}}) {
            const double units = std::exp2(14 - CameraDirector::zoomForArea(area, viewport));
            const double used = std::max(area.width() / units / 800, area.height() / units / 600);
            QVERIFY(used > 0.8 && used < 0.9);
        }
        /* a single place isn't shown from closer than a street */
        QVERIFY(CameraDirector::zoomForArea({1, 1}, viewport) < 17);
    }
};

QTEST_GUILESS_MAIN(TestCameraDirector)
#include "testCameraDirector.moc"
