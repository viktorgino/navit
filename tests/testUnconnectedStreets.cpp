#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/route_solver.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "core/water_areas.h"
#include "street_network.h"

namespace {

/** In meters from a place in Bavaria */
struct Place {
    double east;
    double north;
};

Point2i on_map(Place place) {
    const double lat = 48.1, meters = 111195;
    return *from_geo(
        projection_mg,
        {lat + place.north / meters, 11.5 + place.east / meters / std::cos(lat * std::numbers::pi / 180)});
}

}  // namespace

/** Routes from and to places that are next to a street without a connection to the other ones */
class TestUnconnectedStreets : public QObject {
    Q_OBJECT

    VehicleProfile m_car;

    /** A road to the east with a crossing at each kilometer, there is a street to the north and to the south */
    static std::shared_ptr<StreetNetwork> town() {
        auto map = std::make_shared<StreetNetwork>();
        for (int i = 0; i < 5; ++i) {
            const double east = i * 1000.0;
            add(*map, {{east, 0}, {east + 1000, 0}});
            add(*map, {{east, 0}, {east, 800}});
            add(*map, {{east, 0}, {east, -800}});
        }
        return map;
    }
    static int add(StreetNetwork &map, const std::vector<Place> &line, int flags = AF_ALL, ItemType type = type_none) {
        StreetNetwork::Street street{.flags = flags};
        if (type != type_none) street.type = type;
        for (const Place &place : line) street.coords.push_back(on_map(place));
        return map.add(street);
    }

