#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/geometry.h"
#include "core/known_routes.h"
#include "core/map_set.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/route_options.h"
#include "core/router.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"

namespace {

Point2i at(const GeoCoord &place) { return *from_geo(projection_mg, place); }
RouteWaypoint stop(const GeoCoord &place) { return {at(place), projection_mg, {}}; }

/* Places in data/routing/choices.osm, it has a drawing of them */
constexpr GeoCoord west{45.6, -30.105}, east{45.6, -29.835}, quay{45.6, -29.823}, mill{45.6, -29.8155},
    island{45.582, -29.826}, farm{45.594, -30.125}, beside_motorway{45.62795, -29.97};

/** The names of the streets, each one only once */
QStringList names(const RouteResult &route) {
    QStringList ret;
    for (const RouteSegment &segment : route.segments) {
        if (ret.isEmpty() || ret.back() != segment.names.name) ret.append(segment.names.name);
    }
    return ret;
}

/** The kinds that are on the route although the driver wants to avoid them, the overview tells them */
RoadKinds unwanted(const RouteResult &route) { return route.roadLengths.kinds() & route.options.avoid; }

}  // namespace

/** What a driver wants to avoid, and the other routes to choose from, on the data of a map package */
class TestPackageOptions : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    VehicleProfile m_car;
    Map m_choices, m_detour;

    /** @param data The name of the file in data/routing */
    Map package(const char *name, const char *data, double south, double north) const {
        PackageFolder folder("xx-one", name);
        folder.routing = PackageFolder::dataOf(data);
        folder.set(
            "area",
            PackageFolder::area({{-30.2, south}, {-29.4, south}, {-29.4, north}, {-30.2, north}, {-30.2, south}}));
        folder.describeFiles();
        const QString path = m_dir.filePath(name);
        return folder.write(path) ? Map::open({.type = "package", .path = path}) : Map();
    }

    RouteRequest request(const GeoCoord &from, const GeoCoord &to, RoadKinds avoid = {}) const {
        return {.start = {at(from)}, .waypoints = {stop(to)}, .profile = m_car, .options = {avoid}};
    }
    RouteResult calculate(const RouteRequest &request) const {
        return PackageRouting(m_choices).calculate({.request = request}, nullptr).route;
    }
    /** All that the backend finds, the first one is the best */
    std::vector<RouteResult> calculateAll(const RouteRequest &request) const {
        PackageRouting routing(m_choices);
        RoutingBackend::Answer answer = routing.calculate({.request = request, .wantsMore = true}, nullptr);
        std::vector<RouteResult> ret{answer.route};
        while (answer.more) {
            std::optional<RouteResult> next = answer.more->next(nullptr);
            if (!next) break;
            ret.push_back(std::move(*next));
        }
        return ret;
    }

    void use(Router &router, const MapCollection &maps, int alternatives = 2) const {
        router.setAlternatives(alternatives);
        router.setMaps(maps, PackageRouting::of(maps));
        router.setProfile(&m_car);
        router.setPosition(at(west), projection_mg);
    }

    static std::vector<QStringList> routesOf(const Router &router) {
        std::vector<QStringList> ret;
        for (const auto &route : router.routes()) ret.push_back(names(*route));
        return ret;
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid() && MapFixture::init());
        QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
        m_choices = package("choices", "choices.tar", 45.5, 45.7);
        m_detour = package("detour", "detour.tar", 45.9, 46.4);
        for (const Map &map : {m_choices, m_detour}) QVERIFY(map && map.routing() && map.routing()->streets());

        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
        }
        QVERIFY(!m_car.roads.empty());
    }

    void avoidsRoads_data() {
        QTest::addColumn<GeoCoord>("from");
        QTest::addColumn<GeoCoord>("to");
        QTest::addColumn<RoadKinds>("avoid");
        QTest::addColumn<QStringList>("streets");
        QTest::addColumn<RoadKinds>("unwanted"); /* what the overview tells */

        const RoadKinds none, toll = RoadKind::Toll, motorway = RoadKind::Motorway, ferry = RoadKind::Ferry,
                              unpaved = RoadKind::Unpaved, all = toll | motorway | ferry | unpaved | RoadKind::Seasonal;
        const auto row = [](const char *name) -> QTestData & { return QTest::newRow(name); };

        row("fastest") << west << east << none << QStringList{"West Road", "Motorway", "East Road"} << none;
        /* also if it is as fast as a motorway and nobody can cross it */
        row("trunk road isn't a motorway")
            << west << east << motorway << QStringList{"West Road", "Trunk Road", "East Road"} << none;
        row("other options change nothing")
            << west << east << (toll | ferry | unpaved) << QStringList{"West Road", "Motorway", "East Road"} << none;

        row("toll") << east << quay << none << QStringList{"East Road", "Toll Bridge", "Quay Road"} << none;
        row("without toll") << east << quay << toll << QStringList{"East Road", "Inland Road", "Quay Road"} << none;
        row("toll or 9 km") << quay << mill << none << QStringList{"Quay Road", "Mill Bridge", "Mill Road"} << none;
        row("9 km are too much") << quay << mill << toll << QStringList{"Quay Road", "Mill Bridge", "Mill Road"}
                                 << toll;

        const QStringList over_water{"Quay Road", "Pier Road", "Ferry", "Island Road"};
        row("ferry") << quay << island << none << over_water << none;
        row("only a ferry") << quay << island << ferry << over_water << ferry;

        row("gravel") << west << farm << none << QStringList{"West Road", "Long Track"} << none;
        row("as little gravel as possible")
            << west << farm << unpaved << QStringList{"West Road", "Farm Lane", "Short Track"} << unpaved;

        row("all") << west << mill << all
                   << QStringList{"West Road", "Trunk Road", "East Road", "Inland Road", "Mill Bridge", "Mill Road"}
                   << toll;
        /* the lane is only 80 m farther away, and the motorway can't be left there */
        row("on the motorway") << west << beside_motorway << none << QStringList{"West Road", "Motorway"} << none;
        row("beside the motorway") << west << beside_motorway << motorway
                                   << QStringList{"West Road", "Trunk Road", "Village Lane"} << none;
    }
    void avoidsRoads() {
        QFETCH(GeoCoord, from);
        QFETCH(GeoCoord, to);
        QFETCH(RoadKinds, avoid);
        const RouteResult route = calculate(request(from, to, avoid));
        QCOMPARE(route.error, QString());
        QCOMPARE(route.status, RouteStatus::Done);
        QTEST(names(route), "streets");
        QCOMPARE(route.options.avoid, avoid);
        QTEST(unwanted(route), "unwanted");
        QVERIFY(route.cost > 0);
    }

    /** A wish changes which way it is, but not how long it takes */
    void timesStayTheSame() {
        const RouteResult ferry = calculate(request(quay, island));
        const RouteResult unwanted_ferry = calculate(request(quay, island, RoadKind::Ferry));
        QCOMPARE(names(unwanted_ferry), names(ferry));
        QCOMPARE(unwanted_ferry.totalTime, ferry.totalTime);
        QCOMPARE(unwanted_ferry.totalDistance, ferry.totalDistance);
        QVERIFY(unwanted_ferry.cost > 5 * ferry.cost);

        const std::vector<RouteResult> routes = calculateAll(request(west, east));
        const RouteResult trunk = calculate(request(west, east, RoadKind::Motorway));
        QVERIFY(routes.size() > 1);
        QCOMPARE(names(routes[1]), names(trunk));
        QCOMPARE(routes[1].totalTime, trunk.totalTime);
        QCOMPARE(routes[1].cost, trunk.cost);
    }

    /** Valhalla itself doesn't look at the lane, because it is far away from both ends */
    void findsALaneInTheMiddle() {
        RouteRequest request = this->request({46.0, -29.9}, {46.27, -29.9});
        const RouteResult route = PackageRouting(m_detour).calculate({.request = request}, nullptr).route;
        QCOMPARE(route.status, RouteStatus::Done);
        QCOMPARE(names(route), QStringList({"Main Street 1", "Lane", "Main Street 2"}));
        const std::atomic<bool> canceled = true;
        QVERIFY(PackageRouting(m_detour).calculate({.request = request}, &canceled).route.segments.empty());
    }

    /** It is found again on the way, also when most of the detour is still ahead or the destination is near */
    void findsTheLaneFromEverywhere() {
        for (const double lat : {45.999, 46.02, 46.04, 46.06, 46.08, 46.1}) {
            for (const double end : {46.17, 46.19, 46.21, 46.23, 46.25}) {
                RouteRequest request = this->request({lat, -29.9}, {end, -29.9});
                const RouteResult route = PackageRouting(m_detour).calculate({.request = request}, nullptr).route;
                QCOMPARE(route.status, RouteStatus::Done);
                QVERIFY2(
                    names(route).contains("Lane"),
                    qPrintable(QString("%1 - %2: %3 min").arg(lat).arg(end).arg(route.totalTime / 600)));
            }
        }
    }

    /** The shortest way isn't the fastest one, so it is seen by its length */
    void findsALaneForTheShortestWay() {
        RouteRequest request = this->request({46.0, -29.9}, {46.27, -29.9});
        for (auto &[type, road] : request.profile.roads) road.route_weight = 50;
        const RouteResult route = PackageRouting(m_detour).calculate({.request = request}, nullptr).route;
        QCOMPARE(names(route), QStringList({"Main Street 1", "Lane", "Main Street 2"}));
    }

    /** The data of the packages has no seasonal roads */
    void knowsWhatCanBeAvoided() {
        RoadKinds all;
        for (const RoadKind kind : all_road_kinds) all |= kind;
        const RoadKinds of_package = RoadKinds(all).setFlag(RoadKind::Seasonal, false);
        const Map package = this->package("switched", "choices.tar", 45.5, 45.7);
        const MapCollection only_package({package}), both({package, MapFixture::open("binfile", "search_test.bin")});
        QCOMPARE(PackageRouting::knownKinds({}), all);
        QCOMPARE(PackageRouting::knownKinds(only_package), of_package);
        QCOMPARE(PackageRouting::knownKinds(both), all);
        Map(both.all()[1]).setActive(false, MapUse::Route);
        QCOMPARE(PackageRouting::knownKinds(both), of_package);
        Map(package).setActive(false);
        QCOMPARE(PackageRouting::knownKinds(both), all);
    }

    void findsOtherRoutes() {
        const std::vector<RouteResult> routes = calculateAll(request(west, east));
        QCOMPARE(routes.size(), 3);
        QCOMPARE(names(routes[0]), QStringList({"West Road", "Motorway", "East Road"}));
        QCOMPARE(names(routes[1]), QStringList({"West Road", "Trunk Road", "East Road"}));
        QCOMPARE(names(routes[2]), QStringList({"West Road", "South Way", "East Road"}));
        for (const RouteResult &route : routes) {
            QCOMPARE(route.status, RouteStatus::Done);
            QVERIFY(route.cost >= routes[0].cost);
            QVERIFY(route.totalTime * 100 <= routes[0].totalTime * (100 + KnownRoutes::max_longer));
            QCOMPARE(route.segments.front().coords.front(), routes[0].segments.front().coords.front());
            QCOMPARE(route.segments.back().coords.back(), routes[0].segments.back().coords.back());
        }

        /* the motorway isn't an alternative for somebody who wants to avoid it */
        const std::vector<RouteResult> others = calculateAll(request(west, east, RoadKind::Motorway));
        QCOMPARE(others.size(), 2);
        QCOMPARE(names(others[0]), names(routes[1]));
        QCOMPARE(names(others[1]), names(routes[2]));

        /* the way over Inland Road is much longer, and there is no other one to the island */
        QCOMPARE(calculateAll(request(east, quay)).size(), 1);
        QCOMPARE(calculateAll(request(quay, island)).size(), 1);
    }

    /** The driver can already use the first one while the others are calculated */
    void routerHasOtherRoutes() {
        Router router;
        const MapCollection maps({m_choices});
        use(router, maps);
        std::vector<std::size_t> counts;
        std::vector<uint64_t> current;
        connect(&router, &Router::routesChanged, &router, [&] {
            counts.push_back(router.routes().size());
            current.push_back(router.result()->number);
        });
        router.setDestination(stop(east));
        QTRY_COMPARE(router.routes().size(), 3);
        QCOMPARE(counts, std::vector<std::size_t>({1, 2, 3}));
        QVERIFY(std::ranges::all_of(current, [&](uint64_t number) { return number == current.front(); }));
        QCOMPARE(names(*router.result()).at(1), "Motorway");

        /* another option starts over */
        router.setOptions({RoadKind::Motorway});
        QTRY_COMPARE(names(*router.result()).at(1), "Trunk Road");
        QTRY_COMPARE(router.routes().size(), 2);
        router.setOptions({});
        QTRY_COMPARE(router.routes().size(), 3);
        router.setMaps({});
    }

    /** The search for the others ends with the maps, the destination or the options that it was for */
    void otherRoutesAreCanceled() {
        for (int i = 0; i < 30; i++) {
            Map map = package("replaced", "choices.tar", 45.5, 45.7);
            QVERIFY(map && map.routing());
            const std::weak_ptr<NavitRoutingData> data = map.routing();
            {
                Router router;
                use(router, MapCollection({map}));
                map = {};
                router.setDestination(stop(east));
                std::this_thread::sleep_for(std::chrono::microseconds(150 * i));
                QCoreApplication::processEvents();
                if (i % 3 == 0) router.setDestination(stop(quay));
                if (i % 3 == 1) router.setOptions({RoadKind::Toll});
                if (i % 3 == 2) router.setMaps({});
                std::this_thread::sleep_for(std::chrono::microseconds(100 * i));
                QCoreApplication::processEvents();
                router.setMaps({});
                router.waitForIdle();
                QCoreApplication::processEvents();
                router.setDestinations({});
            }
            QVERIFY(data.expired());
            /* nothing has it open, Windows wouldn't delete it otherwise */
            QVERIFY(QDir(m_dir.filePath("replaced")).removeRecursively());
        }

        /* the routes only need the package themselves */
        const std::atomic<bool> canceled = true;
        RoutingBackend::Answer answer =
            PackageRouting(m_choices).calculate({.request = request(west, east), .wantsMore = true}, nullptr);
        QVERIFY(answer.more);
        QVERIFY(!answer.more->next(&canceled));
        QVERIFY(answer.more->next(nullptr));
        QVERIFY(!PackageRouting(m_choices).calculate({.request = request(west, east)}, nullptr).more);
    }

    /** The choice of the driver stays when there is a new route on the way, for example after a stop */
    void staysOnTheChosenRoute() {
        PackageRouting routing(m_choices);
        const std::vector<RouteResult> routes = calculateAll(request(west, east));
        QCOMPARE(routes.size(), 3);
        const auto chosen = std::make_shared<const RouteResult>(routes[2]);
        const RouteRequest again = request({45.6, -30.102}, east);
        const auto next = [&](int stay) {
            return routing.calculate({.request = again, .chosen = chosen, .stay = stay}, nullptr).route;
        };
        const RouteResult route = next(50);
        QCOMPARE(names(route), names(*chosen));
        /* its cost is the real one, so that it can be compared */
        const RouteResult fresh = calculateAll(again).at(2);
        QCOMPARE(names(fresh), names(route));
        QVERIFY(std::abs(route.cost - fresh.cost) <= fresh.cost / 1000);
        /* but not if it is much worse */
        QCOMPARE(names(next(1)), names(routes[0]));

        /* of another map */
        RouteResult foreign = *chosen;
        for (RouteSegment &segment : foreign.segments) segment.item.map = m_detour.routing()->streets()->id();
        QCOMPARE(
            names(
                routing
                    .calculate(
                        {.request = again, .chosen = std::make_shared<const RouteResult>(foreign), .stay = 50}, nullptr)
                    .route),
            names(routes[0]));

        /* all others are looked for, and the best one is one of them */
        RoutingBackend::Answer answer =
            routing.calculate({.request = again, .chosen = chosen, .stay = 50, .wantsMore = true}, nullptr);
        QCOMPARE(names(answer.route), names(*chosen));
        std::vector<QStringList> found;
        std::vector<bool> usual;
        while (const std::optional<RouteResult> other = answer.more->next(nullptr)) {
            found.push_back(names(*other));
            usual.push_back(other->isUsual);
        }
        QCOMPARE(found, std::vector<QStringList>({names(routes[0]), names(routes[1])}));
        /* with this one the driver takes back his choice */
        QCOMPARE(usual, std::vector<bool>({true, false}));
    }

    void routerStaysOnTheChosenRoute() {
        Router router;
        const MapCollection maps({m_choices});
        use(router, maps);
        router.setDestinations({stop({45.6, -29.838}), stop(east)});
        QTRY_COMPARE(router.routes().size(), 3);
        const auto isOnTrunkRoad = [](const RouteResult &route) { return names(route).contains("Trunk Road"); };
        uint64_t number = 0;
        for (const auto &route : router.routes()) {
            if (isOnTrunkRoad(*route)) number = route->number;
        }
        QVERIFY(router.chooseRoute(number, false));
        QVERIFY(isOnTrunkRoad(*router.result()));

        /* the vehicle is beside the route: a new one, but not to the motorway */
        router.setPosition(at({45.6005, -30.1045}), projection_mg, false);
        QVERIFY(router.result()->number != number);
        QVERIFY(isOnTrunkRoad(*router.result()));
        router.setPosition(at({45.6002, -30.1015}), projection_mg, false);
        router.computeSync();
        QVERIFY(isOnTrunkRoad(*router.result()));
        router.setMaps({});
    }

    /** The driver has chosen a way, then he adds a stop, removes it, and looks at another place */
    void routerKeepsTheChoiceWithOtherStops() {
        Router router;
        use(router, MapCollection({m_choices}));
        router.setDestination(stop(east));
        QTRY_COMPARE(router.routes().size(), 3);
        const auto isOnTrunkRoad = [&] { return names(*router.result()).contains("Trunk Road"); };
        const std::vector<std::shared_ptr<const RouteResult>> routes = router.routes();
        for (const auto &route : routes) {
            if (names(*route).contains("Trunk Road")) QVERIFY(router.chooseRoute(route->number, false));
        }
        QVERIFY(isOnTrunkRoad());
        const std::shared_ptr<const RouteResult> chosen = router.result();
        const std::shared_ptr<RememberedRoute> trip = router.remember();

        /* a stop behind the place where the ways meet, and then one before them */
        router.setDestinations({stop({45.6, -29.838}), stop(east)}, false);
        QCOMPARE(router.result()->waypoints.size(), 2);
        QVERIFY(isOnTrunkRoad());
        router.setDestinations({stop({45.6, -30.103}), stop({45.6, -29.838}), stop(east)}, false);
        QCOMPARE(router.result()->waypoints.size(), 3);
        QVERIFY(isOnTrunkRoad());
        router.removeNthWaypoint(1, false);
        QCOMPARE(router.result()->waypoints.size(), 2);
        QVERIFY(isOnTrunkRoad());

        /* the mill is somewhere else, and the way to it is a new one */
        router.setDestination(stop(mill), false);
        QVERIFY(router.result()->isUsual);
        const QSignalSpy statuses(&router, &Router::statusChanged);
        router.setDestinations({stop(east)}, true, trip);
        /* nothing was calculated, and the other ways are there as well */
        QVERIFY(!router.isRunning());
        QCOMPARE(router.result(), chosen);
        QCOMPARE(router.routes(), routes);
        for (const auto &status : statuses) QCOMPARE(status[0].value<RouteStatus>(), RouteStatus::Done);
        router.setMaps({});
        QVERIFY(!trip->route);
    }
};

QTEST_GUILESS_MAIN(TestPackageOptions)
#include "testPackageOptions.moc"
