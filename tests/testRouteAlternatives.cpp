#include <QTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <random>
#include <set>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/route_alternatives.h"
#include "core/route_solver.h"
#include "core/route_corridor.h"
#include "core/router.h"
#include "core/stop_detour.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "street_network.h"

using Route = std::shared_ptr<const RouteResult>;

/** Several routes to the same destination, and what happens if the driver chooses one of them */
class TestRouteAlternatives : public QObject {
    Q_OBJECT

    VehicleProfile m_car;

    static constexpr double lat = 48.1;
    /** How far away from the direct road the other ones are in degrees. They take 7, 21 and 43 % longer. */
    static constexpr double detours[] = {0.006, -0.012, 0.02};
    /** The `id_lo` of the first street of each road. The way to the fork is the item 0, the last one is the item 1. */
    enum Road { Direct = 2, Short = 5, Long = 8, TooLong = 11 };
    static constexpr double fork = 11.50, join = 11.60;

    static Point2i place(double latitude, double lng) { return *from_geo(projection_mg, {latitude, lng}); }

    /**
     * Four roads between a fork and the place where they join again. Each one has three streets with crossings between
     * them, where there is a short way around the crossing.
     */
    static std::shared_ptr<StreetNetwork> valley() {
        auto map = std::make_shared<StreetNetwork>();
        const auto road = [&](const std::vector<Point2i> &line) { map->add({type_street_4_land, line}); };
        road({place(lat, fork - 0.01), place(lat, fork)});
        road({place(lat, join), place(lat, join + 0.01)});
        for (const double detour : {0.0, detours[0], detours[1], detours[2]}) {
            const Point2i a = place(lat + detour, fork + 0.01), b = place(lat + detour, join - 0.01);
            road({place(lat, fork), a});
            road({a, b});
            road({b, place(lat, join)});
        }
        for (const double lng : {fork + 0.01, join - 0.01})
            road({place(lat, lng - 0.002), place(lat - 0.001, lng), place(lat, lng + 0.002)});
        return map;
    }

    struct Car {
        std::shared_ptr<StreetNetwork> map = valley();
        Router router;
        Navigation navigation;
        std::vector<std::vector<Route>> lists; /**< Each time that they have changed */
        std::vector<Route> current;            /**< Each time that it has changed */
        std::vector<RouteStatus> statuses;

        explicit Car(const VehicleProfile &profile, int alternatives = 2) {
            connect(&router, &Router::routesChanged, &router, [this] { lists.push_back(router.routes()); });
            connect(&router, &Router::routeChanged, &router, [this](const Route &route) { current.push_back(route); });
            connect(&router, &Router::statusChanged, &router, [this](RouteStatus s) { statuses.push_back(s); });
            navigation.setRouter(&router);
            router.setAlternatives(alternatives);
            router.setMaps(MapCollection({Map(map, {})}));
            router.setProfile(&profile);
            router.setPosition(place(lat, fork - 0.009), projection_mg);
        }
        void drive(double latitude, double lng) {
            TrackingUpdate update;
            update.snappedMapCoord = place(latitude, lng);
            update.pro = projection_mg;
            router.setPositionFromTracking(update);
        }
        /** Several positions on the way from one place to another one */
        void drive(double lat1, double lng1, double lat2, double lng2) {
            for (int i = 0; i <= 20; ++i) drive(lat1 + (lat2 - lat1) * i / 20, lng1 + (lng2 - lng1) * i / 20);
        }
        void clear() {
            lists.clear();
            current.clear();
            statuses.clear();
        }
        /** Everything was calculated */
        void wait() {
            for (int i = 0; i < 4; ++i) {
                router.waitForIdle();
                QCoreApplication::processEvents();
            }
            QVERIFY(!router.isRunning());
        }
        void goTo(double lng = join + 0.009) {
            router.setDestination({place(lat, lng), projection_mg, "End"});
            wait();
        }
    };

    static Road roadOf(const RouteResult &route) {
        for (const RouteSegment &segment : route.segments) {
            if (segment.item.id_lo >= Direct) return static_cast<Road>(segment.item.id_lo);
        }
        return Direct;
    }
    static std::vector<Road> roads(const std::vector<Route> &routes) {
        std::vector<Road> ret;
        for (const Route &route : routes) ret.push_back(roadOf(*route));
        return ret;
    }

    static std::set<int> streetsOf(const RouteResult &route) {
        std::set<int> ret;
        for (const RouteSegment &segment : route.segments) ret.insert(segment.item.id_lo);
        return ret;
    }

