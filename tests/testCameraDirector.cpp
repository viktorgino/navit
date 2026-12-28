#include <QTest>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include <QLineF>

#include "renderer3d/camera_director.h"
#include "renderer3d/map_camera.h"
#include "test_parts.h"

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
                director.advance(frame, {});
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

/** A route that is made of straight lines, with a maneuver at some of its points */
struct Way {
    std::vector<QPointF> line; /**< In meters */
    std::vector<size_t> maneuvers;
    double begin = 400; /**< Announcement distance of the maneuvers */

    double distanceTo(size_t point) const {
        double ret = 0;
        for (size_t i = 1; i <= point; i++) ret += QLineF(line[i - 1], line[i]).length();
        return ret;
    }
    double length() const { return distanceTo(line.size() - 1); }

    struct Place {
        QPointF position;
        double heading;
    };
    /** The vehicle doesn't turn on the spot */
    Place at(double distance) const {
        const auto point = [this](double d) {
            size_t i = 1;
            for (; i + 1 < line.size() && d > QLineF(line[i - 1], line[i]).length(); i++)
                d -= QLineF(line[i - 1], line[i]).length();
            const QLineF part(line[i - 1], line[i]);
            return part.pointAt(d / part.length());
        };
        const QPointF direction = point(distance + 8) - point(distance - 8);
        return {point(distance), std::atan2(direction.x(), direction.y()) * 180 / M_PI};
    }
};

/** A drive along a way with 60 frames per second, the view is the one of the controller */
class Drive {
   public:
    static constexpr double frame = 1 / 60., meter = 1.6;

    CameraDirector director;
    CameraDirector::Scene scene;
    Way way;
    double distance = 0;
    double speed = 0; /**< In km/h */
    bool on_route = true;
    std::vector<double> zooms; /**< Of each frame */

    Drive(Way way, double speed, QSizeF viewport = {1920, 1080}, double covered = 130) : way(std::move(way)) {
        this->speed = speed;
        scene.viewport = viewport;
        scene.covered = covered;
        scene.meter = meter;
        director.setMode(Mode::Cruise);
        director.setAutoZoom(true);
        director.setAutoPitch(true);
        director.resetSpeed(speed);
        updateScene();
        director.advance(0, scene);
    }

    /**
     * @param pitch Of a map that isn't tilted automatically, or less than 0
     * @param heading_up The map turns with the vehicle
     */
    void setMap(double pitch, bool heading_up = true) {
        director.setAutoPitch(pitch < 0);
        scene.pitch = std::max(0., pitch);
        scene.heading_up = heading_up;
        if (!heading_up) scene.yaw = 0;
        director.resetSpeed(speed);
        director.advance(0, scene);
    }
    void updateScene() {
        const Way::Place vehicle = way.at(distance);
        scene.on_route = on_route;
        scene.heading = vehicle.heading;
        if (scene.heading_up) scene.yaw = vehicle.heading;
        scene.junctions.clear();
        for (const size_t i : way.maneuvers) {
            const double left = way.distanceTo(i) - distance;
            if (on_route && left > -100)
                scene.junctions.push_back({(way.line[i] - vehicle.position) * meter, left, way.begin});
        }
    }
    void nextFrame() {
        if (++m_frame % 60 == 0) director.addSpeed(speed, 1);
        distance += speed / 3.6 * frame;
        updateScene();
        director.advance(frame, scene);
        zooms.push_back(*director.zoom());
    }
    /** @param change In km/h per second */
    void driveTo(double end, double next_speed, double change = 6) {
        while (distance < end) {
            speed += std::clamp(next_speed - speed, -change * frame, change * frame);
            nextFrame();
        }
    }
    /** Brakes in time for a speed there */
    void brakeFor(double end, double next_speed, double change = 6) {
        while (distance < end) {
            const double braking = (speed * speed - next_speed * next_speed) / (2 * change * 3.6);
            if (speed > next_speed && end - distance <= braking) speed -= change * frame;
            nextFrame();
        }
    }
    void wait(double seconds) {
        for (double t = 0; t < seconds; t += frame) nextFrame();
    }

