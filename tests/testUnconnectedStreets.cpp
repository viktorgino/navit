#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/graph_routing.h"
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

/** Routes from and to places where the closest street isn't the right one, mostly because it has no connection to the
 * other ones */
class TestUnconnectedStreets : public QObject {
    Q_OBJECT

    VehicleProfile m_car, m_bike;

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
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
            if (profile.name == "bike") m_bike = profile;
        }
        QVERIFY(!m_car.roads.empty() && !m_bike.roads.empty());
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

    /** The streets of the vehicle are a small part, too, but that is no reason to begin somewhere else */
    void choosesTheStreetsTogether_data() {
        QTest::addColumn<double>("length");
        QTest::newRow("small network") << 900.0;
        QTest::newRow("larger network") << 3000.0;
        QTest::newRow("large network") << 6000.0;
    }
    void choosesTheStreetsTogether() {
        QFETCH(double, length);
        const auto map = std::make_shared<StreetNetwork>();
        add(*map, {{0, 0}, {length, 0}});
        add(*map, {{length, 0}, {2 * length, 0}});
        add(*map, {{100, 50}, {130, 50}});
        add(*map, {{700, 50}, {730, 50}});
        const Place street{300, 5}, park{715, 55}, inPark{725, 55}, otherPark{115, 55};
        const auto check = [&](const std::vector<Place> &places, const std::vector<Place> &expected) {
            const RouteSolver::Solution way = solve(map, request(places));
            bool ret = way.route.status == RouteStatus::Done && startsAt(way.route, expected.front());
            for (std::size_t i = 1; i < expected.size(); ++i)
                ret &= endsAt(way.route, expected[i], static_cast<int>(i) - 1);
            return ret && way.otherStart == (places.front().north > 50);
        };
        QVERIFY(check({street, park}, {{300, 0}, {715, 0}}));
        QVERIFY(check({park, street}, {{715, 0}, {300, 0}}));
        QVERIFY(check({otherPark, park}, {{115, 0}, {715, 0}}));
        QVERIFY(check({street, park, inPark}, {{300, 0}, {715, 0}, {725, 0}}));
        QVERIFY(check({otherPark, street, park}, {{115, 0}, {300, 0}, {715, 0}}));
        /* the next car park is closer than the road */
        add(*map, {{800, 110}, {830, 110}});
        add(*map, {{900, 110}, {930, 110}});
        QVERIFY(check({{820, 112}, {925, 112}}, {{820, 0}, {925, 0}}));
    }

    /** Two parts of nearly the same size, none of them is the right one */
    void knowsPartsOfTheSameSize() {
        const auto networks = [](double length) {
            auto map = std::make_shared<StreetNetwork>();
            add(*map, {{0, 0}, {length, 0}});
            add(*map, {{length, 0}, {length, -500}});
            add(*map, {{0, 200}, {length, 200}});
            add(*map, {{length, 200}, {length, 690}});
            return map;
        };
        const Place south{500, 10}, north{2500, 190};
        /* the destination is moved, the vehicle is where it is */
        const std::shared_ptr<StreetNetwork> small = networks(4000);
        RouteSolver::Solution route = solve(small, request({south, north}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(!route.otherStart && startsAt(route.route, {500, 0}) && endsAt(route.route, {2500, 0}));
        /* nobody has to leave his street for a smaller part, so it is the vehicle now */
        route = solve(small, request({north, south}));
        QCOMPARE(route.route.status, RouteStatus::Done);
        QVERIFY(route.otherStart && startsAt(route.route, {2500, 0}) && endsAt(route.route, {500, 0}));
        /* it isn't certain that there is no way for larger parts, so nothing is moved */
        const std::shared_ptr<StreetNetwork> large = networks(RouteSolver::max_part_length);
        QCOMPARE(solve(large, request({south, north})).route.status, RouteStatus::NotFound);
        QCOMPARE(solve(large, request({north, south})).route.status, RouteStatus::NotFound);
    }

    void hasNoRouteToAnIsland() {
        const auto map = town();
        const Place start{1500, 10}, island{1200, 1210};
        const auto isFound = [&](Place from, Place to) {
            const RouteResult there = solve(map, request({from, to})).route,
                              back = solve(map, request({to, from})).route;
            /* both ways are the same */
            Q_ASSERT(there.status == back.status);
            return there.status == RouteStatus::Done;
        };
        /* too far away for a car park */
        add(*map, {{2000, 2500}, {2200, 2500}});
        QVERIFY(!isFound(start, {2100, 2500}));
        QCOMPARE(solve(map, request({{2100, 2510}, {2150, 2510}})).route.status, RouteStatus::Done);
        /* 400 m from the next street */
        add(*map, {{1100, 1200}, {1300, 1200}});
        QVERIFY(isFound(start, island));
        /* the land is on the left of a coast */
        add(*map, {{9000, 900}, {-9000, 900}}, AF_ALL, type_water_line);
        QVERIFY(isFound(start, island));
        add(*map, {{-9000, 1100}, {9000, 1100}}, AF_ALL, type_water_line);
        QVERIFY(!isFound(start, island));
        QCOMPARE(solve(map, request({{1110, 1210}, {1290, 1210}})).route.status, RouteStatus::Done);
        add(*map, {{1000, 800}, {1100, 1200}}, AF_ALL, type_ferry);
        QVERIFY(isFound(start, island));
    }

    /** The street on the other side of a river is closer, but nobody gets across */
    void staysOnItsSideOfTheWater() {
        const auto map = town();
        add(*map, {{1400, 150}, {1450, 150}});
        const Place start{3500, 10}, end{1420, 160};
        QVERIFY(endsAt(solve(map, request({start, end})).route, {1420, 0}));
        add(*map, {{-900, 50}, {1900, 50}, {1900, 100}, {-900, 100}}, AF_ALL, type_poly_water);
        const RouteResult route = solve(map, request({start, end})).route;
        QCOMPARE(route.status, RouteStatus::Done);
        QVERIFY(endsAt(route, {1000, 160}));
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

    /** The position can be on a street of a map package while the route is calculated on another map */
    void startsAlongTheStreetOfAnotherMap() {
        const auto map = std::make_shared<StreetNetwork>();
        /* the two sides of a road, and a way around that connects them */
        add(*map, {{0, 0}, {2000, 0}}, AF_ALL | AF_ONEWAY);
        add(*map, {{2000, 8}, {0, 8}}, AF_ALL | AF_ONEWAY);
        for (const double east : {0.0, 2000.0}) {
            add(*map, {{east, 0}, {east, 8}});
            add(*map, {{east, 8}, {east, 500}});
        }
        add(*map, {{0, 500}, {2000, 500}});
        const auto lengthTo = [&](double heading, Place start, Place to) {
            RouteRequest way = request({start, to});
            way.profile.turn_around_penalty = 100000;
            way.start.street = ItemRef{type_street_3_city, 0, 5, StreetNetwork().id()};
            way.start.streetDirection = heading < 180 ? -1 : 1; /* its line leads to the west */
            way.start.heading = heading;
            return solve(map, way).route.totalDistance;
        };
        /* the other side is closer */
        QVERIFY(std::abs(lengthTo(90, {1000, 5}, {1500, -5}) - 500) < 5);
        QVERIFY(std::abs(lengthTo(270, {1000, 3}, {500, 13}) - 500) < 5);
        /* on the same street, where only the heading tells the direction */
        QVERIFY(std::abs(lengthTo(90, {1000, 499}, {1500, 501}) - 500) < 5);
        QVERIFY(lengthTo(270, {1000, 499}, {1500, 501}) > 2000);
        /* at a junction it is the one with the direction of the vehicle, the turn isn't allowed from the other one */
        add(*map, {{2000, 500}, {2600, 500}});
        add(*map, {{2000, 500}, {2600, 800}});
        add(*map, {{2600, 800}, {2600, 500}});
        add(*map, {{2600, 800}, {2000, 500}, {0, 500}}, AF_ALL, type_street_turn_restriction_no);
        QVERIFY(std::abs(lengthTo(270, {2000, 500}, {1500, 501}) - 500) < 5);
        QVERIFY(lengthTo(243, {2000, 500}, {1500, 501}) > 1000);
        /* a street that leads there but is too far away doesn't count */
        QVERIFY(std::abs(lengthTo(90, {-1, 250}, {500, 501}) - 750) < 5);
    }

    /** It is always better than no route */
    void usesAStreetToAvoidIfNecessary() {
        for (const auto &[kind, type, flags] :
             {std::tuple(RoadKind::Toll, type_street_4_land, AF_ALL | AF_TOLL),
              std::tuple(RoadKind::Motorway, type_highway_land, AF_ALL)}) {
            const auto map = town();
            add(*map, {{5000, 0}, {8000, 0}}, flags, type);
            RouteRequest way = request({{500, 5}, {7500, 10}});
            const RouteSolver::Solution free = solve(map, way);
            QVERIFY(endsAt(free.route, {7500, 0}));
            way.options.avoid = kind;
            QVERIFY(endsAt(solve(map, way).route, {7500, 0}));
            /* it is closer than 100 m, but it isn't connected */
            add(*map, {{7480, 60}, {7520, 60}});
            const RouteSolver::Solution route = solve(map, way);
            QCOMPARE(route.route.status, RouteStatus::Done);
            QVERIFY(endsAt(route.route, {7500, 0}));
            QCOMPARE(route.route.totalDistance, free.route.totalDistance);
            /* but another one is still better, if it isn't too far away */
            add(*map, {{5000, 0}, {5000, 90}});
            add(*map, {{5000, 90}, {8000, 90}});
            QVERIFY(endsAt(solve(map, way).route, {7500, 90}));
        }
    }

    /** The only entry of a car park is closed for one vehicle, but not for the other one */
    void knowsTheVehicle() {
        const auto map = town();
        add(*map, {{1500, 100}, {1500, 0}}, AF_ALL & ~AF_MOTORIZED_FAST);
        add(*map, {{1000, 0}, {1500, 0}});
        add(*map, {{1500, 100}, {1600, 100}});
        for (const VehicleProfile &profile : {m_car, m_bike}) {
            const bool isBike = profile.name == "bike";
            RouteRequest way = request({{3500, 10}, {1600, 110}});
            way.profile = profile;
            RouteSolver::Solution route = solve(map, way);
            QCOMPARE(route.route.status, RouteStatus::Done);
            QVERIFY(endsAt(route.route, {1600, isBike ? 100.0 : 0.0}));
            std::swap(way.start.point, way.waypoints.front().point);
            route = solve(map, way);
            QCOMPARE(route.route.status, RouteStatus::Done);
            QCOMPARE(route.otherStart, !isBike);
            QVERIFY(startsAt(route.route, {1600, isBike ? 100.0 : 0.0}));
        }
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
        way.penalties = {{.item = {type_street_3_city, 0, entry, map->id()}, .closed = true}};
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
        const MapCollection maps({Map(map, {})});
        add(*map, {{500, 150}, {950, 150}, {950, 600}});
        Router router;
        router.setMaps(maps);
        router.setProfile(&m_car);
        Tracking tracking;
        tracking.setMaps(maps);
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

        /* beside the route, there is nothing new to say */
        for (int east = 515; east <= 950; east += 5) drive({double(east), 150}, 90);
        QVERIFY(isNear(tracking.current().snappedMapCoord, {950, 150}));
        QCOMPARE(routes, 1);
        /* away from it */
        for (int north = 155; north <= 600; north += 5) drive({950, double(north)}, 0);
        QVERIFY(isNear(tracking.current().snappedMapCoord, {950, 600}));
        QVERIFY2(routes > 1 && routes <= 3, QByteArray::number(routes));
        QVERIFY(std::abs(router.result()->segments.front().coords.front().x - on_map({1000, 0}).x) <= 1);

        /* the last route began farther ahead, there is one from here as soon as the vehicle is on the street */
        routes = 0;
        drive({975, 600}, 90);
        for (int north = 600; north > 540; north -= 10) drive({1000, double(north)}, 180);
        QCOMPARE(routes, 1);
        QVERIFY(router.state().progress.onRoute);
        const std::shared_ptr<const RouteResult> route = router.result();
        for (int north = 540; north > 0; north -= 10) drive({1000, double(north)}, 180);
        for (int east = 1005; east <= 1200; east += 10) drive({double(east), 0}, 90);
        QVERIFY(router.state().progress.onRoute);
        QCOMPARE(router.result(), route);
        QCOMPARE(router.destinationReached(), 0);
        QVERIFY(std::abs(router.state().progress.remainingDistance - 2305) < 15);

        /* the streets weren't read again for that */
        GraphRouting routing(maps.maps());
        RoutingBackend::Task task{.request = request({{510, 150}, {3500, 10}})};
        const auto kept = task.kept = routing.calculate(task, nullptr).kept;
        QVERIFY(kept);
        for (int north = 150; north <= 600; north += 50) {
            task.request.start.point = on_map({950, double(north)});
            const RoutingBackend::Answer answer = routing.calculate(task, nullptr);
            QVERIFY(answer.route.segments.front().coords.front() != task.request.start.point);
            QCOMPARE(answer.kept, kept);
        }
    }

    /** The route is calculated again and again while the vehicle drives there, the driver doesn't hear all of them */
    void doesNotRepeatTheInstructions_data() {
        QTest::addColumn<int>("distance");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("near") << 30
                              << QStringList{
                                     "In two and a half kilometers, turn left",
                                     "The route begins 250 meters from here"};
        QTest::newRow("far") << 150 << QStringList{"The route begins 150 meters from here"};
    }
    void doesNotRepeatTheInstructions() {
        QFETCH(int, distance);
        QFETCH(QStringList, expected);
        const auto map = town();
        add(*map, {{500, double(distance)}, {500, 460}});
        const MapCollection maps({Map(map, {})});
        Router router;
        router.setMaps(maps);
        router.setProfile(&m_car);
        Tracking tracking;
        tracking.setMaps(maps);
        tracking.setProfile(&m_car);
        tracking.setRouter(&router);
        Navigation navigation;
        navigation.setRouter(&router);
        QStringList spoken;
        connect(&navigation, &Navigation::announceRequested, this, [&](const QString &text) {
            spoken << text.section(" onto", 0, 0);
        });
        int routes = 0;
        connect(&router, &Router::routeChanged, &router, [&] { ++routes; });
        const auto drive = [&](Place place, double heading) {
            tracking.update(
                {.coord = to_geo(projection_mg, on_map(place)), .speed = 20, .direction = heading, .valid = true});
            router.setPositionFromTracking(tracking.current());
            finish(router);
        };

        drive({500, double(distance)}, 0);
        router.setDestination({on_map({3010, 700}), projection_mg, {}});
        finish(router);
        for (int north = distance; north <= 450; north += 5) drive({500, double(north)}, 0);
        QVERIFY2(routes >= 3, QByteArray::number(routes));
        QCOMPARE(spoken, expected);
        /* when it is there, the distance is right */
        spoken.clear();
        for (int north = 450; north > 0; north -= 10) drive({500, double(north)}, 180);
        for (int east = 500; east <= 700; east += 10) drive({double(east), 0}, 90);
        QVERIFY(router.state().progress.onRoute);
        QCOMPARE(spoken, QStringList("In two and a half kilometers, turn left"));
        /* another destination is something new, although the first maneuver is the same */
        router.setDestination({on_map({3010, 600}), projection_mg, {}});
        finish(router);
        QCOMPARE(spoken.size(), 2);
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
        router.setMaps(MapCollection({Map(map, {})}));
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
            QStringList({"The route passes 160 m from your waypoint", "The route ends 300 m from your destination"}));
        QCOMPARE(navigation.maneuvers().last().longText, "In 2.0 km, the route ends 300 m from your destination");
        for (int east = 500; east <= 2490; east += 10)
            router.setPosition(on_map({double(east), 0}), projection_mg, false);
        QCOMPARE(spoken.last(), "The route ends 300 meters from your destination");
        navigation.setImperial(true);
        QCOMPARE(navigation.maneuvers().last().shortText, "The route ends 1020 ft from your destination");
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
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(&m_car);
        router.setPosition(on_map({100, 10}), projection_mg, false);
        router.setDestination({on_map({3500, 10}), projection_mg, {}});
        finish(router);
        const auto graph = RouteGraph::build({Map(map, {})}, request({{100, 10}, {3500, 10}}));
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