    /** The places that a route passes, and the cost to get there */
    static std::vector<std::pair<Point2i, int64_t>> places(const RouteResult &route) {
        std::vector<std::pair<Point2i, int64_t>> ret{{route.segments.front().coords.front(), 0}};
        for (const RouteSegment &segment : route.segments)
            ret.emplace_back(segment.coords.back(), ret.back().second + segment.routeCost);
        return ret;
    }

   private slots:
    void initTestCase() {
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        m_car = VehicleProfile::fromConfig(config).front();
        QCOMPARE(m_car.name, "car");
    }

    void findsOtherRoads() {
        Car car(m_car);
        car.goTo();
        /* the first one is there before the other ones */
        QCOMPARE(car.current.size(), std::size_t(1));
        QCOMPARE(car.lists.size(), std::size_t(3));
        QCOMPARE(roads(car.lists[0]), std::vector{Direct});
        QCOMPARE(roads(car.lists[1]), std::vector({Direct, Short}));
        QCOMPARE(roads(car.lists[2]), std::vector({Direct, Short, Long}));
        const std::vector<Route> routes = car.router.routes();
        QCOMPARE(routes, car.lists[2]);
        QCOMPARE(routes[0], car.router.result());
        std::set<uint64_t> numbers;
        for (const Route &route : routes) {
            QCOMPARE(route->status, RouteStatus::Done);
            QCOMPARE(route->waypoints, routes[0]->waypoints);
            QCOMPARE(route->startPos, routes[0]->startPos);
            QVERIFY(!route->maneuvers.empty());
            numbers.insert(route->number);
        }
        QCOMPARE(numbers.size(), std::size_t(3));
        const auto percent = [&](int i) { return qRound(100. * routes[i]->totalTime / routes[0]->totalTime); };
        QVERIFY2(percent(1) > 103 && percent(1) < 110, QByteArray::number(percent(1)));
        QVERIFY2(percent(2) > 110 && percent(2) < 125, QByteArray::number(percent(2)));

        Car single(m_car, 1), none(m_car, 0);
        single.goTo();
        QCOMPARE(roads(single.router.routes()), std::vector({Direct, Short}));
        none.goTo();
        QCOMPARE(roads(none.router.routes()), std::vector{Direct});
    }

    /** The map was already read for the first route */
    void usesTheSameGraph() {
        Car none(m_car, 0), car(m_car);
        none.goTo();
        car.goTo();
        QCOMPARE(car.router.routes().size(), std::size_t(3));
        QVERIFY(none.map->areasRead() > 0);
        QCOMPARE(car.map->areasRead(), none.map->areasRead());
    }

    /** Nobody wants to leave the road for the way around a crossing */
    void leavesOutNeedlessDetours() {
        Car car(m_car);
        /* only the direct road is left */
        std::vector<RouteTrafficPenalty> closed;
        for (const Road road : {Short, Long, TooLong})
            closed.push_back({.item = {type_street_4_land, 0, road, car.map->id()}, .closed = true});
        car.router.setTrafficPenalties(closed);
        car.goTo();
        QCOMPARE(roads(car.router.routes()), std::vector{Direct});
    }

