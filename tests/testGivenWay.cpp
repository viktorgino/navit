#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/given_way.h"
#include "core/given_way_routing.h"
#include "core/graph_routing.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "tracking_ways.h"

namespace {

/** A place in meters to the east and the north of 48 N 11 E, which is easier to read than coordinates */
struct Place {
    double east, north;
};
using Line = std::vector<Place>;

Point2i on_map(Place place) {
    const Point2i origin = *from_geo(projection_mg, {48, 11});
    static const double unit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000;
    return {
        origin.x + static_cast<int>(std::lround(place.east / unit)),
        origin.y + static_cast<int>(std::lround(place.north / unit))};
}

double distance_between(Point2i a, Place b) { return map_distance(projection_mg, a, on_map(b)); }

/** What a receiver writes on the way: a position every 10 m that is some meters beside it */
std::shared_ptr<const GivenWay> record(const Line &line, double noise = 0) {
    std::mt19937 random(7);
    std::normal_distribution<double> normal;
    std::vector<GeoCoord> ret;
    for (std::size_t i = 1; i < line.size(); i++) {
        const Place a = line[i - 1], b = line[i];
        const int count = std::max(static_cast<int>(std::hypot(b.east - a.east, b.north - a.north) / 10), 1);
        for (int j = i > 1 ? 1 : 0; j <= count; j++) {
            const double part = static_cast<double>(j) / count;
            ret.push_back(to_geo(
                projection_mg, on_map(
                                   {a.east + part * (b.east - a.east) + noise * normal(random),
                                    a.north + part * (b.north - a.north) + noise * normal(random)})));
        }
    }
    return GivenWay::of({ret});
}

RouteWaypoint end_of(const std::shared_ptr<const GivenWay> &way) {
    return {.point = way->line().back(), .pro = projection_mg, .description = "The end", .way = way};
}

/** Whether a route leads through some places in this order, and how near */
double farthest(const RouteResult &route, const Line &places) {
    double ret = 0;
    RouteProgress progress = route.start();
    const RouteLocator locator(std::make_shared<const RouteResult>(route));
    for (const Place &place : places) {
        const std::optional<RouteProgress> next = locator.find(progress, on_map(place), std::nullopt, 60);
        if (!next) return 1e9;
        ret = std::max(ret, distance_between(next->position, place));
        progress = *next;
    }
    return ret;
}

std::vector<ManeuverAction> actions(const RouteResult &route) {
    std::vector<ManeuverAction> ret;
    for (const RouteManeuver *maneuver : route.maneuversAhead(route.start())) ret.push_back(maneuver->action);
    return ret;
}

double line_length(const RouteResult &route) {
    double ret = 0;
    for (const RouteSegment &segment : route.segments) ret += segment.item.map == MapId::None ? segment.length : 0;
    return ret;
}

/** The streets of a map lead out of its area, but the router gives no route to a place there */
class StreetsOfAnArea : public GraphRouting {
   public:
    StreetsOfAnArea(std::vector<Map> maps, std::function<bool(const GeoCoord &)> isInArea)
        : GraphRouting(std::move(maps)), m_isInArea(std::move(isInArea)) {}
    bool covers(std::span<const GeoCoord> places) const override { return std::ranges::all_of(places, m_isInArea); }

   private:
    std::function<bool(const GeoCoord &)> m_isInArea;
};

}  // namespace