    MapCamera camera() const {
        MapCamera ret{
            .zoom = *director.zoom(),
            .yaw = scene.yaw,
            .pitch = director.pitch().value_or(scene.pitch),
            .viewport = scene.viewport,
            .shift = CameraDirector::shiftFor(scene.free, scene.viewport)};
        const double lead = scene.heading_up ? director.lead() : 0;
        ret.moveTo({0, 0}, CameraDirector::placeOfVehicle(ret, lead));
        return ret;
    }
    /** Whether a point of the way is in the part of the map that can be seen, and not in the fog */
    bool isVisible(size_t point) const {
        const MapCamera shown = camera();
        const QPointF place = (way.line[point] - way.at(distance).position) * meter;
        const std::optional<QPointF> p = shown.groundToScreen(place);
        const QRectF part = scene.free.isEmpty() ? QRectF(QPointF(), shown.viewport) : scene.free;
        return p && p->x() > part.left() && p->x() < part.right() && p->y() > scene.covered &&
               p->y() < shown.viewport.height() && shown.depth(place) < shown.distance() * 3.05;
    }
    /** How often the zoom goes into the other direction by more than can be overlooked */
    int turns(size_t from = 0) const {
        int ret = 0, direction = 0;
        double extreme = zooms[from];
        for (size_t i = from; i < zooms.size(); i++) {
            if ((zooms[i] - extreme) * direction > 0) extreme = zooms[i];
            if (std::abs(zooms[i] - extreme) < 0.2) continue;
            if (direction) ret++;
            direction = zooms[i] > extreme ? 1 : -1;
            extreme = zooms[i];
        }
        return ret;
    }
    /** Change of the zoom in levels per second */
    double fastest(size_t from = 0) const {
        double ret = 0;
        for (size_t i = from + 1; i < zooms.size(); i++) ret = std::max(ret, std::abs(zooms[i] - zooms[i - 1]) / frame);
        return ret;
    }