    /** What is to be avoided is no alternative if there are other ways */
    void leavesOutWhatIsToBeAvoided() {
        auto map = valley();
        auto streets = map->streets();
        streets[Short].flags |= AF_TOLL;
        auto toll = std::make_shared<StreetNetwork>();
        for (const StreetNetwork::Street &street : streets) toll->add(street);

        Car car(m_car);
        car.router.setMaps(MapCollection({Map(toll, {})}));
        car.goTo();
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
        QCOMPARE(car.router.routes()[1]->roadLengths.kinds(), RoadKinds(RoadKind::Toll));
        car.clear();
        car.router.setOptions({RoadKind::Toll});
        /* the old ones can be used until there are new ones */
        QCOMPARE(car.router.routes().size(), std::size_t(3));
        car.wait();
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Long}));
        QCOMPARE(car.router.routes()[0], car.router.result());
        QCOMPARE(car.router.routes()[1]->options, RouteOptions{RoadKind::Toll});
    }

    /** On a long way, a short toll road isn't too expensive for an alternative. But the driver doesn't want it. */
    void leavesOutShortUnwantedStreets() {
        auto streets = valley()->streets();
        /* the last 30 m of the first street */
        PointList &line = streets[Short].coords;
        const Point2i a = line.front(), b = line.back(), toll = {b.x - (b.x - a.x) / 32, b.y - (b.y - a.y) / 32};
        line.back() = toll;
        streets.push_back({.type = type_street_4_land, .coords = {toll, b}, .flags = AF_ALL | AF_TOLL});
        const auto map = std::make_shared<StreetNetwork>();
        for (const StreetNetwork::Street &street : streets) map->add(street);
        for (const RoadKinds avoid : {RoadKinds(), RoadKinds(RoadKind::Toll), RoadKinds(RoadKind::Ferry)}) {
            Car car(m_car);
            car.router.setMaps(MapCollection({Map(map, {})}));
            car.router.setOptions({avoid});
            car.goTo();
            QCOMPARE(
                roads(car.router.routes()),
                avoid == RoadKind::Toll ? std::vector({Direct, Long}) : std::vector({Direct, Short, Long}));
        }
    }

    /** They are found after the first route was published. Somebody may have replaced the maps then. */
    void keepsTheMapOpen() {
        auto map = valley();
        const std::weak_ptr<StreetNetwork> opened = map;
        const RouteRequest request{
            .start = {place(lat, fork - 0.009)},
            .waypoints = {{place(lat, join + 0.009), projection_mg, {}}},
            .profile = m_car};
        auto solver = std::make_shared<RouteSolver>(RouteGraph::build({Map(std::move(map), {})}, request), request);
        auto alternatives = std::make_unique<RouteAlternatives>(solver, solver->solve());
        solver.reset();
        QVERIFY(!opened.expired());
        std::optional<RouteResult> route = alternatives->next();
        QVERIFY(route);
        QCOMPARE(find_maneuvers(*route).back().action, ManeuverAction::Arrive);
        alternatives.reset();
        /* the segments of the route can still be read */
        QVERIFY(!opened.expired());
        QVERIFY(SingleItem(route->maps, route->segments.front().item));
        route.reset();
        QVERIFY(opened.expired());
    }

    void choosesWithoutCalculation() {
        Car car(m_car);
        car.goTo();
        const std::vector<Route> routes = car.router.routes();
        const int read = car.map->itemsRead();
        car.clear();
        QVERIFY(!car.router.chooseRoute(12345));
        QVERIFY(car.router.chooseRoute(routes[0]->number));
        QVERIFY(car.current.empty() && car.statuses.empty() && car.lists.empty());

        QVERIFY(car.router.chooseRoute(routes[1]->number));
        QVERIFY(!car.router.isRunning());
        QCOMPARE(car.statuses, std::vector{RouteStatus::Done});
        QCOMPARE(car.current, std::vector{routes[1]});
        QCOMPARE(car.router.routes(), routes);
        QCOMPARE(car.router.state().route, routes[1]);
        QCOMPARE(car.router.state().progress, routes[1]->start());
        QCOMPARE(car.map->itemsRead(), read);
        QVERIFY(car.router.contains({type_street_4_land, 0, Short, car.map->id()}));
        QVERIFY(!car.router.contains({type_street_4_land, 0, Direct, car.map->id()}));
        QCOMPARE(car.navigation.maneuvers().size(), qsizetype(routes[1]->maneuversAhead(routes[1]->start()).size()));
        QCOMPARE(car.navigation.status(), NavigationStatus::Routing);

        /* and back */
        QVERIFY(car.router.chooseRoute(routes[0]->number));
        QCOMPARE(car.router.result(), routes[0]);
        QCOMPARE(car.router.routes(), routes);
    }

    /** The other ones disappear one after the other, but the vehicle never needs a new route */
    void followsTheChosenRoute() {
        Car car(m_car);
        car.goTo();
        const Route chosen = car.router.routes()[2];
        QVERIFY(car.router.chooseRoute(chosen->number));
        car.clear();
        car.drive(lat, fork - 0.009, lat, fork - 0.001);
        QCOMPARE(car.router.routes().size(), std::size_t(3));
        /* a new choice starts where the vehicle is now */
        const int remaining = car.router.state().progress.remainingDistance;
        QVERIFY(remaining < chosen->totalDistance - 500);
        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        const Route second = car.router.result();
        QCOMPARE(
            second->totalDistance - car.router.state().progress.remainingDistance, chosen->totalDistance - remaining);
        QVERIFY(car.router.chooseRoute(chosen->number));

        car.drive(lat, fork, lat + detours[1], fork + 0.01);
        QCOMPARE(car.router.routes(), std::vector{chosen});
        QVERIFY(!car.router.chooseRoute(second->number));
        car.drive(lat + detours[1], fork + 0.01, lat + detours[1], join - 0.01);
        car.drive(lat + detours[1], join - 0.01, lat, join);
        car.drive(lat, join, lat, join + 0.009);
        QCOMPARE(car.router.result(), chosen);
        QVERIFY(!car.router.isRunning());
        QCOMPARE(car.router.destinationReached(), 2);
        QCOMPARE(std::ranges::count(car.statuses, RouteStatus::Done), 2);
        QCOMPARE(car.statuses.size(), std::size_t(2));
    }

    /** The vehicle drives somewhere else than on the current route */
    void leavesTheRoute() {
        Car car(m_car);
        car.goTo();
        const std::vector<Route> routes = car.router.routes();
        car.drive(lat, fork - 0.009, lat, fork);
        car.clear();
        car.drive(lat, fork, lat + detours[2], fork + 0.01);
        car.drive(lat + detours[2], fork + 0.01, lat + detours[2], fork + 0.02);
        car.wait();
        /* there is a new one, but the driver isn't asked again */
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
        QVERIFY(!car.lists.empty());
        QCOMPARE(roadOf(*car.router.result()), static_cast<Road>(TooLong + 1));
        for (const Route &route : routes) QVERIFY(!car.router.chooseRoute(route->number));
    }

    /** The driver couldn't choose yet, so he still can after the vehicle has left the first route */
    void findsThemAgainFromSomewhereElse() {
        Car car(m_car);
        const Point2i beside = place(lat - 0.002, fork - 0.008);
        const auto move = [&] {
            QVERIFY(!car.router.isRunning());
            QCOMPARE(car.router.routes().size(), std::size_t(1));
            car.router.setPosition(beside, projection_mg);
            QVERIFY(car.router.isRunning());
        };
        /* the first route is ready, but the other ones aren't known before this was called */
        connect(
            &car.router, &Router::progressChanged, this,
            [&] { QMetaObject::invokeMethod(&car.router, move, Qt::QueuedConnection); }, Qt::SingleShotConnection);
        car.goTo();
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
        for (const Route &route : car.router.routes()) QCOMPARE(route->startPos, beside);

        /* now he had the choice */
        car.router.setPosition(place(lat - 0.002, fork - 0.007), projection_mg);
        car.wait();
        QCOMPARE(roads(car.router.routes()), std::vector{Direct});
    }

    /** The routes that are being calculated are of no use if there is another request */
    void forgetsOldCalculations() {
        Car car(m_car);
        std::vector<RouteWaypoint> ends;
        for (int i = 0; i < 8; ++i) ends.push_back({place(lat, join + 0.001 * (i + 1)), projection_mg, {}});
        bool ok = true;
        connect(&car.router, &Router::routesChanged, this, [&] {
            for (const Route &route : car.router.routes())
                ok &=
                    route->waypoints == car.router.destinations() && route->waypoints == car.router.result()->waypoints;
        });
        for (int i = 0; i < 40; ++i) {
            car.router.setDestination(ends[i % 8]);
            QVERIFY(car.router.routes().empty());
            QVERIFY(!car.router.chooseRoute(car.router.result()->number));
            /* the first route is there, and sometimes also the next one */
            QTRY_VERIFY(!car.router.isRunning());
            for (int j = 0; j < i % 5; ++j) QCoreApplication::processEvents();
        }
        car.wait();
        QVERIFY(ok);
        QCOMPARE(car.router.routes().size(), std::size_t(3));

        const RouteRequest request{.start = {place(lat, fork - 0.009)}, .waypoints = {ends[0]}, .profile = m_car};
        const auto solver = std::make_shared<RouteSolver>(RouteGraph::build({Map(car.map, {})}, request), request);
        RouteAlternatives alternatives(solver, solver->solve());
        const std::atomic<bool> canceled = true;
        QVERIFY(!alternatives.next(&canceled));
    }

    void startsAgainWithAnotherProfile() {
        Car car(m_car);
        car.goTo();
        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        VehicleProfile slow = m_car;
        for (auto &[type, road] : slow.roads) road.speed = road.route_weight = 20;
        car.clear();
        car.router.setProfile(&slow);
        QCOMPARE(car.lists.size(), std::size_t(1));
        QVERIFY(car.router.routes().empty());
        car.wait();
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
        /* what was chosen before doesn't matter any more */
        QCOMPARE(car.router.result(), car.router.routes()[0]);
        QCOMPARE(car.router.result()->segments[0].speed, 20);

        car.router.setDestinations({});
        QVERIFY(car.router.routes().empty());
    }

    void staysOnTheChosenRouteWithTraffic() {
        Car car(m_car);
        car.goTo();
        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        const Route chosen = car.router.result();
        const auto street = [&](Road road) { return ItemRef{type_street_4_land, 0, road + 1, car.map->id()}; };

        /* the driver can still choose, so that all of them are calculated again */
        car.router.setTrafficPenalties({{.item = street(Short), .delay = 300}});
        QCOMPARE(car.router.result(), chosen);
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Short);
        QCOMPARE(car.router.result()->totalTime, chosen->totalTime + 300);
        QCOMPARE(car.router.routes().size(), std::size_t(3));
        QCOMPARE(roads(car.router.routes())[0], Direct);

        /* a choice during the calculation isn't lost */
        car.router.setTrafficPenalties({{.item = street(Short), .delay = 200}});
        QVERIFY(car.router.isRunning());
        const auto routes = car.router.routes();
        const auto wanted = std::ranges::find(routes, Long, [](const Route &r) { return roadOf(*r); });
        QVERIFY(wanted != routes.end());
        QVERIFY(car.router.chooseRoute((*wanted)->number));
        QCOMPARE(car.router.result(), *wanted);
        car.wait();
        QVERIFY(car.router.result() != *wanted);
        QCOMPARE(roadOf(*car.router.result()), Long);

        /* the best one can be chosen, too, and then the best one is used from now on */
        QVERIFY(car.router.chooseRoute(car.router.routes()[0]->number));
        QCOMPARE(roadOf(*car.router.result()), Direct);
        car.router.setTrafficPenalties({{.item = street(Direct), .delay = 5000}});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Short);

        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        QCOMPARE(roadOf(*car.router.result()), Long);
        car.router.setTrafficPenalties({{.item = street(Long), .closed = true}});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Direct);
    }

    /** The traffic changes when the vehicle has passed the fork */
    void isntAskedAgainWhileDriving() {
        Car car(m_car);
        car.goTo();
        car.drive(lat, fork - 0.009, lat, fork + 0.03);
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
        car.clear();
        car.router.setTrafficPenalties({{.item = {type_street_4_land, 0, Direct + 1, car.map->id()}, .delay = 100}});
        car.wait();
        QCOMPARE(car.lists.size(), std::size_t(1));
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
    }

    /** Somebody sets another position or destination because the other routes have disappeared */
    void changesTheRequestFromASlot() {
        Car car(m_car);
        car.goTo();
        connect(&car.router, &Router::routesChanged, this, [&] { car.drive(lat, fork + 0.06); });
        car.drive(lat, fork + 0.03);
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
        QCOMPARE(car.router.state().progress.position, place(lat, fork + 0.06));
        QVERIFY(car.router.state().progress.onRoute);

        Car other(m_car);
        other.goTo();
        connect(&other.router, &Router::routesChanged, this, [&] { other.router.setDestinations({}); });
        other.drive(lat, fork + 0.03);
        QVERIFY(!other.router.isRunning());
        QCOMPARE(other.router.state().status, RouteStatus::NoDestination);
    }

    void keepsTheChoiceAtWaypoints() {
        Car car(m_car);
        const RouteWaypoint stop{place(lat, fork - 0.003), projection_mg, "Stop"},
            end{place(lat, join + 0.009), projection_mg, "End"};
        car.router.setDestinations({stop, end});
        car.wait();
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
        QCOMPARE(car.router.routes()[1]->segments.back().legIndex, 1);
        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        car.drive(lat, fork - 0.009, lat, fork - 0.0031);
        QCOMPARE(car.router.destinationReached(), 1);
        car.router.removeWaypoint();
        car.wait();
        QCOMPARE(car.router.destinations(), std::vector{end});
        QCOMPARE(roadOf(*car.router.result()), Short);
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});

        /* this isn't because the vehicle has got there, the driver doesn't want the new stop any more */
        const Route before = car.router.result();
        car.router.setDestinations({{place(lat, join - 0.03), projection_mg, "Stop"}, end});
        car.wait();
        QCOMPARE(car.router.destinationReached(), 0);
        car.router.removeWaypoint();
        QCOMPARE(car.router.result(), before);
    }

    /** The driver looks at another place and goes back to his trip */
    void goesBackWithoutCalculation() {
        Car car(m_car);
        const RouteWaypoint stop{place(lat, fork - 0.003), projection_mg, "Stop"},
            end{place(lat, join + 0.009), projection_mg, "End"},
            other{place(lat + detours[2], fork + 0.03), projection_mg, "Other"};
        const auto look = [&] {
            car.router.setDestination(other);
            car.wait();
            QVERIFY(streetsOf(*car.router.result()).contains(TooLong + 1));
            car.clear();
        };
        QVERIFY(!car.router.remember());
        car.router.setDestinations({stop, end});
        car.wait();
        const std::vector<Route> routes = car.router.routes();
        QCOMPARE(roads(routes), std::vector({Direct, Short, Long}));
        QVERIFY(car.router.chooseRoute(routes[1]->number));
        std::shared_ptr<RememberedRoute> trip = car.router.remember();
        QVERIFY(trip);
        look();
        int read = car.map->itemsRead();
        car.router.setDestinations({stop, end}, true, trip);
        QVERIFY(!car.router.isRunning());
        QCOMPARE(car.router.state().status, RouteStatus::Done);
        QCOMPARE(car.router.result(), routes[1]);
        QCOMPARE(car.router.routes(), routes);
        QCOMPARE(car.current, std::vector{routes[1]});
        QCOMPARE(car.map->itemsRead(), read);

        /* he has driven on since then, and the first stop is behind him */
        look();
        car.drive(lat, fork - 0.009, lat, fork - 0.0005);
        car.router.setDestinations({end}, true, trip);
        QCOMPARE(car.router.destinations(), std::vector{end});
        QCOMPARE(car.router.result()->waypoints, std::vector{end});
        QCOMPARE(roadOf(*car.router.result()), Short);
        QCOMPARE(streetsOf(*car.router.result()), streetsOf(*routes[1]));
        QVERIFY(car.router.state().progress.remainingDistance < routes[1]->totalDistance - 500);
        /* the other ways behind the stop have to be found again, and he can still use this one meanwhile */
        QVERIFY(car.router.isRunning());
        QCOMPARE(car.router.routes(), std::vector{car.router.result()});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Short);
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
        /* it is followed like every other route */
        car.drive(lat, fork, lat + detours[0], fork + 0.01);
        QVERIFY(!car.router.isRunning());
        QCOMPARE(roadOf(*car.router.result()), Short);

        /* he has left it: a new route, but still with his choice as far as it goes */
        look();
        car.drive(lat, fork, lat + detours[2], fork + 0.01);
        car.drive(lat + detours[2], fork + 0.01, lat + detours[2], fork + 0.02);
        car.router.setDestinations({end}, true, trip);
        QVERIFY(car.router.isRunning());
        car.wait();
        QCOMPARE(car.router.state().status, RouteStatus::Done);
        QCOMPARE(car.router.result()->waypoints, std::vector{end});

        /* it doesn't keep the old map open, and is of no use any more */
        trip = car.router.remember();
        QVERIFY(trip && trip->route);
        car.router.setMaps(MapCollection({Map(valley(), {})}));
        QVERIFY(!trip->route);
        car.router.setDestinations({end}, true, trip);
        car.wait();
        QCOMPARE(car.router.state().status, RouteStatus::Done);
    }

    /**
     * A petrol station between the road that the driver has chosen and the usual one, much closer to the usual one. The
     * whole route would change to that if the other streets were only half as expensive again. What the list has told
     * him before has to be what he gets.
     */
    void keepsTheChoiceWithAStopBetweenTwoRoads() {
        auto map = std::make_shared<StreetNetwork>();
        const auto road = [&](const std::vector<Point2i> &line) {
            map->add({type_street_4_land, line});
            return static_cast<int>(map->streets().size()) - 1;
        };
        constexpr double south = lat + detours[1], middle = (fork + join) / 2;
        const auto cross = [&](double part) { return place(lat + (south - lat) * part, middle); };
        road({place(lat, fork - 0.01), place(lat, fork)});
        road({place(lat, join), place(lat, join + 0.01)});
        const int usual = road({place(lat, fork), cross(0)});
        road({cross(0), place(lat, join)});
        const int first = road({place(lat, fork), place(south, fork + 0.01), cross(1)});
        const int last = road({cross(1), place(south, join - 0.01), place(lat, join)});
        road({cross(0), cross(0.1)});
        road({cross(0.1), cross(1)});

        Car car(m_car, 1);
        car.router.setMaps(MapCollection({Map(map, {})}));
        const RouteWaypoint end{place(lat, join + 0.009), projection_mg, "End"},
            stop{cross(0.1), projection_mg, "Stop"};
        const auto choose = [&] {
            car.router.setDestinations({});
            car.router.setDestination(end);
            car.wait();
            for (const Route &route : car.router.routes()) {
                if (streetsOf(*route).contains(first)) QVERIFY(car.router.chooseRoute(route->number));
            }
            QVERIFY(streetsOf(*car.router.result()).contains(first));
        };
        choose();
        if (QTest::currentTestFailed()) return;
        const auto plan = car.router.plan();
        QVERIFY(plan);
        const RouteCorridor corridor(plan->route, plan->progress);
        const auto spot = corridor.find(stop.point);
        QVERIFY(spot);
        const auto detour = calculate_detour(*plan, corridor, stop.point, *spot, nullptr);
        QVERIFY(detour && detour->isReachable && detour->seconds > 60);
        const int before = car.router.result()->totalTime / 10;
        car.router.setDestinations({stop, end});
        car.wait();
        const std::set<int> streets = streetsOf(*car.router.result());
        QVERIFY(streets.contains(first) && streets.contains(last) && !streets.contains(usual));
        QVERIFY(!car.router.result()->isUsual && !car.router.result()->hasLeftChosenWay);
        QVERIFY(std::abs(car.router.result()->totalTime / 10 - before - detour->seconds) <= 2);
        /* the traffic somewhere else changes nothing, and neither does the next stop */
        car.router.setTrafficPenalties({{.item = {type_street_4_land, 0, 12345, map->id()}, .delay = 100}});
        car.wait();
        QCOMPARE(streetsOf(*car.router.result()), streets);
        car.router.setDestinations({stop, {place(lat, join + 0.005), projection_mg, "Second"}, end});
        car.wait();
        QCOMPARE(streetsOf(*car.router.result()), streets);
        /* without the stop it is his way again */
        car.router.setDestinations({end});
        car.wait();
        QCOMPARE(streetsOf(*car.router.result()), streetsOf(*plan->route));
        QVERIFY(!car.router.result()->isUsual);
    }

    /** The stop is on another road, so the chosen one is of no use. The driver has to know that. */
    void tellsThatTheChoiceHasEnded() {
        Car car(m_car);
        car.goTo();
        QVERIFY(car.router.chooseRoute(car.router.routes()[2]->number));
        QCOMPARE(roadOf(*car.router.result()), Long);
        const RouteWaypoint onDirect{place(lat, fork + 0.05), projection_mg, "On the direct road"},
            end{place(lat, join + 0.009), projection_mg, "End"};
        car.router.setDestinations({onDirect, end});
        car.wait();
        const Route route = car.router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QCOMPARE(roadOf(*route), Direct);
        QVERIFY(route->hasLeftChosenWay && route->isUsual);
        QCOMPARE(car.router.routes().front(), route);
        /* it has nothing to do with the next one */
        car.router.setTrafficPenalties({{.item = {type_street_4_land, 0, Direct + 1, car.map->id()}, .delay = 6000}});
        car.wait();
        QVERIFY(!car.router.result()->hasLeftChosenWay && car.router.result()->isUsual);
    }

    /** The driver changes his options while he looks at another place */
    void forgetsTheChoiceWithOtherOptions() {
        Car car(m_car);
        car.goTo();
        const std::vector<RouteWaypoint> trip = car.router.destinations();
        QVERIFY(car.router.chooseRoute(car.router.routes()[2]->number));
        const std::shared_ptr<RememberedRoute> known = car.router.remember();
        QVERIFY(known);
        car.router.setDestination({place(lat, join + 0.005), projection_mg, "Other"});
        car.wait();
        car.router.setOptions({RoadKind::Toll});
        car.wait();
        car.router.setDestinations(trip, true, known);
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Direct);
        QVERIFY(car.router.result()->isUsual);
        QCOMPARE(roads(car.router.routes()), std::vector({Direct, Short, Long}));
    }

    /** A new stop, one that is removed, and somebody who changes his mind about both */
    void keepsTheChoiceWithOtherStops() {
        Car car(m_car);
        const RouteWaypoint first{place(lat, fork - 0.003), projection_mg, "First"},
            last{place(lat, join + 0.005), projection_mg, "Last"}, end{place(lat, join + 0.009), projection_mg, "End"},
            onShort{place(lat + detours[0], fork + 0.05), projection_mg, "On the short road"};
        car.goTo();
        car.router.setDestination(end);
        car.wait();
        const std::vector<Route> routes = car.router.routes();
        QVERIFY(car.router.chooseRoute(routes[2]->number));
        for (const std::vector<RouteWaypoint> &stops :
             {std::vector{last, end}, std::vector{first, last, end}, std::vector{first, end}}) {
            car.router.setDestinations(stops);
            car.wait();
            QCOMPARE(car.router.state().status, RouteStatus::Done);
            QCOMPARE(car.router.result()->waypoints, stops);
            QCOMPARE(roadOf(*car.router.result()), Long);
            QVERIFY(!car.router.result()->isUsual);
        }
        /* the last change is undone without a calculation */
        const Route before = car.router.result();
        car.router.setDestinations({first, last, end});
        QVERIFY(!car.router.isRunning());
        QCOMPARE(roadOf(*car.router.result()), Long);
        car.router.setDestinations({first, end});
        QVERIFY(!car.router.isRunning());
        QCOMPARE(car.router.result(), before);

        /* he has chosen the usual way again */
        car.router.setDestination(end);
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Long);
        QVERIFY(car.router.chooseRoute(car.router.routes()[0]->number));
        car.router.setDestinations({first, end});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Direct);

        /* a stop beside the chosen road needs another one, and the way to it is no choice when it is removed */
        car.router.setDestinations({onShort, end});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Short);
        QVERIFY(car.router.result()->isUsual);
        car.router.setDestinations({last, end});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Direct);

        /* somewhere else */
        QVERIFY(car.router.chooseRoute(car.router.routes()[1]->number));
        QCOMPARE(roadOf(*car.router.result()), Short);
        car.router.setDestination({place(lat, join + 0.007), projection_mg, "Somewhere else"});
        car.wait();
        QCOMPARE(roadOf(*car.router.result()), Direct);
    }

    /**
     * In random countries: the alternatives are complete routes that are different enough, not too long and without
     * needless detours, and none of them is better than the first one
     */
    void findsUsefulRoutesInRandomCountries() {
        std::mt19937 random(2);
        const auto number = [&](int min, int max) { return std::uniform_int_distribution<int>(min, max)(random); };
        int pairs = 0, found = 0;
        double stayed = 0;
        for (unsigned seed = 0; seed < 30; ++seed) {
            const auto map = StreetNetwork::random(seed, 24);
            const std::vector<Map> maps = {Map(map, {})};
            for (int i = 0; i < 8; ++i) {
                const auto anywhere = [&] {
                    return map->middle(number(0, static_cast<int>(map->streets().size()) - 1));
                };
                RouteRequest request{.profile = m_car};
                if (i % 2) request.options.avoid = RoadKind::Toll | RoadKind::Ferry;
                request.start.point = anywhere();
                for (int stops = i % 4 ? 1 : 2; stops > 0; --stops)
                    request.waypoints.push_back({anywhere(), projection_mg, {}});
                const auto solver = std::make_shared<RouteSolver>(RouteGraph::build(maps, request), request);
                RouteSolver::Solution first = solver->solve();
                if (first.route.status != RouteStatus::Done) continue;
                ++pairs;
                RouteAlternatives alternatives(solver, first);
                std::vector<RouteResult> routes;
                routes.push_back(std::move(first.route));
                while (std::optional<RouteResult> next = alternatives.next()) routes.push_back(std::move(*next));
                found += static_cast<int>(routes.size()) - 1;

                for (std::size_t j = 1; j < routes.size(); ++j) {
                    const RouteResult &route = routes[j];
                    QVERIFY(route.cost >= routes[0].cost);
                    QVERIFY(route.cost <= routes[0].cost * 1.25);
                    QVERIFY(route.totalTime <= routes[0].totalTime * 1.25);
                    QCOMPARE(route.waypoints, routes[0].waypoints);
                    QCOMPARE(route.segments.front().coords.front(), routes[0].segments.front().coords.front());
                    QCOMPARE(route.segments.back().coords.back(), routes[0].segments.back().coords.back());
                    /* something else has changed, like the traffic on another road */
                    const RouteSolver::Solution again =
                        solver->solve(nullptr, RouteAlternatives::stayOn(route, solver->graph(), 50));
                    const std::set<int> chosen = streetsOf(route);
                    double kept = 0;
                    for (const RouteSegment &segment : again.route.segments) {
                        if (chosen.contains(segment.item.id_lo)) kept += segment.length;
                    }
                    stayed += kept / again.route.totalDistance;

                    int time = 0;
                    for (std::size_t k = 0; k < route.segments.size(); ++k) {
                        const RouteSegment &segment = route.segments[k];
                        time += segment.duration;
                        if (k) QCOMPARE(segment.coords.front(), route.segments[k - 1].coords.back());
                    }
                    QCOMPARE(route.totalTime, time);

                    for (std::size_t other = 0; other < j; ++other) {
                        const std::set<int> streets = streetsOf(routes[other]);
                        int shared = 0;
                        for (const RouteSegment &segment : route.segments)
                            shared += streets.contains(segment.item.id_lo) ? segment.length : 0;
                        QVERIFY(shared < 0.75 * std::min(route.totalDistance, routes[other].totalDistance));
                    }
                    if (request.waypoints.size() > 1) continue;
                    /* from one place that both of them pass to the next one */
                    const auto best = places(routes[0]);
                    auto last = best.begin();
                    int64_t lastCost = 0;
                    for (const auto &[point, cost] : places(route)) {
                        const auto common = std::ranges::find(best, point, &std::pair<Point2i, int64_t>::first);
                        if (common == best.end()) continue;
                        /* negative if it comes back to a place that is behind */
                        const int64_t replaced = std::max<int64_t>(common->second - last->second, 0);
                        const int64_t part = cost - lastCost;
                        QVERIFY(part <= replaced * 1.5 || part - replaced <= routes[0].cost / 100);
                        last = common;
                        lastCost = cost;
                    }
                }
            }
        }
        qInfo() << found << "alternatives for" << pairs << "routes," << stayed / found
                << "of their length is kept after a choice";
        QVERIFY(pairs > 150);
        QVERIFY(found > pairs / 2);
        QVERIFY(stayed / found > 0.95);
    }
};

QTEST_GUILESS_MAIN(TestRouteAlternatives)
#include "testRouteAlternatives.moc"
