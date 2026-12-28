#include <QFile>
#include <QMutex>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWaitCondition>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/route_follower.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "core/way_ahead.h"
#include "map_fixture.h"
#include "road_map.h"
#include "tracking_ways.h"

namespace {

/** A place in meters to the east and the north of 48 N 11 E, which is easier to read than coordinates */
struct Place {
    double east, north;
};

Point2i on_map(Place place) {
    const Point2i origin = *from_geo(projection_mg, {48, 11});
    static const double unit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000;
    return {
        origin.x + static_cast<int>(std::lround(place.east / unit)),
        origin.y + static_cast<int>(std::lround(place.north / unit))};
}

/** A road that isn't read by the calculation of a route until the test allows it, like on a slow computer */
class SlowMap : public RoadMap {
   public:
    using RoadMap::RoadMap;

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        QMutexLocker lock(&m_mutex);
        while (m_stopped) m_changed.wait(&m_mutex);
        return RoadMap::read(selection);
    }
    void setStopped(bool stopped) {
        QMutexLocker lock(&m_mutex);
        m_stopped = stopped;
        m_changed.wakeAll();
    }

   private:
    mutable QMutex m_mutex;
    mutable QWaitCondition m_changed;
    bool m_stopped = false;
};

}  // namespace

/** When a vehicle has left its route, and what happens until then. One position is one second. */
class TestRouteFollowing : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;
    int m_maps = 0;

    const VehicleProfile *car() const {
        const auto found = std::ranges::find(m_profiles, "car", &VehicleProfile::name);
        return found == m_profiles.end() ? nullptr : &*found;
    }

    /** Something to drive with, all calculations are done at once */
    struct Car {
        Router router;
        Tracking tracking{tracking_way()};
        int routes = 0; /**< Number of routes that were calculated since the start */
        qint64 seconds = 1'700'000'000;
        std::mt19937 random{1};
        Place error{0, 0};

        Car(const MapCollection &maps, const VehicleProfile *profile) {
            router.setMaps(maps);
            router.setProfile(profile);
            tracking.setMaps(maps);
            tracking.setProfile(profile);
            tracking.setRouter(&router);
            QObject::connect(&router, &Router::routeChanged, &router, [this] { ++routes; });
        }
        void start(Point2i from, double heading, Point2i to) {
            tracking.update({.coord = to_geo(projection_mg, from), .speed = 30, .direction = heading, .valid = true});
            router.setPositionFromTracking(tracking.current(), false);
            router.setDestination({to, projection_mg, {}}, false);
            routes = 0;
        }
        /** @param noise Standard deviation in meters. The errors of a receiver change slowly. */
        void driveTo(Point2i position, double heading, double speed, double noise = 0) {
            std::normal_distribution<double> normal;
            error.east = 0.8 * error.east + 0.6 * noise * normal(random);
            error.north = 0.8 * error.north + 0.6 * noise * normal(random);
            const Point2i origin = on_map({0, 0}), offset = on_map(error);
            position.x += offset.x - origin.x;
            position.y += offset.y - origin.y;
            tracking.update(
                {.coord = to_geo(projection_mg, position),
                 .speed = speed * 3.6,
                 .direction = std::fmod(heading + (noise > 0 ? 4 * normal(random) : 0) + 360, 360),
                 .valid = true,
                 .timestampSecs = ++seconds,
                 .accuracy = 1.5 * noise});
            router.setPositionFromTracking(tracking.current(), false);
        }
        void drive(Place place, double heading, double speed = 10, double noise = 0) {
            driveTo(on_map(place), heading, speed, noise);
        }
        RouteProgress progress() const { return router.state().progress; }
        /** What the view of the map gets to know */
        WayAhead wayAhead() const {
            const TrackingUpdate &position = tracking.current();
            const RouteState state = router.state();
            return find_way_ahead(
                position.snappedMapCoord, position.direction, position.speed, &state, &position,
                tracking.currentStreetCoords());
        }
    };

    struct Street {
        QByteArray name;
        std::vector<Place> line;
        int flags = AF_ALL;
    };

    MapCollection openMap(const std::vector<Street> &streets) {
        const QString path = m_dir.filePath(QString("map%1.txt").arg(m_maps++));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        for (const Street &street : streets) {
            file.write(
                "type=street_3_city street_name=\"" + street.name + "\" flags=" + QByteArray::number(street.flags) +
                '\n');
            for (const Place &place : street.line) {
                const GeoCoord c = to_geo(projection_mg, on_map(place));
                file.write(QByteArray::number(c.lng, 'f', 7) + ' ' + QByteArray::number(c.lat, 'f', 7) + '\n');
            }
        }
        file.close();
        return MapCollection({MapFixture::open("textfile", path)});
    }

    /** The route goes 1 km to the north and turns right there. Another street is beside the first one. */
    MapCollection openTown(double parallelAt = 20) {
        return openMap(
            {{"Main Road", {{0, 0}, {0, 1000}}},
             {"Main Road", {{0, 1000}, {0, 2000}}},
             {"East Road", {{0, 1000}, {1000, 1000}}},
             {"Side Road", {{parallelAt, 100}, {parallelAt, 900}}},
             {"Link", {{0, 50}, {parallelAt, 100}}}});
    }

   private slots:
    void initTestCase_data() { add_tracking_ways(); }

    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());
        NavitVehicleProfilesConfig config;
        QVERIFY(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, nullptr));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(car());
    }

    /** Through a town with crossings every 60 m, streets of any angle, and noise that sometimes leads to the next one
     */
    void drivesTheWholeWayWithoutAnotherRoute() {
        std::mt19937 random(5);
        std::uniform_int_distribution<int> shift(-15, 15);
        constexpr int size = 20;
        std::vector<std::vector<Place>> nodes(size);
        for (int x = 0; x < size; x++) {
            for (int y = 0; y < size; y++) nodes[x].push_back({x * 60.0 + shift(random), y * 60.0 + shift(random)});
        }
        std::vector<Street> streets;
        for (int x = 0; x < size; x++) {
            for (int y = 0; y < size; y++) {
                if (x + 1 < size) streets.push_back({"W" + QByteArray::number(y), {nodes[x][y], nodes[x + 1][y]}});
                if (y + 1 < size) streets.push_back({"N" + QByteArray::number(x), {nodes[x][y], nodes[x][y + 1]}});
            }
        }
        const MapCollection maps = openMap(streets);

        std::uniform_int_distribution<int> any(0, size - 1);
        int fixes = 0, beside = 0, again = 0;
        for (int drive = 0; drive < 40; drive++) {
            Car car(maps, this->car());
            car.random.seed(static_cast<unsigned>(drive));
            const Place from = nodes[any(random)][any(random)], to = nodes[any(random)][any(random)];
            car.start(on_map(from), 0, on_map(to));
            const std::shared_ptr<const RouteResult> route = car.router.result();
            for (const PointList &line : route->geometryAhead(route->start())) {
                double rest = 0;
                for (std::size_t i = 1; i < line.size(); i++) {
                    const double length = map_distance(projection_mg, line[i - 1], line[i]);
                    for (; rest < length; rest += 12) {
                        const Point2i p{
                            line[i - 1].x + static_cast<int>((line[i].x - line[i - 1].x) * rest / length),
                            line[i - 1].y + static_cast<int>((line[i].y - line[i - 1].y) * rest / length)};
                        car.driveTo(p, bearing(line[i - 1], line[i]), 12, 8);
                        fixes++;
                        beside += !car.progress().onRoute;
                    }
                    rest -= length;
                }
            }
            if (car.routes)
                again++;
            else
                QCOMPARE(car.router.result(), route);
            QCOMPARE_LT(car.progress().remainingDistance, 60);
        }
        /* A receiver that is wrong by half a block for several seconds can't be told from a wrong turn. Of 400 drives
         * it is one with each way to find the street, but not the same one: with the history it is among these. */
        QCOMPARE_LE(again, tracking_way().useHistory ? 1 : 0);
        /* otherwise this proves nothing */
        QCOMPARE_GT(fixes, 1000);
        QCOMPARE_GT(beside, 0);
    }

    /** The vehicle that is shown is moved along it until there is another position */
    void knowsTheWayAhead() {
        const MapCollection maps = openTown();
        Car car(maps, this->car());
        const auto is_near = [](Point2i p, Place place) { return map_distance(projection_mg, p, on_map(place)) < 2; };
        /* without a route only the street is known, in the direction of the vehicle */
        car.drive({0, 800}, 0);
        WayAhead way = car.wayAhead();
        QVERIFY(!way.progress);
        QCOMPARE(way.line.size(), 1);
        QVERIFY(is_near(way.line[0], {0, 1000}));
        car.drive({0, 790}, 180);
        way = car.wayAhead();
        QCOMPARE(way.line.size(), 1);
        /* not all of the street */
        QVERIFY(is_near(way.line[0], {0, 490}));

        car.start(on_map({0, 10}), 0, on_map({950, 1000}));
        for (int north = 25; north < 900; north += 10) {
            car.drive({0, double(north)}, 0);
            way = car.wayAhead();
            QCOMPARE(way.progress, car.progress());
            QCOMPARE(way.line.size(), north < 700 ? 1 : 2);
            QVERIFY(is_near(way.line[0], {0, std::min(1000.0, north + 300.0)}));
        }
        car.drive({0, 900}, 0);
        way = car.wayAhead();
        QCOMPARE(way.line.size(), 2);
        QVERIFY(is_near(way.line[1], {200, 1000}));
        /* the position on the route doesn't go back, but the way begins at the one of the vehicle */
        car.drive({0, 885}, 0);
        way = car.wayAhead();
        QVERIFY(way.progress);
        QCOMPARE(way.line.size(), 3);
        QCOMPARE(way.line[0], way.progress->position);
        QVERIFY(is_near(way.line[0], {0, 900}) && is_near(way.line[2], {185, 1000}));
        QVERIFY(std::abs(way.lead - 15) < 1);
        /* turning around, the route stays where it is until that is sure */
        car.drive({0, 880}, 180);
        way = car.wayAhead();
        QVERIFY(!way.progress);
        QCOMPARE(way.line.size(), 1);
        QVERIFY(way.line[0].y < on_map({0, 880}).y);

        /* the route ends at the destination */
        for (int north = 900; north <= 1000; north += 10) car.drive({0, double(north)}, 0);
        for (int east = 10; east <= 900; east += 10) car.drive({double(east), 1000}, 90);
        way = car.wayAhead();
        QVERIFY(way.progress);
        QCOMPARE(way.line.size(), 1);
        QVERIFY(is_near(way.line[0], {950, 1000}));

        /* without tracking there is only the route */
        const RouteState state = car.router.state();
        const auto untracked = [&](Place place, double direction) {
            return find_way_ahead(on_map(place), direction, 50, &state, nullptr, {});
        };
        QCOMPARE(untracked({900, 1000}, 90).line, way.line);
        for (const double side : {-25, -8, 3, 8, 25}) {
            /* the way isn't on the route, but beside it like the position */
            way = untracked({900, 1000 + side}, 90);
            QVERIFY(way.progress && std::abs(way.lead) < 1);
            QCOMPARE(way.line.size(), 1);
            QVERIFY(is_near(way.line[0], {950, 1000 + side}));
        }
        way = untracked({880, 1010}, 90);
        QVERIFY(way.progress && std::abs(way.lead - 20) < 1);
        QCOMPARE(way.line.size(), 2);
        QVERIFY(is_near(way.line[0], {900, 1010}) && is_near(way.line[1], {950, 1010}));
        QVERIFY(!untracked({900, 1040}, 90).progress && untracked({900, 1040}, 90).line.empty());
        QVERIFY(!untracked({900, 1000}, 270).progress);
        QVERIFY(find_way_ahead(on_map({0, 0}), 0, 50, nullptr, nullptr, {}).line.empty());
    }

    /** On another street that goes into the same direction, or only matched to it. The distance to the turn goes on. */
    void staysOnTheRouteBesideAParallelStreet() {
        Car car(openTown(), this->car());
        car.start(on_map({0, 0}), 0, on_map({900, 1000}));
        const int length = car.router.result()->totalDistance;
        for (int north = 10; north < 990; north += 10) {
            /* sometimes for one position, once for a long time */
            const bool isBeside = north > 100 && north < 900 && (north % 70 == 0 || (north > 300 && north < 600));
            car.drive({isBeside ? 20.0 : 0.0, double(north)}, 0);
            if (!tracking_way().useHistory) QCOMPARE(car.progress().onRoute, !isBeside);
            /* Nothing connects the streets there. But after 250 m it is more likely that the vehicle has taken the
             * other one at the last junction, and each time when it is there again. */
            else if (north < 550 || !isBeside)
                QVERIFY2(car.progress().onRoute, qPrintable(QString::number(north)));
            QCOMPARE_LE(std::abs(length - car.progress().remainingDistance - north), 5);
        }
        QCOMPARE(car.routes, 0);
    }

    void staysOnTheRouteWithNoiseBesideAParallelStreet() {
        for (unsigned seed = 0; seed < 20; seed++) {
            Car car(openTown(15), this->car());
            car.random.seed(seed);
            car.start(on_map({0, 0}), 0, on_map({900, 1000}));
            for (int north = 10; north <= 1000; north += 10) car.drive({0, double(north)}, 0, 10, 6);
            for (int east = 10; east < 850; east += 10) car.drive({double(east), 1000}, 90, 10, 6);
            QCOMPARE(car.routes, 0);
        }
    }

    void leavesTheRouteAfterSomePositions_data() {
        QTest::addColumn<double>("distance");
        QTest::addColumn<int>("needed");
        QTest::addRow("beside it") << 40. << 8;
        QTest::addRow("farther away") << 70. << 3;
    }
    /** Three positions and 30 m, less isn't enough. It takes longer if only the position may be wrong. This is only for
     * who doesn't use the history of the tracking. */
    void leavesTheRouteAfterSomePositions() {
        QFETCH(double, distance);
        QFETCH(int, needed);
        const MapCollection maps = openTown(distance);
        for (int count = 1; count <= needed; count++) {
            Car car(maps, this->car());
            car.tracking.setConfig({.useHistory = false});
            car.start(on_map({0, 0}), 0, on_map({900, 1000}));
            for (int i = 1; i <= 30; i++) car.drive({0, i * 10.0}, 0);
            const RouteProgress before = car.progress();
            for (int i = 1; i <= count; i++) {
                car.drive({distance, 300 + i * 10.0}, 0);
                if (i == needed) break;
                /* the last place on the route is shown until then */
                QCOMPARE(car.progress().position, before.position);
                QCOMPARE(car.progress().remainingDistance, before.remainingDistance);
                QVERIFY(!car.progress().onRoute);
                QCOMPARE(car.router.state().status, RouteStatus::Done);
            }
            QCOMPARE(car.routes, count == needed ? 1 : 0);
            /* coming back costs nothing */
            if (count == needed) continue;
            const std::shared_ptr<const RouteResult> route = car.router.result();
            for (int i = 0; i < 5; i++) car.drive({0, 340 + i * 10.0}, 0);
            QVERIFY(car.progress().onRoute);
            QCOMPARE(car.router.result(), route);
            QCOMPARE(car.routes, 0);
        }
    }

    void noticesAWrongTurn_data() {
        QTest::addColumn<double>("angle");
        QTest::addColumn<double>("speed"); /* in m/s */
        for (const double angle : {40.0, 90.0, 140.0}) {
            for (const double speed : {8.0, 14.0, 28.0})
                QTest::addRow("%g degrees, %g m/s", angle, speed) << angle << speed;
        }
    }
    /** Drive straight on where the route turns off, a new route has to be there after 5 s at the latest */
    void noticesAWrongTurn() {
        QFETCH(double, angle);
        QFETCH(double, speed);
        const double a = angle * std::numbers::pi / 180;
        const MapCollection maps = openMap(
            {{"Main Road", {{0, 0}, {0, 1000}}},
             /* so that the new route goes on into this direction */
             {"Main Road", {{0, 1000}, {0, 3000}}, AF_ALL | AF_ONEWAY},
             {"Turn", {{0, 1000}, {1000 * std::sin(a), 1000 + 1000 * std::cos(a)}}},
             {"Far", {{0, 3000}, {1000 * std::sin(a), 1000 + 1000 * std::cos(a)}}}});
        for (unsigned seed = 0; seed < 20; seed++) {
            Car car(maps, this->car());
            car.random.seed(seed);
            car.start(on_map({0, 0}), 0, on_map({900 * std::sin(a), 1000 + 900 * std::cos(a)}));
            double north = 0;
            for (; north <= 1000; north += speed) car.drive({0, north}, 0, speed, 4);
            QCOMPARE(car.routes, 0);
            int seconds = 0;
            for (; !car.routes && seconds < 60; north += speed, seconds++) car.drive({0, north}, 0, speed, 4);
            QCOMPARE_LE(seconds, 5);
            /* the new route starts there, so nothing more is needed */
            for (int i = 0; i < 10; i++, north += speed) car.drive({0, north}, 0, speed, 4);
            QCOMPARE(car.routes, 1);
        }
    }

    /** Who turns around on the street is noticed as well. There isn't a route for each position after that. */
    void noticesAUTurn() {
        Car car(openTown(), this->car());
        car.start(on_map({0, 0}), 0, on_map({900, 1000}));
        for (int north = 10; north <= 700; north += 10) car.drive({0, double(north)}, 0);
        int seconds = 0;
        for (int north = 700; !car.routes && north > 0; north -= 10, seconds++) car.drive({0, double(north)}, 180);
        QCOMPARE_LE(seconds, 5);
        for (int north = 640; north > 340; north -= 10) car.drive({0, double(north)}, 180);
        QCOMPARE_LE(car.routes, 10);
    }

    /** The route can also use a street of a crossing much later. It is a shortcut only if the vehicle stays there. */
    void takesAShortcut() {
        const MapCollection maps = openMap(
            {{"West", {{0, 0}, {0, 100}, {0, 500}}},
             {"North", {{0, 500}, {500, 500}}},
             {"East", {{500, 500}, {500, 250}}},
             {"Middle", {{500, 250}, {-300, 250}}}});
        Car car(maps, this->car());
        /* otherwise the vehicle can't come from one of them to the other */
        car.tracking.setConfig({.useHistory = false});
        car.start(on_map({0, 0}), 0, on_map({-250, 250}));
        const std::shared_ptr<const RouteResult> route = car.router.result();
        /* the streets have no common point, there is a bridge */
        QCOMPARE_GT(route->totalDistance, 1900);
        for (int north = 10; north <= 240; north += 10) car.drive({0, double(north)}, 0);
        const int remaining = car.progress().remainingDistance;
        car.drive({0, 250}, 270);
        QCOMPARE(car.progress().remainingDistance, remaining);
        for (int north = 260; north <= 300; north += 10) car.drive({0, double(north)}, 0);
        QCOMPARE(car.progress().segment, std::size_t{0});
        QCOMPARE(car.routes, 0);

        for (int west = 0; west < 50; west += 10) car.drive({-double(west), 250}, 270);
        QCOMPARE(car.routes, 0);
        QCOMPARE(car.router.result(), route);
        QCOMPARE(car.progress().segment, route->segments.size() - 1);
        QVERIFY(car.progress().onRoute);
    }

    /** One position on a street that the route uses later doesn't bring the vehicle back to it */
    void crossesTheRouteAfterLeavingIt() {
        const MapCollection maps = openMap(
            {{"West", {{0, 0}, {0, 1500}}}, {"North", {{0, 1500}, {400, 1500}}}, {"East", {{400, 1500}, {400, 0}}}});
        Car car(maps, this->car());
        car.start(on_map({0, 0}), 0, on_map({400, 10}));
        const std::shared_ptr<const RouteResult> route = car.router.result();
        QCOMPARE(route->segments.size(), std::size_t{3});
        const RoutePosition start{.point = route->startPos};
        RouteFollower follower(std::make_shared<const RouteLocator>(route), start);
        const auto drive = [&](double east) { return follower.update({.point = on_map({east, 250}), .heading = 90}); };
        using enum RouteFollower::State;
        for (int north = 10; north <= 250; north += 10)
            QCOMPARE(follower.update({.point = on_map({0, double(north)}), .heading = 0}), OnRoute);
        for (int east = 40; east < 120; east += 40) QCOMPARE(drive(east), Beside);
        for (int east = 120; east < 370; east += 40) QCOMPARE(drive(east), Left);
        QCOMPARE(drive(380), Left);
        QVERIFY(!follower.progress().onRoute);
        QCOMPARE(drive(400), Left);
        QCOMPARE(drive(420), OnRoute); /* the third one that is near the street, so it is used */
        QCOMPARE(follower.progress().segment, std::size_t{2});
    }

    /** The way to a waypoint and the one from it use the same street. Who turns around before hasn't been there. */
    void turnsAroundBeforeAWaypoint_data() {
        QTest::addColumn<int>("at");
        /* the last one is so near that the beginning of the way back is there, too */
        for (const int at : {200, 600, 890}) QTest::addRow("%d m before", 1000 - at) << at;
    }
    void turnsAroundBeforeAWaypoint() {
        QFETCH(int, at);
        const MapCollection maps = openMap({{"Dead End", {{0, 0}, {0, 1000}}}, {"Main Road", {{0, 0}, {-1000, 0}}}});
        Car car(maps, this->car());
        car.start(on_map({-500, 0}), 90, on_map({-900, 0}));
        car.router.setDestinations(
            {{on_map({0, 1000}), projection_mg, "Stop"}, {on_map({-900, 0}), projection_mg, "End"}}, false);
        car.routes = 0;
        for (int east = -490; east < 0; east += 10) car.drive({double(east), 0}, 90);
        for (int north = 0; north <= at; north += 10) car.drive({0, double(north)}, 0);
        QCOMPARE(car.routes, 0);
        /* a slow vehicle doesn't know its direction */
        for (int i = 0; i < 5; i++) car.drive({0, at + i * 1.5}, 180, 1.5);
        QCOMPARE(car.routes, 0);
        QCOMPARE(car.router.state().route->segments[car.progress().segment].legIndex, 0);

        int positions = 0;
        for (int north = at; !car.routes && north > 0; north -= 10, positions++) car.drive({0, double(north)}, 180);
        QCOMPARE_LE(positions, 5);
        QCOMPARE(car.router.destinationCount(), 2);
        QCOMPARE(car.router.destinationReached(), 0);
        /* the new route still goes there */
        QCOMPARE(car.router.result()->segments.back().legIndex, 1);
        QCOMPARE(car.router.destinationReached(), 0);
    }

    /** The way after the waypoint isn't the one to it, so this is a wrong turn */
    void leavesOutAWaypoint() {
        const MapCollection maps = openMap(
            {{"South", {{0, 0}, {0, 500}}}, {"East", {{0, 500}, {500, 500}}}, {"West", {{0, 500}, {-1000, 500}}}});
        Car car(maps, this->car());
        car.start(on_map({0, 10}), 0, on_map({-900, 500}));
        car.router.setDestinations(
            {{on_map({400, 500}), projection_mg, "Stop"}, {on_map({-900, 500}), projection_mg, "End"}}, false);
        car.routes = 0;
        for (int north = 20; north < 500; north += 10) car.drive({0, double(north)}, 0);
        QCOMPARE(car.routes, 0);
        int positions = 0;
        for (int west = 0; !car.routes && west < 900; west += 10, positions++) car.drive({-double(west), 500}, 270);
        QCOMPARE_LE(positions, 5);
        QCOMPARE(car.router.destinationReached(), 0);
    }

    /** There was no position near the waypoint, for example because it is in a tunnel */
    void passesAWaypoint() {
        const MapCollection maps = openMap({{"One", {{0, 0}, {0, 500}}}, {"Two", {{0, 500}, {0, 1500}}}});
        Car car(maps, this->car());
        car.start(on_map({0, 0}), 0, on_map({0, 1400}));
        car.router.setDestinations(
            {{on_map({0, 700}), projection_mg, "Stop"}, {on_map({0, 1400}), projection_mg, "End"}}, false);
        car.routes = 0;
        for (int north = 10; north <= 600; north += 10) car.drive({0, double(north)}, 0);
        QCOMPARE(car.router.destinationReached(), 0);
        car.seconds += 20;
        car.drive({0, 800}, 0);
        QCOMPARE(car.routes, 0);
        QCOMPARE(car.router.destinationReached(), 1);
        car.router.removeWaypoint(false);
        QCOMPARE(car.router.destinationReached(), 0);
        for (int north = 810; north <= 1390; north += 10) car.drive({0, double(north)}, 0);
        QCOMPARE(car.router.destinationReached(), 2);
    }

    /** A line of a route can be very long, for example the one of a ferry */
    void followsALongLine() {
        Router router;
        VehicleProfile profile = *car();
        profile.mode = route_mode_offroad;
        router.setProfile(&profile);
        router.setPosition(on_map({0, 0}), projection_mg, false);
        router.setDestination({on_map({0, 60000}), projection_mg, {}}, false);
        const std::shared_ptr<const RouteResult> route = router.result();
        QCOMPARE(route->segments.size(), std::size_t{1});
        for (int north = 1000; north < 60000; north += 1000) {
            TrackingUpdate position;
            position.snappedMapCoord = on_map({10, double(north)});
            router.setPositionFromTracking(position, false);
            QCOMPARE(router.result(), route);
            QVERIFY(router.state().progress.onRoute);
            const double driven = map_distance(projection_mg, route->startPos, position.snappedMapCoord);
            QCOMPARE_LE(std::abs(router.state().progress.remainingDistance + driven - route->totalDistance), 100);
        }
    }

    /** The coordinates are rounded, but that must not add up with each position */
    void staysOnTheLine() {
        RouteResult result;
        const Point2i start{1000, 2000}, end{4100, 17300};
        result.segments.push_back(
            {.coords = {start, end},
             .length = static_cast<int>(map_distance(projection_mg, start, end)),
             .duration = 10000,
             .speed = 50});
        result.finalize();
        const RouteLocator locator(std::make_shared<const RouteResult>(result));
        RouteProgress progress = result.start();
        for (int i = 1; i < 1000; i++) {
            const double part = i / 1000.0;
            const QPointF place(start.x + (end.x - start.x) * part, start.y + (end.y - start.y) * part);
            const auto found = locator.find(progress, {qRound(place.x()), qRound(place.y())}, std::nullopt, 30);
            QVERIFY(found);
            QCOMPARE_LE(std::hypot(found->position.x - place.x(), found->position.y - place.y()), 2);
            QVERIFY(found->remainingDistance <= progress.remainingDistance);
            progress = *found;
        }
        /* it doesn't go back */
        const auto behind = locator.find(progress, {4000, 16800}, std::nullopt, 1000);
        QVERIFY(behind);
        QCOMPARE(behind->position, progress.position);
    }

    /** Another place needs a new route at once */
    void jumps() {
        Car car(openTown(), this->car());
        car.start(on_map({0, 0}), 0, on_map({900, 1000}));
        for (int north = 10; north <= 200; north += 10) car.drive({0, double(north)}, 0);
        car.drive({0, 1800}, 0);
        QCOMPARE(car.routes, 1);

        /* a tunnel is no jump, because the vehicle is on the route again */
        car.start(on_map({0, 0}), 0, on_map({900, 1000}));
        car.drive({0, 100}, 0);
        car.drive({0, 950}, 0);
        QCOMPARE(car.routes, 0);
        QCOMPARE_LE(car.progress().remainingDistance, 951);

        /* the user has chosen another place */
        car.router.setPosition(on_map({0, 1100}), projection_mg, false);
        QCOMPARE(car.routes, 1);
        car.router.setPosition(on_map({0, 1090}), projection_mg, false);
        QCOMPARE(car.routes, 1);
    }

    /** Far away from the street where the route starts: the same route isn't calculated again with each position */
    void startsOnACarPark() {
        Car car(openTown(), this->car());
        car.start(on_map({-80, 500}), 90, on_map({900, 1000}));
        QVERIFY(!car.tracking.current().matchedItem);
        QVERIFY(!car.progress().onRoute);
        for (int i = 0; i < 20; i++) car.drive({-80 - i % 5 * 5.0, 500 + i % 7 * 5.0}, 180, 5);
        QCOMPARE(car.routes, 0);
        for (int east = -80; east < 0; east += 10) car.drive({double(east), 500}, 90, 5);
        for (int i = 1; i < 10; i++) car.drive({0, 500 + i * 10.0}, 0);
        QCOMPARE(car.routes, 0);
        QVERIFY(car.progress().onRoute);
    }

    /** Nobody is told about each try, only if there is a route */
    void triesAgainIfThereIsNoRoute() {
        const Map land = openMap({{"Here", {{0, 0}, {0, 2000}}}, {"Island", {{5000, 0}, {5000, 1000}}}}).all()[0];
        Map bridge = openMap({{"Bridge", {{0, 2000}, {5000, 1000}}}}).all()[0];
        bridge.setActive(false);
        Car car(MapCollection({land, bridge}), this->car());
        car.start(on_map({0, 0}), 0, on_map({5000, 500}));
        QCOMPARE(car.router.result()->status, RouteStatus::NotFound);
        const QSignalSpy statuses(&car.router, &Router::statusChanged);
        for (int north = 12; north <= 600; north += 12) car.drive({0, double(north)}, 0);
        QCOMPARE(car.routes, 0);
        QCOMPARE(statuses.size(), 0);
        bridge.setActive(true);
        int north = 600;
        for (; !car.routes && north < 1000; north += 12) car.drive({0, double(north)}, 0);
        QCOMPARE_LE(north, 720);
        QCOMPARE(car.router.state().status, RouteStatus::Done);
        QVERIFY(car.progress().onRoute);

        /* or at once if somebody tells it */
        bridge.setActive(false);
        car.start(on_map({0, 1500}), 0, on_map({5000, 500}));
        QCOMPARE(car.router.result()->status, RouteStatus::NotFound);
        bridge.setActive(true);
        car.router.mapSwitched();
        QTRY_COMPARE(car.router.state().status, RouteStatus::Done);
    }

    /** The driver goes on although he should turn around. He has heard it, and there is no street where he could turn.
     */
    void doesNotTellToTurnAroundAgainAndAgain() {
        const MapCollection maps = openMap(
            {{"Main Road", {{0, 0}, {0, 1000}}},
             {"Main Road", {{0, 1000}, {0, 5000}}},
             {"East Road", {{0, 1000}, {1000, 1000}}}});
        Car car(maps, this->car());
        Navigation navigation;
        navigation.setRouter(&car.router);
        car.start(on_map({0, 10}), 0, on_map({900, 1000}));
        int prompts = 0;
        connect(&navigation, &Navigation::announceRequested, &navigation, [&](const QString &text) {
            prompts += text.startsWith("Make a U-turn");
        });
        for (int north = 20; north <= 4800; north += 15) car.drive({0, double(north)}, 0, 15);
        QVERIFY(car.router.result()->startReverse);
        QVERIFY2(car.routes >= 5 && car.routes <= 8, QByteArray::number(car.routes));
        QCOMPARE_LE(prompts, 8);
        QCOMPARE_GE(prompts, 2);
        /* as soon as he turns, there is one from there */
        car.routes = 0;
        for (int north = 4800; north >= 4700; north -= 10) car.drive({0, double(north)}, 180);
        QCOMPARE(car.routes, 1);
        QVERIFY(car.progress().onRoute && !car.router.result()->startReverse);
    }

    void tellsWhenGoingOnIsBetter_data() {
        QTest::addColumn<int>("second"); /* how far to the north the second road is */
        for (const int second : {2600, 3000, 3400, 3800, 4200, 4300, 4600, 5000})
            QTest::addRow("%d m", second) << second;
    }
    /** The driver doesn't turn around after he has missed a road. There is another one ahead, and he has to know that
     * in time: going on is shorter from 700 m before it. Until then nothing changes for him. */
    void tellsWhenGoingOnIsBetter() {
        QFETCH(int, second);
        const double north = second;
        const MapCollection maps = openMap(
            {{"Main Road", {{0, 0}, {0, 1000}}},
             {"Main Road", {{0, 1000}, {0, north}}},
             {"Main Road", {{0, north}, {0, 8000}}},
             {"First Road", {{0, 1000}, {1000, 1000}}},
             {"Back Road", {{1000, 1000}, {1000, north}}},
             {"Second Road", {{0, north}, {1000, north}}}});
        Car car(maps, this->car());
        Navigation navigation;
        navigation.setRouter(&car.router);
        car.start(on_map({0, 10}), 0, on_map({1000, 1700}));
        QStringList prompts;
        connect(&navigation, &Navigation::announceRequested, &navigation, [&](const QString &t) { prompts << t; });
        const auto next = [&] { return navigation.nextManeuver().value_or(Maneuver()); };
        double position = 20;
        for (; position < 1100; position += 14) car.drive({0, position}, 0, 14);
        QVERIFY(next().action == ManeuverAction::UTurnLeft || next().action == ManeuverAction::UTurnRight);
        for (; position < north - 760; position += 14) car.drive({0, position}, 0, 14);
        QVERIFY(car.router.result()->startReverse);
        QCOMPARE_LE(car.routes, 5);
        QCOMPARE_LE(prompts.filter("U-turn").size(), 5);

        for (; position < north - 600; position += 14) car.drive({0, position}, 0, 14);
        QCOMPARE(next().action, ManeuverAction::Right);
        QCOMPARE(next().streetName, "Second Road");
        const std::shared_ptr<const RouteResult> route = car.router.result();
        prompts.clear();
        for (; position < north; position += 14) car.drive({0, position}, 0, 14);
        QCOMPARE(car.router.result(), route);
        QVERIFY(car.progress().onRoute);
        QVERIFY(prompts.filter("Second Road").size() >= 2 && prompts.filter("U-turn").isEmpty());
    }

    /** Calculations that find nothing new don't change anything on the screen, also in the background */
    void looksAheadSilently() {
        Car car(
            openMap(
                {{"Main Road", {{0, 0}, {0, 1000}}},
                 {"Main Road", {{0, 1000}, {0, 5000}}},
                 {"East Road", {{0, 1000}, {1000, 1000}}}}),
            this->car());
        car.start(on_map({0, 10}), 0, on_map({900, 1000}));
        for (int north = 20; north <= 1100; north += 15) car.drive({0, double(north)}, 0, 15);
        QVERIFY(car.router.result()->startReverse);
        const std::shared_ptr<const RouteResult> route = car.router.result();
        const QSignalSpy statuses(&car.router, &Router::statusChanged);
        int calculations = 0;
        for (int north = 1100; north <= 1190; north += 10) {
            car.tracking.update(
                {.coord = to_geo(projection_mg, on_map({0, double(north)})),
                 .speed = 36,
                 .direction = 0,
                 .valid = true});
            car.router.setPositionFromTracking(car.tracking.current());
            calculations += car.router.isRunning();
            QTRY_VERIFY(!car.router.isRunning());
        }
        QVERIFY2(calculations >= 1 && calculations <= 3, QByteArray::number(calculations));
        QCOMPARE(car.router.result(), route);
        QCOMPARE(statuses.size(), 0);
    }

    /** A street that isn't in the map: each new route begins on another street, and none of them is reached */
    void isCalmBesideTheStreets() {
        std::vector<Street> streets{{"North", {{-1000, 3000}, {9000, 3000}}}, {"South", {{-1000, 0}, {9000, 0}}}};
        for (int east = 0; east < 8000; east += 400)
            streets.push_back({"Dead End", {{double(east), 0}, {double(east), 300}}});
        Car car(openMap(streets), this->car());
        car.start(on_map({0, 400}), 90, on_map({8900, 0}));
        for (int east = 0; east <= 8000; east += 20) car.drive({double(east), 400}, 90, 20, 4);
        QVERIFY2(car.routes >= 5 && car.routes <= 12, QByteArray::number(car.routes));
        /* and then it comes to one of them */
        for (int north = 390; north > 0; north -= 10) car.drive({8200, double(north)}, 180);
        car.routes = 0;
        for (int east = 8200; east <= 8800; east += 10) car.drive({double(east), 0}, 90);
        QCOMPARE_LE(car.routes, 1);
        QVERIFY(car.progress().onRoute);
    }

    /** Some maps have a new street at each junction, so the last one can be too short for a position on it */
    void arrivesInAShortStreet() {
        const MapCollection maps = openMap(
            {{"One", {{0, 0}, {0, 500}}},
             {"One", {{0, 500}, {0, 504}}},
             {"Two", {{0, 504}, {0, 1000}}},
             {"Two", {{0, 1000}, {0, 1003}}},
             {"Two", {{0, 1003}, {0, 1500}}},
             {"Side", {{0, 1003}, {300, 1003}}}});
        Car car(maps, this->car());
        const auto goTo = [&](const std::vector<Place> &places) {
            car.start(on_map({0, 10}), 0, on_map(places.back()));
            std::vector<RouteWaypoint> stops;
            for (const Place &place : places) stops.push_back({on_map(place), projection_mg, {}});
            car.router.setDestinations(stops, false);
        };
        /* passed at 90 km/h, no position is on the 4 m */
        goTo({{0, 502}, {0, 1001}});
        int north = 10;
        for (; !car.router.destinationReached() && north < 1000; north += 25) car.drive({0, double(north)}, 0, 25);
        QCOMPARE(car.router.destinationReached(), 1);
        QVERIFY(north > 460 && north < 540);
        car.router.removeWaypoint(false);
        for (; !car.router.destinationReached() && north < 1400; north += 25) car.drive({0, double(north)}, 0, 25);
        QCOMPARE(car.router.destinationReached(), 2);
        QVERIFY(north > 950 && north < 1050);

        /* not before the last turn, the driver doesn't know the way there yet */
        goTo({{20, 1003}});
        for (north = 10; north < 1000; north += 10) {
            car.drive({0, double(north)}, 0);
            QCOMPARE(car.router.destinationReached(), 0);
        }
        car.drive({12, 1003}, 90);
        QCOMPARE(car.router.destinationReached(), 2);
    }

    /** A calculation that takes longer than the time between two positions is finished, and used from where the vehicle
     * is then */
    void finishesALongCalculation() {
        const auto map = std::make_shared<SlowMap>(100);
        Router router;
        /* otherwise the router would wait forever if the test fails */
        const auto end = qScopeGuard([&] { map->setStopped(false); });
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(car());
        Navigation navigation;
        navigation.setRouter(&router);
        QSignalSpy status(&router, &Router::statusChanged), route(&router, &Router::routeChanged);
        QSignalSpy progress(&router, &Router::progressChanged);

        const Point2i start = on_map({0, 0});
        const auto position = [&](int streets) {
            TrackingUpdate ret;
            ret.snappedMapCoord = {start.x, start.y + streets * RoadMap::street_length};
            ret.speed = 50;
            return ret;
        };
        router.setPositionFromTracking(position(0));
        map->setStopped(true);
        router.setDestination(
            {{start.x + 10 * RoadMap::street_length, start.y + 10 * RoadMap::street_length}, projection_mg, {}});
        QCOMPARE(status.size(), 1);
        for (int i = 1; i <= 5; i++) router.setPositionFromTracking(position(i));
        QVERIFY(router.isRunning());
        QCOMPARE(status.size(), 1); /* it wasn't started again */
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(route.size(), 1);
        QCOMPARE(status.size(), 2);
        const RouteState state = router.state();
        QCOMPARE(state.status, RouteStatus::Done);
        QCOMPARE(state.route->segments.size(), std::size_t{20});
        QCOMPARE(state.route->startPos, start);
        QCOMPARE(state.progress.position, position(5).snappedMapCoord);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(
            navigation.nextManeuver()->distanceTo - navigation.nextManeuver()->distance,
            5 * state.route->segments[0].length);

        /* also if a jump makes the first one useless, then it is started again */
        map->setStopped(true);
        router.setDestination(
            {{start.x + 10 * RoadMap::street_length, start.y + 10 * RoadMap::street_length}, projection_mg, {}});
        QCOMPARE(status.size(), 3);
        router.setPositionFromTracking(position(6));
        router.setPositionFromTracking(position(15));
        QCOMPARE(status.size(), 4);
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.result()->startPos, position(15).snappedMapCoord);
    }

    /** Nobody is told to turn off where the vehicle isn't any more when the route is ready */
    void isSilentIfTheRouteWasLeftDuringTheCalculation() {
        const auto map = std::make_shared<SlowMap>(100);
        Router router;
        /* otherwise the router would wait forever if the test fails */
        const auto end = qScopeGuard([&] { map->setStopped(false); });
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(car());
        Navigation navigation;
        navigation.setRouter(&router);
        QSignalSpy route(&router, &Router::routeChanged), progress(&router, &Router::progressChanged);
        QSignalSpy speech(&navigation, &Navigation::announceRequested);
        const Point2i start = on_map({0, 0});
        const auto drive = [&](int streets) {
            TrackingUpdate position;
            position.snappedMapCoord = {start.x - streets * RoadMap::street_length, start.y};
            router.setPositionFromTracking(position);
        };
        drive(0);
        map->setStopped(true);
        router.setDestination({{start.x + 1500, start.y + 1500}, projection_mg, {}});
        for (int i = 1; i <= 8; i++) drive(i);
        /* the second calculation begins with the graph of the first one, but reads the names again */
        connect(&router, &Router::routeChanged, &router, [&] { map->setStopped(true); }, Qt::SingleShotConnection);
        map->setStopped(false);
        QTRY_COMPARE(route.size(), 1);
        QVERIFY(router.isRunning());
        QCOMPARE(speech.size(), 0);
        QCOMPARE(progress.size(), 0);
        QCOMPARE(navigation.status(), NavigationStatus::Calculating);
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(route.size(), 2);
        QCOMPARE(speech.size(), 1);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(navigation.status(), NavigationStatus::Routing);

        /* there is nothing to calculate without a profile */
        map->setStopped(true);
        router.setDestination({{start.x + 1500, start.y + 1500}, projection_mg, {}});
        drive(0);
        drive(-8);
        router.setProfile(nullptr);
        drive(8);
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
    }

    /** The route that was left is used again if the vehicle comes back before there is another one */
    void comesBackDuringTheCalculation() {
        const auto map = std::make_shared<SlowMap>(100);
        Router router;
        /* otherwise the router would wait forever if the test fails */
        const auto end = qScopeGuard([&] { map->setStopped(false); });
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(car());
        Navigation navigation;
        navigation.setRouter(&router);
        const Point2i start = on_map({0, 0});
        const auto drive = [&](int east, int north) {
            TrackingUpdate position;
            position.snappedMapCoord = {start.x + east, start.y + north * RoadMap::street_length};
            router.setPositionFromTracking(position);
        };
        drive(0, 0);
        router.setDestination({{start.x + 1500, start.y + 1500}, projection_mg, {}}, false);
        const std::shared_ptr<const RouteResult> route = router.result();
        drive(0, 1);
        QCOMPARE(navigation.status(), NavigationStatus::Routing);

        map->setStopped(true);
        for (int i = 2; i <= 4; i++) drive(-100, i);
        QVERIFY(router.isRunning());
        QCOMPARE(navigation.status(), NavigationStatus::Recalculating);
        drive(-100, 5);
        QVERIFY(router.isRunning());
        drive(0, 6);
        QVERIFY(!router.isRunning());
        QCOMPARE(router.state().status, RouteStatus::Done);
        QCOMPARE(navigation.status(), NavigationStatus::Routing);
        QCOMPARE(router.state().progress.position, Point2i(start.x, start.y + 6 * RoadMap::street_length));
        map->setStopped(false);
        router.waitForIdle();
        QCoreApplication::processEvents();
        QCOMPARE(router.result(), route);

        /* a better route because of the traffic is still wanted, but the guidance goes on until then */
        map->setStopped(true);
        router.setTrafficPenalties({{.item = route->segments.back().item, .delay = 600}});
        QVERIFY(router.isRunning());
        drive(0, 7);
        QVERIFY(router.isRunning());
        QCOMPARE(router.state().progress.position, Point2i(start.x, start.y + 7 * RoadMap::street_length));
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
        QVERIFY(router.result() != route);
        QCOMPARE_GT(router.result()->totalTime, route->totalTime);
        QCOMPARE(router.state().progress.position, Point2i(start.x, start.y + 7 * RoadMap::street_length));
    }

    /** The place that was reached isn't reached a second time while the route to the next one is being calculated */
    void reachesAWaypointOnce() {
        const auto map = std::make_shared<SlowMap>(100);
        Router router;
        /* otherwise the router would wait forever if the test fails */
        const auto end = qScopeGuard([&] { map->setStopped(false); });
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(car());
        const Point2i start = on_map({0, 0});
        const auto place = [&](int north) { return Point2i{start.x, start.y + north * RoadMap::street_length}; };
        const auto drive = [&](int north) {
            TrackingUpdate position;
            position.snappedMapCoord = place(north);
            router.setPositionFromTracking(position);
        };
        drive(0);
        router.setDestinations({{place(3), projection_mg, "Stop"}, {place(9), projection_mg, "End"}}, false);
        drive(2);
        QCOMPARE(router.destinationReached(), 0);
        drive(3);
        QCOMPARE(router.destinationReached(), 1);
        map->setStopped(true);
        router.removeWaypoint();
        QCOMPARE(router.destinationReached(), 0);
        drive(3);
        QCOMPARE(router.destinationReached(), 0);
        map->setStopped(false);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.destinationReached(), 0);
        drive(9);
        QCOMPARE(router.destinationReached(), 2);
    }
};

QTEST_GUILESS_MAIN(TestRouteFollowing)
#include "testRouteFollowing.moc"