    RouteRequest request(const std::vector<Place> &places) const {
        RouteRequest ret;
        ret.profile = m_car;
        ret.start.point = on_map(places.front());
        for (std::size_t i = 1; i < places.size(); ++i) ret.waypoints.push_back({on_map(places[i]), projection_mg, {}});
        return ret;
    }
    static RouteSolver::Solution solve(const std::shared_ptr<StreetNetwork> &map, const RouteRequest &request) {
        return RouteSolver(RouteGraph::build({Map(map, {})}, request), request).solve();
    }
    /** Wait for the calculation. Other than without a thread, the graph is only made again if that is necessary. */
    static void finish(Router &router) {
        while (router.isRunning()) {
            router.waitForIdle();
            QCoreApplication::processEvents();
        }
    }
    static bool isNear(Point2i p, Place place) { return map_distance(projection_mg, p, on_map(place)) < 2; }
    static bool startsAt(const RouteResult &route, Place place) {
        return !route.segments.empty() && isNear(route.segments.front().coords.front(), place);
    }
    /** @param leg The route to this waypoint */
    static bool endsAt(const RouteResult &route, Place place, int leg = 0) {
        const auto last =
            std::ranges::find(route.segments.rbegin(), route.segments.rend(), leg, &RouteSegment::legIndex);
        return last != route.segments.rend() && isNear(last->coords.back(), place);
    }

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        m_car = VehicleProfile::fromConfig(config).front();
        QCOMPARE(m_car.name, "car");
    }

    void leavesOutTheStreetsOfACarPark() {
        const auto map = town();
        const Place park{500, 100}, other{3500, -150};
        /* without the car parks it is the closest street, they don't change anything for places beside it */
        RouteSolver::Solution route = solve(map, request({park, other}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(!route.otherStart && startsAt(route.route, {500, 0}) && endsAt(route.route, {3500, 0}));
        const int length = route.route.totalDistance;

        add(*map, {{450, 90}, {550, 90}});
        add(*map, {{550, 90}, {550, 120}});
        add(*map, {{3480, -140}, {3520, -140}});
        for (const std::vector<Place> &places : {std::vector<Place>{park, other}, {other, park}}) {
            route = solve(map, request(places));
            QCOMPARE(route.route.status, RouteStatus::Done);
            QVERIFY(route.otherStart);
            QVERIFY(startsAt(route.route, {places[0].east, 0}) && endsAt(route.route, {places[1].east, 0}));
            QCOMPARE(route.route.totalDistance, length);
        }
        /* what the driver has chosen is still known */
        QCOMPARE(route.route.startPos, on_map(other));
        QCOMPARE(route.route.waypoints.front().point, on_map(park));

        /* one that is connected is used, although it is as short */
        add(*map, {{450, 90}, {0, 0}});
        route = solve(map, request({park, {500, -10}}));
        QVERIFY(!route.otherStart && startsAt(route.route, {500, 90}));
    }

    /** There is a way there, but not back */
    void usesStreetsInTheRightDirection() {
        const auto map = town();
        add(*map, {{500, 100}, {1000, 100}}, AF_ALL | AF_ONEWAY);
        add(*map, {{1000, 100}, {1000, 0}}, AF_ALL | AF_ONEWAY);
        const Place onlyOut{500, 110}, onlyIn{2500, 110}, somewhere{3500, 10};
        add(*map, {{2000, 0}, {2000, 100}}, AF_ALL | AF_ONEWAY);
        add(*map, {{2000, 100}, {2500, 100}}, AF_ALL | AF_ONEWAY);

        RouteSolver::Solution route = solve(map, request({onlyOut, somewhere}));
        QVERIFY(!route.otherStart && startsAt(route.route, {500, 100}));
        route = solve(map, request({somewhere, onlyOut}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(endsAt(route.route, {500, 0}));

        route = solve(map, request({somewhere, onlyIn}));
        QVERIFY(endsAt(route.route, {2500, 100}));
        route = solve(map, request({onlyIn, somewhere}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(route.otherStart && startsAt(route.route, {2500, 0}));

        /* a stop needs both */
        for (const Place &stop : {onlyOut, onlyIn}) {
            route = solve(map, request({somewhere, stop, {4500, 10}}));
            QCOMPARE(route.route.status, RouteStatus::Done);
            QVERIFY(!route.otherStart && endsAt(route.route, {stop.east, 0}, 0) && endsAt(route.route, {4500, 0}, 1));
        }
    }

    /** Nobody may turn into this street, and it has no other end */
    void knowsTurnRestrictions() {
        const auto map = town();
        add(*map, {{1000, 800}, {1500, 800}});
        const auto forbid = [&](Place from, Place via, Place to) {
            add(*map, {from, via, to}, AF_ALL, type_street_turn_restriction_no);
        };
        const Place start{3500, 10}, end{1400, 790};
        QVERIFY(endsAt(solve(map, request({start, end})).route, {1400, 800}));
        forbid({1000, 0}, {1000, 800}, {1500, 800});
        const RouteSolver::Solution route = solve(map, request({start, end}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(endsAt(route.route, {1000, 790}));
        /* the way back is allowed */
        QVERIFY(startsAt(solve(map, request({end, start})).route, {1400, 800}));
    }

    void staysOnAnUnconnectedPart() {
        const auto map = town();
        add(*map, {{400, 90}, {500, 90}});
        add(*map, {{500, 90}, {600, 90}});
        /* the whole way is there */
        RouteSolver::Solution route = solve(map, request({{420, 100}, {580, 100}}));
        QVERIFY(!route.otherStart && startsAt(route.route, {420, 90}) && endsAt(route.route, {580, 90}));
        route = solve(map, request({{420, 100}, {480, 100}}));
        QVERIFY(!route.otherStart && startsAt(route.route, {420, 90}) && endsAt(route.route, {480, 90}));
        /* the last place isn't, so that the first ones have to follow */
        route = solve(map, request({{420, 100}, {580, 100}, {3500, 10}}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(route.otherStart && startsAt(route.route, {420, 0}));
        QVERIFY(endsAt(route.route, {580, 0}, 0) && endsAt(route.route, {3500, 0}, 1));
    }

    void hasNoRouteToAnIsland() {
        const auto map = town();
        const Place start{500, 10};
        /* small, but far away */
        add(*map, {{2000, 2500}, {2200, 2500}});
        QCOMPARE(solve(map, request({start, {2100, 2500}})).route.status, RouteStatus::NotFound);
        QCOMPARE(solve(map, request({{2100, 2500}, start})).route.status, RouteStatus::NotFound);
        QCOMPARE(solve(map, request({{2100, 2510}, {2150, 2510}})).route.status, RouteStatus::Done);
        /* near the other streets, but it is a village */
        for (int i = 0; i < 6; ++i) {
            add(*map, {{500 + i * 200.0, 1300}, {700 + i * 200.0, 1300}});
            add(*map, {{500 + i * 200.0, 1300}, {500 + i * 200.0, 1500}});
        }
        QCOMPARE(solve(map, request({start, {900, 1310}})).route.status, RouteStatus::NotFound);
        QCOMPARE(solve(map, request({{900, 1310}, start})).route.status, RouteStatus::NotFound);
        /* with a ferry */
        add(*map, {{1000, 800}, {900, 1300}}, AF_ALL, type_ferry);
        QCOMPARE(solve(map, request({start, {900, 1310}})).route.status, RouteStatus::Done);
    }

    void findsTheWater() {
        const auto map = std::make_shared<StreetNetwork>();
        /* a lake that goes on in another area, a ditch, and a coast at the end of a river */
        add(*map, {{100, -100}, {200, -100}, {200, 100}, {100, 100}, {100, -100}}, AF_ALL, type_poly_water);
        add(*map, {{201, -100}, {300, -100}, {300, 100}, {201, 100}}, AF_ALL, type_poly_water);
        add(*map, {{400, -100}, {404, -100}, {404, 100}, {400, 100}}, AF_ALL, type_poly_water);
        add(*map, {{500, -100}, {600, 0}, {500, 100}}, AF_ALL, type_water_line);
        const Point2i a = on_map({-900, -900}), b = on_map({900, 900});
        const WaterAreas water({Map(map, {})}, {a.x, a.y, b.x, b.y}, projection_mg);
        const auto isBetween = [&](Place from, Place to) { return water.isBetween(on_map(from), on_map(to)); };
        QVERIFY(isBetween({0, 0}, {350, 0}) && isBetween({350, 0}, {0, 0}));
        QVERIFY(isBetween({0, 0}, {250, 0}));
        QVERIFY(!isBetween({0, 0}, {90, 0}) && !isBetween({0, 0}, {0, 90}) && !isBetween({0, 0}, {0, 0}));
        QVERIFY(!isBetween({0, 110}, {350, 110}));
        QVERIFY(!isBetween({350, 0}, {450, 0}));
        /* from a pier to the land */
        QVERIFY(!isBetween({150, 0}, {350, 0}) && !isBetween({150, 0}, {250, 0}));
        /* the sea is in the east */
        QVERIFY(isBetween({560, 0}, {650, 0}) && !isBetween({650, 0}, {560, 0}));
        QVERIFY(!isBetween({450, 0}, {550, 0}) && !isBetween({650, 0}, {700, 0}));
    }

    void doesNotEndOnAFerryOrAMotorway() {
        const auto map = town();
        /* they pass the place, but nobody can get there from them */
        add(*map, {{-9000, 900}, {9000, 900}}, AF_ALL, type_ferry);
        add(*map, {{500, 700}, {600, 700}});
        const int motorway = add(*map, {{0, 0}, {500, 650}, {5000, 650}, {5000, 0}}, AF_ALL, type_highway_land);
        for (const Place &place : {Place{550, 890}, {550, 710}}) {
            const RouteSolver::Solution route = solve(map, request({{3500, 10}, place}));
            QCOMPARE(route.route.status, RouteStatus::Done);
            QVERIFY(endsAt(route.route, {1000, place.north == 890 ? 800 : place.north}));
            QVERIFY(route.route.segments.back().item.id_lo != motorway);
        }
    }

    /** The only way to a street is closed */
    void knowsTheTraffic() {
        const auto map = town();
        const int entry = add(*map, {{500, 0}, {500, 100}});
        add(*map, {{1000, 0}, {500, 0}});
        add(*map, {{500, 100}, {600, 100}});
        RouteRequest way = request({{3500, 10}, {600, 110}});
        QVERIFY(endsAt(solve(map, way).route, {600, 100}));
        way.penalties = {{.item = {type_street_3_city, 0, entry, map.get()}, .closed = true}};
        const RouteSolver::Solution route = solve(map, way);
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(endsAt(route.route, {600, 0}));
    }

    /**
     * Each route is the same as if the unconnected streets weren't in the map
     */
    void findsTheClosestStreets() {
        int other = 0, usual = 0;
        for (unsigned seed = 1; seed <= 5; ++seed) {
            const auto map = StreetNetwork::random(seed, 25, 700);
            const auto complete = StreetNetwork::random(seed, 25, 700);
            std::mt19937 random(seed);
            const auto number = [&](int min, int max) { return std::uniform_int_distribution<int>(min, max)(random); };
            const int streets = static_cast<int>(map->streets().size());
            std::vector<Point2i> places;
            for (int i = 0; i < 150; ++i) {
                const int street = number(0, streets * 9 / 10);
                /* other places aren't moved to them */
                const ItemType type = map->streets()[street].type;
                if (road_kinds(type, 0) & (RoadKind::Motorway | RoadKind::Ferry)) continue;
                Point2i p = map->middle(street);
                p.x += number(20, 60), p.y += number(20, 60);
                places.push_back(p);
                if (i % 3 == 0) continue;
                /* one or two streets, sometimes with one-way traffic */
                const Point2i a{p.x - 15, p.y + 1}, b{p.x + 15, p.y + 1}, c{p.x + 15, p.y + 16};
                complete->add({.coords = {a, b}, .flags = number(0, 3) ? AF_ALL : AF_ALL | AF_ONEWAY});
                if (number(0, 1)) complete->add({.coords = {b, c}});
            }
            for (int i = 0; i < 100; ++i) {
                RouteRequest way;
                way.profile = m_car;
                way.profile.route_depth = "18:100%";
                const auto any = [&] { return places[number(0, static_cast<int>(places.size()) - 1)]; };
                way.start.point = any();
                for (int stops = number(1, 3); stops > 0; --stops) way.waypoints.push_back({any(), projection_mg, {}});
                const std::vector<Point2i> points = way.points();
                if (std::ranges::adjacent_find(points) != points.end()) continue;

                const RouteResult expected = solve(map, way).route;
                if (expected.status != RouteStatus::Done) continue;
                const RouteSolver::Solution found = solve(complete, way);
                QCOMPARE(found.route.status, RouteStatus::Done);
                QCOMPARE(found.route.cost, expected.cost);
                QCOMPARE(found.route.segments.size(), expected.segments.size());
                for (std::size_t s = 0; s < expected.segments.size(); ++s)
                    QCOMPARE(found.route.segments[s].coords, expected.segments[s].coords);
                ++(found.otherStart ? other : usual);
            }
        }
        QVERIFY2(other > 100 && usual > 50, QByteArray::number(other) + ' ' + QByteArray::number(usual));
    }

    /** The vehicle is where it is, only the route begins somewhere else */
    void drivesAwayFromAPrivateRoad() {
        const auto map = town();
        const MapSet maps({Map(map, {})});
        add(*map, {{500, 150}, {950, 150}, {950, 600}});
        Router router;
        router.setMapSet(maps);
        router.setProfile(&m_car);
        Tracking tracking;
        tracking.setMapSet(maps);
        tracking.setProfile(&m_car);
        tracking.setRouter(&router);
        int routes = 0;
        connect(&router, &Router::routeChanged, &router, [&] { ++routes; });
        const auto drive = [&](Place place, double heading) {
            tracking.update(
                {.coord = to_geo(projection_mg, on_map(place)), .speed = 20, .direction = heading, .valid = true});
            router.setPositionFromTracking(tracking.current());
            finish(router);
        };

        drive({510, 150}, 90);
        QVERIFY(tracking.current().matchedItem);
        QVERIFY(isNear(tracking.current().snappedMapCoord, {510, 150}));
        router.setDestination({on_map({3500, 10}), projection_mg, {}});
        finish(router);
        QVERIFY(startsAt(*router.result(), {510, 0}));
        /* it isn't known how the vehicle gets there */
        QVERIFY(!router.result()->startReverse && !router.state().progress.onRoute);
        QCOMPARE(routes, 1);
        const std::shared_ptr<const RouteGraph> graph = router.graph();

        /* beside the route, there is nothing new to say */
        for (int east = 515; east <= 950; east += 5) drive({double(east), 150}, 90);
        QVERIFY(isNear(tracking.current().snappedMapCoord, {950, 150}));
        QCOMPARE(routes, 1);
        /* away from it, but the map isn't read again */
        for (int north = 155; north <= 600; north += 5) drive({950, double(north)}, 0);
        QVERIFY(isNear(tracking.current().snappedMapCoord, {950, 600}));
        const std::shared_ptr<const RouteResult> route = router.result();
        QVERIFY2(routes > 1 && routes <= 10, QByteArray::number(routes));
        QVERIFY(std::abs(route->segments.front().coords.front().x - on_map({1000, 0}).x) <= 1);
        QCOMPARE(router.graph(), graph);

        drive({975, 600}, 90);
        for (int north = 600; north > 0; north -= 10) drive({1000, double(north)}, 180);
        for (int east = 1005; east <= 1200; east += 10) drive({double(east), 0}, 90);
        QVERIFY(router.state().progress.onRoute);
        QCOMPARE(router.result(), route);
        QCOMPARE(router.graph(), graph);
        QCOMPARE(router.destinationReached(), 0);
        QVERIFY(std::abs(router.state().progress.remainingDistance - 2305) < 15);
    }

    /** The driver would look for the place beside the street */
    void tellsHowFarThePlaceIs() {
        const auto map = town();
        add(*map, {{2450, 300}, {2550, 300}});
        Router router;
        Navigation navigation;
        navigation.setRouter(&router);
        QStringList spoken;
        connect(&navigation, &Navigation::announceRequested, this, [&](const QString &text) { spoken << text; });
        router.setMapSet(MapSet({Map(map, {})}));
        router.setProfile(&m_car);
        router.setPosition(on_map({500, 10}), projection_mg, false);
        const auto texts = [&](Place stop, Place destination) {
            router.setDestinations(
                {{on_map(stop), projection_mg, {}}, {on_map(destination), projection_mg, {}}}, false);
            QStringList ret;
            for (const Maneuver &maneuver : navigation.maneuvers()) ret << maneuver.shortText;
            return ret;
        };
        QCOMPARE(
            texts({1500, 90}, {2500, 90}),
            QStringList({"You have reached your waypoint", "You have reached your destination"}));
        QCOMPARE(
            texts({1500, 160}, {2500, 310}),
            QStringList(
                {"The route passes 160 meters from your waypoint", "The route ends 300 meters from your destination"}));
        QCOMPARE(navigation.maneuvers().last().longText, "In 2.0 km, the route ends 300 meters from your destination");
        for (int east = 500; east <= 2490; east += 10)
            router.setPosition(on_map({double(east), 0}), projection_mg, false);
        QCOMPARE(spoken.last(), "The route ends 300 meters from your destination");
        navigation.setImperial(true);
        QCOMPARE(navigation.maneuvers().last().shortText, "The route ends 1020 feet from your destination");
    }

    /** The small streets around the vehicle aren't in the graph any more, so that the only one seems to be unconnected
     */
    void readsTheStreetsAroundTheVehicle() {
        const auto map = town();
        const double far = 20000;
        add(*map, {{5000, 0}, {far, 0}}, AF_ALL, type_street_4_land);
        /* what connects the short street isn't in the graph if the vehicle starts in the town */
        add(*map, {{far, 10}, {far, 200}});
        const auto small = [&](const std::vector<Place> &line) {
            StreetNetwork::Street street{.order = 18};
            for (const Place &place : line) street.coords.push_back(on_map(place));
            map->add(street);
        };
        small({{far, 0}, {far, 10}});

        Router router;
        router.setMapSet(MapSet({Map(map, {})}));
        router.setProfile(&m_car);
        router.setPosition(on_map({100, 10}), projection_mg, false);
        router.setDestination({on_map({3500, 10}), projection_mg, {}});
        finish(router);
        const std::shared_ptr<const RouteGraph> graph = router.graph();
        QVERIFY(graph->isDetailed(on_map({100, 10})) && graph->isDetailed(on_map({3500, 10})));
        QVERIFY(!graph->isDetailed(on_map({far, 100})));

        router.setPosition(on_map({far, 100}), projection_mg);
        finish(router);
        QCOMPARE(router.result()->status, RouteStatus::Done);
        QVERIFY(startsAt(*router.result(), {far, 100}));
    }
};

QTEST_GUILESS_MAIN(TestUnconnectedStreets)
#include "testUnconnectedStreets.moc"