   private:
    int m_frame = 0;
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
                director.advance(interval, {});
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
                for (int i = 0; i < frames; i++) director.advance(1. / frames, {});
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
        QVERIFY(!director.advance(0.1, {}));
        for (int i = 0; i < 1000; i++) {
            director.addSpeed(i % 3, 1);
            QVERIFY(!director.advance(0.1, {}));
        }
        QCOMPARE(*director.zoom(), zoom_for(100));
        /* another place, like after a start of the program there */
        director.resetSpeed(0);
        QVERIFY(!director.advance(0.1, {}));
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
            QTEST(director.advance(0.1, {}), "zoom");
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
                QVERIFY(!director.advance(1, {}));
            }
            director.setMode(Mode::Cruise);
            QVERIFY(std::abs(*director.zoom() - zoom_for(mode == Mode::Free ? 110 : 55)) < 0.05);
            QVERIFY(!director.advance(1, {}));
        }
        /* the same if the user has chosen the zoom */
        director.setAutoZoom(false);
        for (int i = 0; i < 60; i++) director.addSpeed(120, 1);
        director.setAutoZoom(true);
        QVERIFY(std::abs(*director.zoom() - 14) < 0.02);
    }

    void maneuverIsShownFromClose_data() {
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<double>("pitch");
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("begin");
        QTest::addColumn<double>("visible");
        struct Screen {
            const char *name;
            QSizeF size;
        };
        const Screen small{"800x480", {800, 480}}, large{"1920x1080", {1920, 1080}}, narrow{"480x800", {480, 800}};
        const auto add = [](const Screen &screen, const char *map, double pitch, double speed, double begin,
                            double visible) {
            QTest::addRow("%s, %s, %.0f km/h, from %.0f m", screen.name, map, speed, begin)
                << screen.size << pitch << speed << begin << visible;
        };
        /* The view doesn't move out for it. This is what the one for the speed shows below the instructions, and at
         * least 60 m. */
        add(small, "tilted", -1, 30, 100, 60);
        add(small, "tilted", -1, 48, 200, 60);
        add(small, "tilted", -1, 80, 400, 130);
        add(small, "tilted", -1, 120, 1000, 500);
        add(small, "flat", 0, 48, 200, 60);
        add(small, "flat", 0, 120, 1000, 150);
        add(small, "by hand", 30, 80, 400, 60);
        add(narrow, "tilted", -1, 48, 200, 85);
        add(narrow, "tilted", -1, 120, 1000, 900);
        add(large, "tilted", -1, 30, 100, 65);
        add(large, "tilted", -1, 48, 200, 110);
        add(large, "tilted", -1, 80, 400, 320);
        add(large, "tilted", -1, 120, 1000, 1000);
        add(large, "tilted", -1, 120, 1500, 1000);
        add(large, "flat", 0, 48, 200, 60);
        add(large, "flat", 0, 120, 1000, 350);
        add(large, "by hand", 75, 80, 400, 400);
    }
    /** A turn at the end of a straight road */
    void maneuverIsShownFromClose() {
        QFETCH(QSizeF, viewport);
        QFETCH(double, pitch);
        QFETCH(double, speed);
        QFETCH(double, begin);
        QFETCH(double, visible);
        const double turn = begin + 500;
        const Way way{.line = {{0, 0}, {0, turn}, {1000, turn}}, .maneuvers = {1}, .begin = begin};
        Drive drive(way, speed, viewport, viewport.height() * 0.17);
        drive.setMap(pitch);
        drive.wait(8);
        const double cruise = drive.zooms.back();
        const double cruise_pitch = drive.camera().pitch;
        double before = cruise;
        const auto check = [&] {
            const double left = turn - drive.distance, zoom = drive.zooms.back();
            const auto text = QString("%1 m before it, zoom %2 after %3").arg(left).arg(zoom).arg(before).toLatin1();
            QCOMPARE(drive.director.mode(), left <= begin ? Mode::Approach : Mode::Cruise);
            /* it only comes closer, also while the driver brakes */
            QVERIFY2(zoom >= before - 0.001, text);
            QVERIFY2(left > visible || drive.isVisible(1), text);
            QVERIFY2(drive.camera().pitch <= cruise_pitch + 0.01, text);
            before = zoom;
        };
        const double braking = (speed * speed - 25 * 25) / (2 * 6 * 3.6);
        while (drive.distance < turn - 1) {
            if (speed > 25 && drive.speed > 25 && turn - drive.distance <= braking) drive.speed -= 6 * Drive::frame;
            drive.nextFrame();
            check();
            if (QTest::currentTestFailed()) return;
        }
        /* it isn't further away than without a route, and close enough to see the shape of the junction */
        QVERIFY2(before >= zoom_for(speed) - 0.1 && before > 15, qPrintable(QString::number(before)));

        /* It is shown until the vehicle is 30 m behind it. The view goes back with the speed then, and not to the one
         * from before. A small screen shows more of the way again. */
        drive.driveTo(turn + 29, 25);
        QCOMPARE(drive.director.mode(), Mode::Approach);
        QVERIFY(drive.zooms.back() >= before - 0.001);
        drive.driveTo(turn + 31, 25);
        QCOMPARE(drive.director.mode(), Mode::Cruise);
        drive.driveTo(turn + 100, 25);
        Drive slow({.line = {{0, 0}, {0, 1000}}}, 25, viewport, viewport.height() * 0.17);
        slow.setMap(pitch);
        slow.wait(1);
        QVERIFY(std::abs(drive.zooms.back() - slow.zooms.back()) < 0.05);
        drive.driveTo(turn + 900, speed);
        QVERIFY(std::abs(drive.zooms.back() - cruise) < 0.05);
        QCOMPARE_LT(drive.fastest(), 0.4);
        QCOMPARE_LE(drive.turns(), 1);
    }

    void maneuversCloseToEachOtherAreShownTogether_data() {
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<bool>("flat");
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("between");
        QTest::addColumn<double>("both");
        const auto add = [](QSizeF viewport, bool flat, double speed, double between, double both) {
            QTest::addRow("%.0f, %s, %.0f km/h, %.0f m", viewport.width(), flat ? "flat" : "tilted", speed, between)
                << viewport << flat << speed << between << both;
        };
        const QSizeF small(800, 480), large(1920, 1080);
        for (const double speed : {48., 80.}) {
            for (const double between : {60., 100., 140.}) {
                /* On the small screen, they are too far apart for a view that is only a level further away. The second
                 * one is seen when the first one is reached. */
                add(small, false, speed, between, between > 60 && speed < 50 ? 2 : 70);
                add(small, true, speed, between, 70);
                add(large, false, speed, between, speed < 50 ? 100 : 300);
                add(large, true, speed, between, 70);
            }
        }
    }
    void maneuversCloseToEachOtherAreShownTogether() {
        QFETCH(QSizeF, viewport);
        QFETCH(bool, flat);
        QFETCH(double, speed);
        QFETCH(double, between);
        QFETCH(double, both);
        const Way way{
            .line = {{0, 0}, {0, 1000}, {between, 1000}, {between, 2500}},
            .maneuvers = {1, 2},
            .begin = speed < 50 ? 200. : 400.};
        Drive drive(way, speed, viewport, viewport.height() * 0.17);
        drive.setMap(flat ? 0 : -1);
        double shown = 0;
        for (const int point : {1, 2}) {
            while (drive.distance < way.distanceTo(point) - 1) {
                const double left = way.distanceTo(point) - drive.distance;
                if (drive.speed > 25 && left < (drive.speed * drive.speed - 25 * 25) / (2 * 6 * 3.6))
                    drive.speed -= 6 * Drive::frame;
                /* the approach only comes closer */
                if (point == 1 && left > way.begin) shown = drive.camera().zoom;
                drive.nextFrame();
                const QByteArray text = QString("%1 m before maneuver %2, zoom %3")
                                            .arg(left)
                                            .arg(point)
                                            .arg(drive.camera().zoom)
                                            .toLatin1();
                QVERIFY2(point == 2 || left > way.begin || drive.camera().zoom >= shown - 0.05, text);
                QVERIFY2(point == 2 || left > both || drive.isVisible(1), text);
                QVERIFY2((point == 1 && left > both) || drive.isVisible(2), text);
            }
        }
        drive.driveTo(2300, speed);
        QCOMPARE_LE(drive.turns(), 2);
        QCOMPARE_LT(drive.fastest(), 0.4);
    }

    /** They aren't close enough to be shown together. The view may move, but the second one isn't seen late. */
    void maneuversFurtherApart() {
        const Way way{.line = {{0, 0}, {0, 1000}, {160, 1000}, {160, 2500}}, .maneuvers = {1, 2}};
        Drive drive(way, 80);
        drive.brakeFor(1000, 30);
        while (drive.distance < way.distanceTo(2)) {
            drive.nextFrame();
            QVERIFY(way.distanceTo(2) - drive.distance > 80 || drive.isVisible(2));
        }
        drive.driveTo(2300, 80);
        QCOMPARE_LE(drive.turns(), 3);
        QCOMPARE_LT(drive.fastest(), 0.4);
    }

    void viewIsCalmBetweenManeuvers_data() {
        QTest::addColumn<double>("block");
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<bool>("flat");
        QTest::addColumn<bool>("headingUp");
        for (const double block : {80., 120., 200., 250., 300.}) {
            for (const QSizeF viewport : {QSizeF(1920, 1080), QSizeF(800, 480)}) {
                const auto add = [&](const char *map, bool flat, bool headingUp) {
                    QTest::addRow("%.0f m, %.0f, %s", block, viewport.width(), map)
                        << block << viewport << flat << headingUp;
                };
                add("tilted", false, true);
                add("flat", true, true);
                add("north is up", false, false);
                add("flat, north is up", true, false);
            }
        }
    }
    /** A city with a turn at each corner, to the left and to the right */
    void viewIsCalmBetweenManeuvers() {
        QFETCH(double, block);
        QFETCH(QSizeF, viewport);
        QFETCH(bool, flat);
        QFETCH(bool, headingUp);
        Way way{.line = {{0, 0}}, .begin = 200};
        for (int i = 1; i <= 20; i++) {
            way.line.push_back(way.line.back() + (i % 2 ? QPointF(0, block) : QPointF(block, 0)));
            way.maneuvers.push_back(i);
        }
        Drive drive(way, 48, viewport, viewport.height() * 0.17);
        drive.setMap(flat ? 0 : -1, headingUp);
        for (int i = 1; i <= 20; i++) {
            const double corner = way.distanceTo(i);
            drive.driveTo(corner - std::min(60., block / 2), 48);
            drive.brakeFor(corner, 20, 8);
        }
        const auto [least, most] = std::ranges::minmax(drive.zooms);
        QVERIFY2(
            drive.turns() == 0, qPrintable(QString("%1 between %2 and %3").arg(drive.turns()).arg(least).arg(most)));
        QCOMPARE_LT(drive.fastest(), 0.4);
    }

    /** A bend, a street that comes back beside itself, and a map that doesn't turn with the vehicle */
    void maneuverBehindABend_data() {
        QTest::addColumn<Way>("way");
        QTest::addColumn<bool>("headingUp");
        const Way bend{.line = {{0, 0}, {0, 800}, {150, 950}, {250, 950}, {250, 2500}}, .maneuvers = {3}};
        const Way hairpin{
            .line = {{0, 0}, {0, 800}, {10, 815}, {30, 815}, {40, 800}, {40, 700}, {1500, 700}}, .maneuvers = {5}};
        const Way south{.line = {{0, 0}, {0, -900}, {1500, -900}}, .maneuvers = {1}};
        QTest::newRow("bend") << bend << true;
        QTest::newRow("bend, north is up") << bend << false;
        QTest::newRow("hairpin") << hairpin << true;
        QTest::newRow("hairpin, north is up") << hairpin << false;
        QTest::newRow("to the south, north is up") << south << false;
    }
    void maneuverBehindABend() {
        QFETCH(Way, way);
        QFETCH(bool, headingUp);
        for (const QSizeF viewport : {QSizeF(1920, 1080), QSizeF(800, 480)}) {
            Drive drive(way, 60, viewport, viewport.height() * 0.17);
            drive.setMap(-1, headingUp);
            const size_t maneuver = way.maneuvers.front();
            const double end = way.distanceTo(maneuver);
            drive.driveTo(end - 400, 60);
            double visible = 0;
            while (drive.distance < end) {
                drive.speed = std::max(25., drive.speed - (end - drive.distance < 60 ? 6 * Drive::frame : 0));
                drive.nextFrame();
                if (!drive.isVisible(maneuver)) visible = end - drive.distance;
            }
            qInfo() << viewport << "visible from" << visible << "m on, the zoom has turned" << drive.turns() << "times";
            if (headingUp) QCOMPARE_LT(visible, viewport.width() > 1000 ? 210 : 80);
            QCOMPARE_LE(drive.turns(), headingUp ? 0 : 1);
            QCOMPARE_LT(drive.fastest(), 0.4);
        }
    }

    void viewDoesNotDependOnTheDirection_data() {
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<double>("pitch");
        for (const QSizeF viewport : {QSizeF(1920, 1080), QSizeF(1280, 720), QSizeF(800, 480)}) {
            for (const double pitch : {-1., 0., 30., 75.})
                QTest::addRow("%.0f, pitch %.0f", viewport.width(), pitch) << viewport << pitch;
        }
    }
    /** The map doesn't turn with the vehicle. There is less space below it than above it. */
    void viewDoesNotDependOnTheDirection() {
        QFETCH(QSizeF, viewport);
        QFETCH(double, pitch);
        /* round a block without anything to do */
        const Way block{.line = {{0, 0}, {0, 400}, {400, 400}, {400, 0}, {0, 0}, {-400, 0}}};
        const auto start = [&](const Way &way) {
            Drive drive(way, 48, viewport, viewport.height() * 0.17);
            drive.setMap(pitch, false);
            return drive;
        };
        Drive round = start(block);
        round.driveTo(1900, 48);
        const auto [least, most] = std::ranges::minmax(round.zooms);
        QVERIFY2(most - least < 0.05, qPrintable(QString("%1 to %2").arg(least).arg(most)));

        /* a turn in each direction, it is never seen from further away than without a route */
        for (const QPointF direction : {QPointF(0, 1), {1, 0}, {0, -1}, {-1, 0}, {0.6, -0.8}}) {
            const QPointF turn = direction * 700, end = turn + QPointF(-direction.y(), direction.x()) * 500;
            Drive drive = start({.line = {{0, 0}, turn, end}, .maneuvers = {1}, .begin = 200});
            drive.brakeFor(699, 20);
            const QByteArray text =
                QString("to %1, %2: zoom %3").arg(direction.x()).arg(direction.y()).arg(drive.zooms.back()).toLatin1();
            /* the way there from a view that shows 60 m on a small flat map takes a bit longer than the last seconds */
            const double late = viewport.width() < 1000 && pitch == 0 ? 0.4 : 0.1;
            QVERIFY2(drive.zooms.back() >= zoom_for(48) - late, text);
            QVERIFY2(drive.zooms.back() >= drive.zooms.front(), text);
            QCOMPARE(drive.turns(), 0);
            QCOMPARE_LT(drive.fastest(), 0.4);
        }
    }

    /** It is close when the driver has to look for the exit, and not when he is already inside */
    void roundaboutOnAFastRoadIsShownInTime() {
        const Way way{.line = {{0, 0}, {0, 2000}, {20, 2020}, {0, 2040}, {0, 4000}}, .maneuvers = {1}};
        Drive drive(way, 80);
        const auto left = [&] { return 2000 - drive.distance; };
        while (left() > 0) {
            if (left() < (drive.speed * drive.speed - 25 * 25) / (2 * 6 * 3.6)) drive.speed -= 6 * Drive::frame;
            drive.nextFrame();
            const QByteArray text = QString("%1 m before it, zoom %2").arg(left()).arg(drive.zooms.back()).toLatin1();
            QVERIFY2(left() > 300 || drive.isVisible(1), text);
            /* 5 s before it */
            QVERIFY2(left() > 50 || drive.zooms.back() > 16.3, text);
        }
        QCOMPARE_GT(drive.zooms.back(), 16.9);
    }

    /** The vehicle leaves a motorway, and the driver has to turn at the end of the exit */
    void junctionAtTheEndOfAnExitIsShownInTime() {
        for (const double ramp : {200., 350., 600.}) {
            for (const bool light : {false, true}) {
                const Way way{
                    .line = {{0, 0}, {0, 3000}, {ramp * 0.2, 3000 + ramp * 0.98}, {2000, 3000 + ramp * 0.98}},
                    .maneuvers = {1, 2},
                    .begin = 1000};
                Drive drive(way, 112);
                const double junction = way.distanceTo(2);
                drive.driveTo(2900, 112);
                QVERIFY(drive.zooms.back() > 15.5);
                drive.brakeFor(junction, light ? 1 : 25);
                if (light) {
                    drive.speed = 0;
                    drive.wait(30);
                }
                QVERIFY(drive.isVisible(1) || drive.distance > 3000);
                QVERIFY2(drive.zooms.back() > 16.9, qPrintable(QString::number(drive.zooms.back())));
                /* and it goes on like in a town, not with the view for the motorway */
                const size_t end = drive.zooms.size();
                drive.driveTo(junction + 500, 48);
                QVERIFY(*std::min_element(drive.zooms.begin() + end, drive.zooms.end()) > zoom_for(50));
                QCOMPARE_LE(drive.turns(), 3);
                QCOMPARE_LT(drive.fastest(), 0.4);
            }
        }
    }

    /** What happens while a new route is calculated, and with it */
    void otherRouteDoesNotJump() {
        const Way way{.line = {{0, 0}, {0, 1000}, {1500, 1000}}, .maneuvers = {1}};
        /* the same maneuver after some seconds without a route */
        for (const double seconds : {0.5, 3.}) {
            Drive drive(way, 60);
            drive.driveTo(850, 60);
            QCOMPARE(drive.director.mode(), Mode::Approach);
            const double zoom = drive.zooms.back();
            drive.on_route = false;
            drive.wait(seconds);
            QCOMPARE(drive.director.mode(), Mode::Approach);
            QVERIFY(drive.zooms.back() >= zoom && drive.zooms.back() - zoom < 0.3);
            drive.on_route = true;
            drive.driveTo(1029, 60);
            QCOMPARE(drive.turns(), 0);
            QCOMPARE_LT(drive.fastest(), 0.4);
        }
        /* it was missed, and there is no maneuver on the next route */
        Drive missed(way, 80);
        missed.driveTo(990, 80);
        missed.on_route = false;
        missed.wait(3);
        missed.on_route = true;
        missed.way = {.line = {{0, 0}, {0, 5000}}};
        missed.driveTo(1700, 80);
        QCOMPARE(missed.director.mode(), Mode::Cruise);
        QVERIFY(std::abs(missed.zooms.back() - zoom_for(80)) < 0.05);
        QCOMPARE(missed.turns(), 1);
        QCOMPARE_LT(missed.fastest(), 0.4);
        /* the next route has another maneuver soon, the view waits for it like after a maneuver */
        for (const double next : {150., 250.}) {
            for (const QSizeF viewport : {QSizeF(1920, 1080), QSizeF(800, 480)}) {
                Drive again({.line = {{0, 0}, {0, 1000}, {1500, 1000}}, .maneuvers = {1}, .begin = 200}, 48, viewport);
                again.brakeFor(995, 25);
                again.on_route = false;
                again.driveTo(1040, 48);
                const double zoom = again.zooms.back();
                again.on_route = true;
                again.way = {.line = {{0, 0}, {0, 1040 + next}, {500, 1040 + next}}, .maneuvers = {1}, .begin = 200};
                double furthest = 20;
                while (again.distance < 1040 + next) {
                    again.nextFrame();
                    furthest = std::min(furthest, again.zooms.back());
                }
                QCOMPARE(again.director.mode(), Mode::Approach);
                QVERIFY2(furthest > zoom - 0.2, qPrintable(QString("%1 after %2").arg(furthest).arg(zoom)));
                QCOMPARE(again.turns(), 0);
            }
        }
        /* the navigation has ended, also while the vehicle stands */
        Drive ended(way, 60);
        ended.driveTo(970, 60);
        ended.speed = 0;
        ended.on_route = false;
        ended.wait(4);
        QCOMPARE(ended.director.mode(), Mode::Approach);
        ended.wait(2);
        QCOMPARE(ended.director.mode(), Mode::Cruise);
        ended.wait(10);
        QVERIFY(!ended.director.advance(Drive::frame, ended.scene));
        /* a route begins, and the first maneuver is already close */
        Drive begins(way, 80);
        begins.on_route = false;
        begins.driveTo(800, 80);
        begins.on_route = true;
        begins.driveTo(1000, 80);
        QCOMPARE(begins.turns(), 0);
        QCOMPARE_LT(begins.fastest(), 0.4);
    }

    void approachRespectsTheUser() {
        const Way way{.line = {{0, 0}, {0, 1000}, {1500, 1000}}, .maneuvers = {1}};
        Drive drive(way, 80);
        CameraDirector &director = drive.director;
        drive.driveTo(900, 80);
        drive.speed = 0;
        drive.wait(15);
        QCOMPARE(director.mode(), Mode::Approach);
        QVERIFY(director.followsVehicle());
        const double zoom = *director.zoom();
        QVERIFY(zoom > zoom_for(80) + 0.5);
        /* following the vehicle isn't something new */
        director.setMode(Mode::Cruise);
        QCOMPARE(director.mode(), Mode::Approach);
        QCOMPARE(*director.zoom(), zoom);

        /* the zoom of the user */
        director.setAutoZoom(false);
        QCOMPARE(director.mode(), Mode::Cruise);
        QVERIFY(!director.advance(1, drive.scene));
        QVERIFY(!director.zoom() && !director.pitch());
        QCOMPARE(director.mode(), Mode::Cruise);
        /* the maneuver is shown at once afterwards */
        director.setAutoZoom(true);
        director.advance(0, drive.scene);
        QCOMPARE(director.mode(), Mode::Approach);
        QVERIFY(std::abs(*director.zoom() - zoom) < 0.1);

        /* zooming by hand is only for a while, the vehicle stays at its place and A is still chosen */
        const double lead = director.lead();
        QVERIFY(lead > 0);
        director.pauseZoom();
        QCOMPARE(director.mode(), Mode::Cruise);
        QVERIFY(director.zoomPaused() && director.autoZoom() && director.followsVehicle());
        QVERIFY(!director.advance(1, drive.scene));
        QVERIFY(!director.zoom() && !director.pitch());
        QCOMPARE(director.lead(), lead);
        director.resumeZoom();
        QVERIFY(!director.zoomPaused());
        director.advance(0, drive.scene);
        QCOMPARE(director.mode(), Mode::Approach);
        QVERIFY(std::abs(*director.zoom() - zoom) < 0.1);
        /* nothing can be paused if M is chosen, also during a pause */
        director.pauseZoom();
        director.setAutoZoom(false);
        QVERIFY(!director.zoomPaused() && !director.autoZoom());
        director.pauseZoom();
        QVERIFY(!director.zoomPaused());
        director.resumeZoom();
        QVERIFY(!director.autoZoom());
        director.setAutoZoom(true);
        director.advance(0, drive.scene);

        /* the map was moved */
        for (const Mode mode : {Mode::Free, Mode::Overview}) {
            director.setMode(mode);
            QVERIFY(!director.advance(1, drive.scene));
            QCOMPARE(director.mode(), mode);
            QVERIFY(!director.followsVehicle() && !director.zoom());
            director.setMode(Mode::Cruise);
            director.advance(0, drive.scene);
            QCOMPARE(director.mode(), Mode::Approach);
            QVERIFY(std::abs(*director.zoom() - zoom) < 0.1);
        }
        /* a pitch that was set by hand */
        director.setAutoPitch(false);
        director.advance(0, drive.scene);
        QVERIFY(director.zoom() && !director.pitch());
    }

    /** At a red light before a junction, nothing has to be drawn */
    void nothingMovesBeforeAJunction() {
        Drive drive({.line = {{0, 0}, {0, 1000}, {1500, 1000}}, .maneuvers = {1}}, 80);
        drive.brakeFor(980, 1);
        drive.speed = 0;
        drive.wait(15);
        QCOMPARE(drive.director.mode(), Mode::Approach);
        for (int i = 0; i < 600; i++) {
            if (i % 60 == 0) drive.director.addSpeed(0, 1);
            QVERIFY(!drive.director.advance(Drive::frame, drive.scene));
        }
    }

    void approachDoesNotDependOnTheFrames() {
        std::vector<double> zooms;
        for (const int frames : {10, 60, 144}) {
            CameraDirector director;
            director.setMode(Mode::Cruise);
            director.setAutoZoom(true);
            director.setAutoPitch(true);
            director.resetSpeed(80);
            CameraDirector::Scene scene{.on_route = true, .meter = 1.6, .viewport = {1280, 720}};
            for (int i = 0; i <= 15 * frames; i++) {
                const double left = 420 - 20. * i / frames;
                scene.junctions = {{{0, left * 1.6}, left, 400}};
                director.advance(1. / frames, scene);
                if (i % frames == 0) director.addSpeed(72, 1);
            }
            zooms.push_back(*director.zoom());
        }
        QVERIFY2(zooms[0] > 15.8, qPrintable(QString::number(zooms[0])));
        QVERIFY(std::abs(zooms[1] - zooms[0]) < 0.05 && std::abs(zooms[2] - zooms[1]) < 0.02);
    }

    void vehicleIsInTheMiddleOfTheFreePart_data() {
        QTest::addColumn<QRectF>("free");
        QTest::addColumn<double>("shift");
        QTest::newRow("nothing is covered") << QRectF() << 0.;
        QTest::newRow("all of it") << QRectF(0, 0, 800, 480) << 0.;
        QTest::newRow("search") << QRectF(400, 0, 400, 480) << 0.25;
        QTest::newRow("menu") << QRectF(0, 0, 400, 480) << -0.25;
        QTest::newRow("beside a notch") << QRectF(420, 0, 340, 480) << 0.2375;
        QTest::newRow("covered from both sides") << QRectF(300, 0, 300, 480) << 0.0625;
        QTest::newRow("the height doesn't matter") << QRectF(400, 100, 400, 50) << 0.25;
        QTest::newRow("larger than the window") << QRectF(400, 0, 900, 480) << 0.25;
        QTest::newRow("just enough") << QRectF(0, 0, 250, 480) << -0.34375;
        QTest::newRow("hardly anything") << QRectF(0, 0, 230, 480) << 0.;
        QTest::newRow("a drawer on a high screen") << QRectF(720, 0, 80, 480) << 0.;
        QTest::newRow("nothing is left") << QRectF(800, 0, 0, 480) << 0.;
        QTest::newRow("of a larger window") << QRectF(900, 0, 900, 480) << 0.;
    }
    void vehicleIsInTheMiddleOfTheFreePart() {
        QFETCH(QRectF, free);
        QTEST(CameraDirector::shiftFor(free, {800, 480}), "shift");
    }

    void maneuversAreShownBesideADrawer_data() {
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("between");
        QTest::addColumn<bool>("both");
        for (const QSizeF viewport : {QSizeF(800, 480), {1024, 600}, {1920, 1080}}) {
            for (const auto &[speed, between] : {std::pair(48., 60.), {48., 100.}, {80., 60.}, {80., 1000.}}) {
                /* the view only moves out by a level for them, that isn't always enough on a small screen */
                const bool both = between == 60 || (between == 100 && viewport.width() > 1900);
                QTest::addRow("%.0f, %.0f km/h, %.0f m", viewport.width(), speed, between)
                    << viewport << speed << between << both;
            }
        }
    }
    /** The second one is beside the vehicle when the first one is reached. It doesn't matter which side is covered, or
     * to which side the turn goes. */
    void maneuversAreShownBesideADrawer() {
        QFETCH(QSizeF, viewport);
        QFETCH(double, speed);
        QFETCH(double, between);
        QFETCH(bool, both);
        const double half = viewport.width() / 2, height = viewport.height();
        std::vector<double> first;
        for (const QRectF &free : {QRectF(half, 0, half, height), {0, 0, half, height}}) {
            for (const double side : {-1., 1.}) {
                const Way way{
                    .line = {{0, 0}, {0, 1000}, {side * between, 1000}, {side * between, 2500}},
                    .maneuvers = {1, 2},
                    .begin = speed < 50 ? 200. : 400.};
                Drive drive(way, speed, viewport, height * 0.17);
                drive.scene.free = free;
                drive.setMap(-1);
                for (const int point : {1, 2}) {
                    while (drive.distance < way.distanceTo(point) - 1) {
                        const double left = way.distanceTo(point) - drive.distance;
                        if (drive.speed > 25 && left < (drive.speed * drive.speed - 25 * 25) / (2 * 6 * 3.6))
                            drive.speed -= 6 * Drive::frame;
                        drive.nextFrame();
                        const QByteArray text = QString("%1 m before maneuver %2").arg(left).arg(point).toLatin1();
                        QVERIFY2(left > 55 || drive.isVisible(point), text);
                        QVERIFY2(!both || point == 2 || left > 2 || drive.isVisible(2), text);
                    }
                }
                QCOMPARE_LT(drive.fastest(), 0.4);
                if (first.empty()) first = drive.zooms;
                QCOMPARE(drive.zooms.size(), first.size());
                for (size_t i = 0; i < first.size(); i++) QVERIFY(std::abs(drive.zooms[i] - first[i]) < 0.01);
            }
        }
    }

    /** The view for the speed is the same, it is only further away for junctions that don't fit into it any more */
    void drawerOnlyMattersForAJunction() {
        const Way way{.line = {{0, 0}, {0, 1000}, {60, 1000}, {60, 2500}}, .maneuvers = {1, 2}, .begin = 200};
        const auto zoom_at = [&](double distance, const QRectF &free) {
            Drive drive(way, 48, {1024, 600}, 100);
            drive.scene.free = free;
            drive.driveTo(distance, 48);
            return drive.zooms.back();
        };
        const QRectF beside(512, 0, 512, 600);
        QCOMPARE(zoom_at(500, beside), zoom_at(500, {}));
        const double usual = zoom_at(990, {}), further = zoom_at(990, beside);
        QVERIFY2(further < usual - 0.2 && further > usual - 1.2, qPrintable(QString("%1 %2").arg(usual).arg(further)));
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

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    TestCameraDirector test;
    return run_test_part(test);
}

#include "testCameraDirector.moc"