/** A track that somebody else has made is followed as it is */
class TestGivenWay : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;
    MapCollection m_town;
    int m_maps = 0;

    struct Street {
        QByteArray name;
        Line line;
        QByteArray type = "street_3_city";
    };

    const VehicleProfile *car() const {
        const auto found = std::ranges::find(m_profiles, "car", &VehicleProfile::name);
        return found == m_profiles.end() ? nullptr : &*found;
    }

    MapCollection openMap(const std::vector<Street> &streets) {
        const QString path = m_dir.filePath(QString("map%1.txt").arg(m_maps++));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        for (const Street &street : streets) {
            file.write(
                "type=" + street.type + " street_name=\"" + street.name +
                "\" flags=" + QByteArray::number(int(AF_ALL)) + '\n');
            for (const Place &place : street.line) {
                const GeoCoord c = to_geo(projection_mg, on_map(place));
                file.write(QByteArray::number(c.lng, 'f', 7) + ' ' + QByteArray::number(c.lat, 'f', 7) + '\n');
            }
        }
        file.close();
        return MapCollection({MapFixture::open("textfile", path)});
    }

    struct Trip {
        Router router;
        Tracking tracking{tracking_way()};
        int routes = 0;
        qint64 seconds = 1'700'000'000;

        Trip(const MapCollection &maps, const VehicleProfile *profile) {
            router.setMaps(maps);
            router.setProfile(profile);
            tracking.setMaps(maps);
            tracking.setProfile(profile);
            tracking.setRouter(&router);
            QObject::connect(&router, &Router::routeChanged, &router, [this] { ++routes; });
        }
        void at(Point2i position, int heading, double speed = 10) {
            tracking.update(
                {.coord = to_geo(projection_mg, position),
                 .speed = speed * 3.6,
                 .direction = static_cast<double>((heading + 360) % 360),
                 .valid = true,
                 .timestampSecs = ++seconds,
                 .accuracy = 3});
            router.setPositionFromTracking(tracking.current(), false);
        }
        void at(Place place, int heading) { at(on_map(place), heading); }
        /** One position for each 10 m, `each` is called after it */
        void drive(const Line &line, const std::function<void()> &each = [] {}) {
            for (std::size_t i = 1; i < line.size(); i++) {
                const Place a = line[i - 1], b = line[i];
                const double length = std::hypot(b.east - a.east, b.north - a.north);
                for (double done = i > 1 ? 10 : 0; done <= length; done += 10) {
                    const double part = done / length;
                    at(on_map({a.east + part * (b.east - a.east), a.north + part * (b.north - a.north)}),
                       bearing(on_map(a), on_map(b)));
                    each();
                }
            }
        }
    };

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
        /* The direct way is the South Road. The other one is twice as long. In the middle of it the Dead End leads to
         * the north, and there are fields between the streets. */
        m_town = openMap({
            {"South Road", {{0, 0}, {1500, 0}}},
            {"South Road", {{1500, 0}, {3000, 0}}},
            {"West Road", {{0, 0}, {0, 750}}},
            {"West Road", {{0, 750}, {0, 1500}}},
            {"North Road", {{0, 1500}, {1500, 1500}}},
            {"North Road", {{1500, 1500}, {3000, 1500}}},
            {"East Road", {{3000, 1500}, {3000, 0}}},
            {"Dead End", {{1500, 1500}, {1500, 2500}}},
            {"Lane", {{0, 750}, {-800, 750}}},
            {"Lane", {{-800, 750}, {-800, 1500}}},
            {"Lane", {{-800, 1500}, {0, 1500}}},
        });
    }

    void keepsTheLine() {
        const auto way = record({{0, 0}, {0, 1500}, {3000, 1500}}, 1);
        QVERIFY(way);
        /* a straight line needs no point every 10 m */
        QCOMPARE_LT(way->line().size(), 30);
        QCOMPARE_LT(std::abs(way->length() - 4500), 30);
        QCOMPARE_LT(distance_between(way->at(1500), {0, 1500}), 25);
        QCOMPARE(way->at(-5), way->line().front());
        QCOMPARE(way->at(1e9), way->line().back());
        QCOMPARE(way->part(0, way->length()), way->line());
        QCOMPARE_LT(std::abs(polyline_length(projection_mg, way->part(1000, 2000)) - 1000), 2);

        QCOMPARE(way->done(), 0);
        way->setDone(700);
        way->setDone(600);
        QCOMPARE(way->done(), 700);
        way->setDone(1e9);
        QCOMPARE(way->done(), way->length());
    }

    void refusesWhatNobodyCanFollow() {
        QVERIFY(!GivenWay::of({}));
        QVERIFY(!GivenWay::of({{}}));
        QVERIFY(!GivenWay::of({{{48, 11}}}));
        QVERIFY(!GivenWay::of({{{48, 11}, {48, 11}, {48, 11}}}));
        /* over the date line, the map ends there */
        QVERIFY(!GivenWay::of({{{-17, 179.9}, {-17, -179.9}}}));
        /* somebody has made it up */
        std::vector<GeoCoord> far;
        for (int i = 0; i < 100; i++) far.push_back({i % 2 ? 60. : -60., 10});
        QVERIFY(!GivenWay::of({far}));
        /* a gap is a part of the way */
        const auto way = GivenWay::of({{{48, 11}, {48.01, 11}}, {}, {{48.02, 11}, {48.03, 11}}});
        QVERIFY(way);
        QCOMPARE_LT(std::abs(way->length() - 3336), 20);
    }

    /** Many points take no longer than before, also if they can't be left out */
    void simplifiesLongLines() {
        std::mt19937 random(1);
        std::uniform_real_distribution<double> any(-0.0001, 0.0001);
        std::vector<GeoCoord> line;
        for (int i = 0; i < 100'000; i++) line.push_back({48 + i * 1e-5 + any(random), 11 + any(random)});
        const auto way = GivenWay::of({line});
        QVERIFY(way);
        QCOMPARE(way->line().front(), *from_geo(projection_mg, line.front()));
        QCOMPARE(way->line().back(), *from_geo(projection_mg, line.back()));
    }

    void findsWhereToJoin() {
        const auto way = record({{0, 0}, {0, 1000}, {1000, 1000}, {1000, 0}, {0, 0}});
        /* it begins and ends here */
        QCOMPARE_LT(way->whereToJoin(on_map({0, 0})).at, 1);
        QCOMPARE_LT(way->whereToJoin(on_map({30, 0})).at, 1);
        /* the vehicle is on it already */
        QCOMPARE_LT(std::abs(way->whereToJoin(on_map({20, 600})).at - 600), 1);
        QCOMPARE_LT(std::abs(way->whereToJoin(on_map({20, 600})).distance - 20), 1);
        /* it isn't near, so it begins at the start */
        QCOMPARE(way->whereToJoin(on_map({500, 500})).at, 0);
        QCOMPARE(way->whereToJoin(on_map({-900, 900})).at, 0);

        way->setDone(100);
        /* the end is a bit nearer */
        QCOMPARE_LT(std::abs(way->whereToJoin(on_map({60, 40})).at - 100), 1);
        way->setDone(800);
        /* what was driven already doesn't come again */
        QCOMPARE_LT(std::abs(way->whereToJoin(on_map({20, 600})).at - 800), 1);
        /* it is less way to go on than to go back */
        QCOMPARE_LT(std::abs(way->whereToJoin(on_map({700, 800})).at - 1700), 1);
    }

    /** There is a much faster way to the same place */
    void usesTheSameStreets_data() {
        QTest::addColumn<double>("noise");
        QTest::newRow("planned") << 0.;
        QTest::newRow("recorded") << 6.;
    }
    void usesTheSameStreets() {
        QFETCH(double, noise);
        const Line line{{0, 0}, {0, 1500}, {3000, 1500}, {3000, 100}};
        Trip trip(m_town, car());
        trip.at(Place{0, 0}, 0);
        trip.router.setDestination({on_map({3000, 100}), projection_mg, {}}, false);
        QCOMPARE_LT(trip.router.result()->totalDistance, 3200);

        trip.router.setDestination(end_of(record(line, noise)), false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE_LT(std::abs(route->totalDistance - 5900), 40);
        QCOMPARE(line_length(*route), 0);
        QCOMPARE_LT(farthest(*route, {{0, 700}, {0, 1500}, {1500, 1500}, {3000, 1500}, {3000, 200}}), 2);
        /* each street is there once, the pieces don't matter */
        QCOMPARE(route->segments.size(), 5);
        for (std::size_t i = 1; i < route->segments.size(); i++) {
            QCOMPARE(route->segments[i].coords.front(), route->segments[i - 1].coords.back());
            QCOMPARE_GT(route->segments[i].givenTo, route->segments[i - 1].givenTo);
        }
        /* at the second corner there is nothing to choose */
        QCOMPARE(actions(*route), (std::vector{ManeuverAction::Right, ManeuverAction::Arrive}));
        /* there is nothing to choose */
        QCOMPARE(trip.router.routes().size(), 1);

        trip.drive(line);
        QCOMPARE(trip.routes, 2);
        QCOMPARE_LT(trip.router.state().progress.remainingDistance, 30);
        QCOMPARE(trip.router.destinationReached(), 2);
    }

    void drawsALineWhereThereIsNoStreet() {
        /* over the fields from the West Road to the Dead End */
        const Line line{{0, 100}, {0, 400}, {700, 400}, {1500, 1800}, {1500, 2400}};
        const auto way = record(line, 3);
        Trip trip(m_town, car());
        trip.at(Place{0, 100}, 0);
        trip.router.setDestination(end_of(way), false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        const double fields = 700 + std::hypot(800, 1400);
        QCOMPARE_LT(std::abs(line_length(*route) - fields), 300);
        QCOMPARE_LT(std::abs(route->totalDistance - way->length()), 100);
        QCOMPARE_LT(farthest(*route, {{0, 300}, {350, 400}, {700, 400}, {1100, 1100}, {1500, 2200}}), 15);
        /* the driver has to leave the street */
        QCOMPARE(actions(*route).front(), ManeuverAction::Right);

        int beside = 0;
        trip.drive(line, [&] { beside += !trip.router.state().progress.onRoute; });
        QCOMPARE(trip.routes, 1);
        QCOMPARE_LT(beside, 5);
        QCOMPARE(trip.router.destinationReached(), 2);
    }

    /** Nobody has to turn into a street and out of it again where the way only crosses it */
    void crossesAStreet() {
        for (double x = 700; x < 1300; x += 30) {
            const double slope = x < 1000 ? 0.6 : 1.2;
            Trip trip(openMap({{"Lane", {{x - 900 / slope, -900}, {x + 900 / slope, 900}}}}), car());
            const auto way = record({{0, 0}, {2000, 0}}, 2);
            trip.at(Place{0, 0}, 90);
            trip.router.setDestination(end_of(way), false);
            const std::shared_ptr<const RouteResult> route = trip.router.result();
            QCOMPARE(route->status, RouteStatus::Done);
            QVERIFY2(std::abs(line_length(*route) - route->totalDistance) < 5, qPrintable(QString::number(x)));
            QCOMPARE(actions(*route), std::vector{ManeuverAction::Arrive});
        }
    }

    void goesToTheEndOfARoadAndBack() {
        const Line line{{1000, 1500}, {1500, 1500}, {1500, 2300}, {1500, 1500}, {2500, 1500}};
        const auto way = record(line, 4);
        Trip trip(m_town, car());
        trip.at(Place{1000, 1500}, 90);
        trip.router.setDestination(end_of(way), false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        /* it may turn round some meters earlier */
        QCOMPARE_LT(std::abs(route->totalDistance - 3100), 130);
        QCOMPARE_LT(line_length(*route), 1);
        QCOMPARE(
            actions(*route),
            (std::vector{
                ManeuverAction::Left, ManeuverAction::UTurnRight, ManeuverAction::Left, ManeuverAction::Arrive}));
        trip.drive(line);
        QCOMPARE(trip.router.destinationReached(), 2);
        QCOMPARE_LE(trip.routes, 2);
    }

    /** It ends where it begins, so the vehicle is at the destination from the start on */
    void drivesARoundTrip() {
        const Line line{{100, 0}, {0, 0}, {0, 1500}, {3000, 1500}, {3000, 0}, {100, 0}};
        Trip trip(m_town, car());
        trip.at(Place{100, 0}, 270);
        trip.router.setDestination(end_of(record(line, 4)), false);
        QCOMPARE_LT(std::abs(trip.router.result()->totalDistance - 9000), 60);
        int reached = 0;
        double driven = 0;
        trip.drive(line, [&] {
            driven += 10;
            if (trip.router.destinationReached() && !reached) reached = static_cast<int>(driven);
        });
        QCOMPARE_GT(reached, 8800);
        QCOMPARE(trip.routes, 1);
    }

    /** Back to where the track goes on, and not to its start or to a faster way */
    void comesBackToTheNearestPlaceAhead() {
        const Line line{{0, 0}, {0, 1500}, {3000, 1500}, {3000, 0}};
        const auto way = record(line);
        Trip trip(m_town, car());
        trip.at(Place{0, 0}, 0);
        trip.router.setDestination(end_of(way), false);
        trip.drive({{0, 0}, {0, 750}});
        QCOMPARE(trip.routes, 1);
        QCOMPARE_LT(std::abs(way->done() - 750), 15);

        /* turns off into the lane, which comes back to the North Road */
        trip.drive({{0, 750}, {-800, 750}});
        QCOMPARE_GT(trip.routes, 1);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QVERIFY(route->waypoints.front().way == way);
        QCOMPARE_LT(farthest(*route, {{0, 1500}, {1500, 1500}, {3000, 1500}, {3000, 100}}), 2);
        QCOMPARE_LT(std::abs(way->done() - 750), 40);

        trip.drive({{-800, 750}, {-800, 1500}, {0, 1500}, {3000, 1500}});
        QCOMPARE_LT(std::abs(way->done() - 4500), 15);
        QCOMPARE_LT(std::abs(trip.router.state().progress.remainingDistance - 1500), 20);
    }

    /** Something that is on the way for once: a petrol station */
    void goesOnAfterAnotherStop() {
        const Line line{{0, 0}, {0, 1500}, {3000, 1500}, {3000, 0}};
        const auto way = record(line);
        Trip trip(m_town, car());
        trip.at(Place{0, 0}, 0);
        trip.router.setDestination(end_of(way), false);
        trip.drive({{0, 0}, {0, 600}});
        trip.router.setDestinations({{on_map({-700, 750}), projection_mg, {}}, end_of(way)}, false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE(route->waypoints.size(), 2);
        QCOMPARE_LT(farthest(*route, {{0, 750}, {-700, 750}, {0, 1500}, {3000, 1500}, {3000, 100}}), 2);
        const auto stop = std::ranges::find(route->segments, 1, &RouteSegment::legIndex);
        QVERIFY(stop != route->segments.end());
        QCOMPARE_LT(std::abs(stop->distanceTo - 850), 10);
        QCOMPARE(route->segments.back().legIndex, 1);
        /* the detour can't be calculated beside a given way */
        QVERIFY(!trip.router.plan());
    }

    void beginsAtTheStart() {
        const auto way = record({{1500, 1500}, {3000, 1500}, {3000, 0}});
        Trip trip(m_town, car());
        trip.at(Place{100, 0}, 270);
        trip.router.setDestination(end_of(way), false);
        std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE_LT(farthest(*route, {{0, 700}, {700, 1500}, {1600, 1500}, {3000, 1500}}), 2);
        QCOMPARE(route->segments.front().givenTo, -1);
        QCOMPARE(way->done(), 0);

        /* in the middle of it */
        trip.at(Place{3000, 1000}, 180);
        trip.router.setDestinations({}, false);
        trip.router.setDestination(end_of(way), false);
        route = trip.router.result();
        QCOMPARE_LT(std::abs(route->totalDistance - 1000), 20);
        QCOMPARE_GT(route->segments.front().givenTo, 0);
        /* the wrong direction */
        trip.router.setDestinations({}, false);
        for (int north = 1000; north < 1100; north += 10) trip.at(Place{3000, double(north)}, 0);
        trip.router.setDestination(end_of(way), false);
        QVERIFY(trip.router.result()->startReverse);
    }

    /** The later parts are much nearer, but nobody should miss the first ones because of that */
    void leavesNothingOutAtTheStart() {
        const MapCollection maps = openMap({
            {"Long Road", {{0, 0}, {0, 6000}}},
            {"Long Road", {{0, 6000}, {0, 14000}}},
            {"Side Road", {{0, 6000}, {-2000, 6000}}},
            {"Bypass", {{-2000, 6000}, {-2000, 9000}, {0, 9000}}},
        });
        const auto way = record({{0, 0}, {0, 14000}});
        Trip trip(maps, car());
        trip.at(Place{-1000, 6000}, 90);
        trip.router.setDestination(end_of(way), false);
        std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE_LT(std::abs(route->totalDistance - 1000 - 6000 - 14000), 50);
        /* somebody who was there already goes on where it is best */
        way->setDone(5000);
        trip.router.setDestinations({}, false);
        trip.router.setDestination(end_of(way), false);
        route = trip.router.result();
        QCOMPARE_LT(route->totalDistance, 1000 + 1100 + 9000);

        /* there is no way to the start, it is on an island */
        const auto island = record({{5000, 0}, {5000, 200}, {0, 6500}, {0, 14000}});
        Trip other(openMap({{"Long Road", {{0, 6000}, {0, 14000}}}, {"Island", {{5000, -300}, {5000, 100}}}}), car());
        other.at(Place{0, 6100}, 0);
        other.router.setDestination(end_of(island), false);
        route = other.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE(route->segments.back().coords.back(), island->line().back());
    }

    /** Somebody walks where the map of the car has nothing */
    void needsNoMap() {
        const Line line{{0, 0}, {0, 800}, {600, 900}};
        const auto way = record(line);
        Trip trip({}, car());
        trip.at(Place{0, -50}, 0);
        trip.router.setDestination(end_of(way), false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE_LT(std::abs(route->totalDistance - 50 - way->length()), 5);
        trip.drive({{0, -50}, {0, 800}, {600, 900}});
        QCOMPARE(trip.router.destinationReached(), 2);
        QCOMPARE(trip.routes, 1);
        /* the place next to it is also known if the vehicle is beside it */
        QCOMPARE_LT(trip.router.state().progress.remainingDistance, 10);
    }

    void findsFewStops() {
        const std::vector<Map> maps = m_town.maps(MapUse::Route);
        const auto backend = std::make_shared<GraphRouting>(maps);
        const RouteRequest request{.profile = *car()};
        const auto route = [&](const PointList &stops, Place start) {
            RouteRequest all = request;
            all.start.point = on_map(start);
            for (const Point2i &stop : stops) all.waypoints.push_back({.point = stop});
            return backend->calculate({.request = all}, nullptr).route;
        };
        /* the fastest way needs none */
        PointList stops = find_stops_on_way(backend, request, *record({{0, 0}, {3000, 0}}, 5), 25, nullptr);
        QCOMPARE(stops.size(), 1);
        const Line line{{0, 0}, {0, 1500}, {3000, 1500}, {3000, 100}};
        stops = find_stops_on_way(backend, request, *record(line), 25, nullptr);
        QCOMPARE_LE(stops.size(), 3);
        QCOMPARE(stops.back(), on_map(line.back()));
        QCOMPARE_LT(std::abs(route(stops, {0, 0}).totalDistance - 5900), 10);
        /* where there is no street, it goes around */
        stops = find_stops_on_way(
            backend, request, *record({{0, 0}, {0, 400}, {700, 400}, {1500, 1800}, {1500, 2400}}), 25, nullptr);
        QCOMPARE_LE(stops.size(), 4);
        QCOMPARE(route(stops, {0, 0}).status, RouteStatus::Done);
        /* not more than wanted, and the end is always one of them */
        stops = find_stops_on_way(backend, request, *record(line), 1, nullptr);
        QCOMPARE(stops, PointList{on_map(line.back())});
    }

    /** Navit has chosen them, so the driver can't do anything about a stop without a route */
    void hasNoStopsBesideTheMap() {
        const RouteRequest request{.profile = *car()};
        const Line line{{0, 0}, {0, 1500}, {3000, 1500}, {3000, 100}};
        const auto way = record(line);
        const PointList all =
            find_stops_on_way(std::make_shared<GraphRouting>(m_town.maps(MapUse::Route)), request, *way, 25, nullptr);
        QCOMPARE_GE(all.size(), 2);
        /* the first one is in the middle of something that doesn't belong to the area */
        const Point2i first = all.front();
        for (const double size : {20., 200., 2000.}) {
            const auto isInArea = [&](const GeoCoord &place) {
                const Point2i point = *from_geo(projection_mg, place);
                return map_distance(projection_mg, point, first) > size || point == way->line().back();
            };
            const auto backend = std::make_shared<StreetsOfAnArea>(m_town.maps(MapUse::Route), isInArea);
            const PointList stops = find_stops_on_way(backend, request, *way, 25, nullptr);
            QCOMPARE(stops.back(), way->line().back());
            QCOMPARE_LE(stops.size(), all.size() + 2);
            if (size < 2000) QCOMPARE_GE(stops.size(), 2);
            for (const Point2i &stop : stops) QVERIFY(isInArea(to_geo(projection_mg, stop)));
        }
    }

    /** Lines between a few points in a file, which are a hundred kilometers long and only cross the streets */
    void looksForStreetsQuickly() {
        std::vector<Street> streets;
        for (int i = 0; i < 40; i++) {
            const double north = 500 + 2000. * i;
            streets.push_back({"Street " + QByteArray::number(i), {{-3000, north}, {3000, north + 300}}});
        }
        streets.push_back({"Main Road", {{0, 90'000}, {0, 92'000}}});
        const RouteRequest request{.profile = *car()};
        const auto backend = std::make_shared<GraphRouting>(openMap(streets).maps(MapUse::Route));
        const PointList stops = find_stops_on_way(backend, request, *record({{0, 0}, {0, 92'000}}), 25, nullptr);
        QCOMPARE(stops.back(), on_map({0, 92'000}));
        QCOMPARE_LE(stops.size(), 3);
    }

    /** The one who has recorded it has stood somewhere for some time, and the receiver was wrong */
    void isNotConfusedByABreak() {
        std::mt19937 random(3);
        std::normal_distribution<double> normal(0, 6);
        std::vector<GeoCoord> line;
        const auto add = [&](Place place) { line.push_back(to_geo(projection_mg, on_map(place))); };
        for (int north = 0; north <= 700; north += 10) add({0, double(north)});
        for (int i = 0; i < 300; i++) add({normal(random), 700 + normal(random)});
        for (int north = 700; north <= 1500; north += 10) add({0, double(north)});
        for (int east = 0; east <= 1000; east += 10) add({double(east), 1500});
        const auto way = GivenWay::of({line});
        QVERIFY(way);
        QCOMPARE_GT(way->length(), 3000);
        Trip trip(m_town, car());
        trip.at(Place{0, 0}, 0);
        trip.router.setDestination(end_of(way), false);
        const std::shared_ptr<const RouteResult> route = trip.router.result();
        QCOMPARE_LT(std::abs(route->totalDistance - 2500), 100);
        QCOMPARE_LT(line_length(*route), 1);
    }

    void canBeCanceled() {
        const std::atomic<bool> canceled = true;
        const auto way = record({{0, 0}, {0, 1500}, {3000, 1500}});
        const auto backend = std::make_shared<GraphRouting>(m_town.maps(MapUse::Route));
        RouteRequest request{.profile = *car()};
        request.start.point = on_map({0, 0});
        request.waypoints = {end_of(way)};
        QVERIFY(calculate_with_given_ways(backend, {.request = request}, &canceled).route.segments.empty());
        find_stops_on_way(backend, request, *way, 25, &canceled);
    }
};

QTEST_GUILESS_MAIN(TestGivenWay)
#include "testGivenWay.moc"
