#include <QDateTime>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"

namespace {

Point2i at(const GeoCoord &place) { return *from_geo(projection_mg, place); }
RouteWaypoint stop(const GeoCoord &place) { return {at(place), projection_mg, {}}; }

/* The rows of faster() in data/routing/make_town.py: a main road, and many lanes that are faster */
constexpr double a_little = 47, clearly = 47.1, long_way = 47.2, long_and_clearly = 47.3, longer_lanes = 47.4,
                 only_destinations = 47.5, a_bit_longer = 47.6, crossing = 47.7, forbidden_turn = 47.8, island = 47.9,
                 estate = 48;

/** @param meters From the beginning of the main road and the lanes to the east */
GeoCoord place(double row, double meters) { return {row, -30 + meters / (111195 * std::cos(row * M_PI / 180))}; }
GeoCoord west(double row) { return place(row, -1000); }
/** Behind the end of the main road and the lanes, which is where faster() has it for this row */
GeoCoord east(double row) {
    double length = 6000;
    if (row == long_way || row == long_and_clearly) length = 36000;
    if (row == longer_lanes) length = 5400;
    if (row == a_bit_longer) length = 5800;
    return place(row, length + 500);
}

bool is_lane(const RouteSegment &segment) { return segment.names.name.startsWith(QStringLiteral("Lane")); }
bool is_main(const RouteSegment &segment) { return segment.names.name == QStringLiteral("Main Road"); }
bool is_on_lanes(const RouteResult &route) { return std::ranges::any_of(route.segments, is_lane); }
bool is_on_main(const RouteResult &route) { return std::ranges::any_of(route.segments, is_main); }

/** The vehicle is in the middle of a street, and drives in the direction of the route */
TrackingUpdate on(const RouteSegment &segment) {
    const Point2i a = segment.coords[0], b = segment.coords[1];
    TrackingUpdate ret;
    ret.pro = projection_mg;
    ret.snappedMapCoord = {(a.x + b.x) / 2, (a.y + b.y) / 2};
    ret.matchedItem = segment.item;
    ret.streetDirection = segment.direction;
    ret.matchedDirection = bearing(a, b) + (segment.direction < 0 ? 180 : 0);
    ret.confidence = 100;
    ret.speed = 50;
    return ret;
}
double minutes(const RouteResult &route) { return route.totalTime / 600.; }

}  // namespace

/** Which route is the first one if the preferred one is slower than another. On the data of a map package. */
class TestFirstRoute : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    VehicleProfile m_car;
    Map m_map;

    RouteRequest request(const GeoCoord &from, const GeoCoord &to) const {
        return {.start = {at(from)}, .waypoints = {stop(to)}, .profile = m_car};
    }
    RouteResult calculate(const RouteRequest &request) const {
        return PackageRouting(m_map).calculate({.request = request}, nullptr).route;
    }
    /** @param alternatives How many the driver can choose from besides the first one */
    void use(Router &router, const GeoCoord &from, const GeoCoord &to, int alternatives = 2) const {
        router.setAlternatives(alternatives);
        const MapCollection maps({m_map});
        router.setMaps(maps, PackageRouting::of(maps));
        router.setProfile(&m_car);
        router.setPosition(at(from), projection_mg, false);
        router.setDestination(stop(to), false);
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid() && MapFixture::init());
        QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
        PackageFolder folder("xx-one", "faster");
        folder.routing = PackageFolder::dataOf("faster.tar");
        folder.set(
            "area", PackageFolder::area({{-30.1, 46.9}, {-29.4, 46.9}, {-29.4, 48.1}, {-30.1, 48.1}, {-30.1, 46.9}}));
        folder.set("timezones", QJsonArray{"Europe/London"});
        folder.describeFiles();
        const QString path = m_dir.filePath("faster");
        QVERIFY(folder.write(path));
        m_map = Map::open({.type = "package", .path = path});
        QVERIFY(m_map && m_map.routing() && m_map.routing()->streets());

        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
        }
        QVERIFY(!m_car.roads.empty());
    }

    /** 45 seconds and 5 % of the time. The driver can still choose the other one. */
    void clearlyFasterRouteIsTheFirst_data() {
        QTest::addColumn<double>("row");
        QTest::addColumn<bool>("lanesFirst");
        /* how much faster the lanes are, in minutes, and as a part of the time on the main road */
        QTest::addColumn<double>("least");
        QTest::addColumn<double>("most");
        QTest::addColumn<bool>("enoughOfTheTime");
        QTest::newRow("less than 45 seconds") << a_little << false << 0.5 << 0.74 << true;
        QTest::newRow("more than 45 seconds") << clearly << true << 0.76 << 0.99 << true;
        QTest::newRow("less than 5 %") << long_way << false << 1.1 << 1.9 << false;
        QTest::newRow("more than 5 %") << long_and_clearly << true << 1.9 << 2.7 << true;
        QTest::newRow("3 % longer") << a_bit_longer << true << 0.9 << 1.1 << true;
        QTest::newRow("faster, but longer") << longer_lanes << false << 1.2 << 3. << true;
    }
    void clearlyFasterRouteIsTheFirst() {
        QFETCH(double, row);
        QFETCH(bool, lanesFirst);
        QFETCH(double, least);
        QFETCH(double, most);
        QFETCH(bool, enoughOfTheTime);
        Router router;
        use(router, west(row), east(row));
        const auto routes = router.routes();
        QVERIFY(!routes.empty());
        QCOMPARE(is_on_lanes(*routes[0]), lanesFirst);
        QCOMPARE(routes[0], router.result());
        QVERIFY(routes[0]->isUsual);
        /* it is also the one without the overview, like for a new route on the way */
        QCOMPARE(is_on_lanes(calculate(request(west(row), east(row)))), lanesFirst);

        QCOMPARE(routes.size(), 2);
        QCOMPARE(is_on_lanes(*routes[1]), !lanesFirst);
        QVERIFY(!routes[1]->isUsual);
        const RouteResult &lanes = *routes[lanesFirst ? 0 : 1], &main = *routes[lanesFirst ? 1 : 0];
        const double saved = minutes(main) - minutes(lanes);
        QVERIFY2(saved >= least && saved <= most, qPrintable(QString::number(saved)));
        QCOMPARE(saved >= 0.05 * minutes(main), enoughOfTheTime);
        QCOMPARE(lanes.totalDistance < main.totalDistance, row != longer_lanes && row != a_bit_longer);
        /* otherwise there would be nothing to decide */
        QVERIFY(lanes.cost > main.cost);
    }

    /** The lanes save as much as in the row where they are the first route, but nobody is sent there */
    void closedStreetsAreNotUsed() {
        Router router;
        use(router, west(only_destinations), east(only_destinations));
        QCOMPARE(router.routes().size(), 1);
        QVERIFY(!is_on_lanes(*router.result()));
        const RouteResult open = calculate(request(west(clearly), east(clearly)));
        QVERIFY(is_on_lanes(open));
        QVERIFY(minutes(*router.result()) > minutes(open) + 0.76);
    }

    /** The end of the route may be there, but the lanes that are only for destinations are still no shortcut */
    void destinationIsInAStreetForDestinations() {
        for (const double row : {clearly, only_destinations}) {
            GeoCoord yard = place(row, 6000 + 0.01 * 111195 * std::cos(row * M_PI / 180));
            yard.lat -= 0.0012;
            const RouteResult route = calculate(request(west(row), yard));
            QCOMPARE(route.status, RouteStatus::Done);
            QCOMPARE(route.segments.back().names.name, "Yard");
            QCOMPARE(is_on_lanes(route), row == clearly);
        }
    }

    /** Each new route on the way is the same one, also when the rest is too short for a clear difference */
    void staysTheSameOnTheWay() {
        for (const double row : {a_little, clearly}) {
            const bool on_lanes = row == clearly;
            RouteRequest request = this->request(west(row), east(row));
            const RouteResult first = calculate(request);
            QCOMPARE(is_on_lanes(first), on_lanes);
            for (const RouteSegment &segment : first.segments) {
                if (segment.names.name == "East Road") break;
                request.start.point = segment.coords.front();
                request.start.street = segment.item;
                request.start.streetDirection = segment.direction;
                const RouteResult route = calculate(request);
                QCOMPARE(route.status, RouteStatus::Done);
                /* the vehicle is at the junction in the west until it has left it */
                if (segment.names.name != "West Road") QCOMPARE(is_on_lanes(route), on_lanes);
                QVERIFY(route.totalTime <= first.totalTime);
            }
        }
    }

    /**
     * The main road crosses the lanes in the middle, so there is a choice again on the way. From there on the lanes
     * save less than 45 seconds, but that is no reason to change to the main road.
     */
    void newCalculationKeepsTheRoute_data() {
        QTest::addColumn<bool>("isChosen");
        QTest::newRow("nobody has chosen") << false;
        QTest::newRow("the driver has tapped on the first route") << true;
    }
    void newCalculationKeepsTheRoute() {
        QFETCH(bool, isChosen);
        Router router;
        use(router, west(crossing), east(crossing));
        const std::shared_ptr<const RouteResult> first = router.result();
        QVERIFY(is_on_lanes(*first) && !is_on_main(*first));
        if (isChosen) QVERIFY(router.chooseRoute(first->number, false));

        bool wouldChange = false;
        int lanes = 0;
        for (const RouteSegment &segment : first->segments) {
            if (!is_lane(segment)) continue;
            router.setPositionFromTracking(on(segment), false);
            const uint64_t number = router.result()->number;
            RouteRequest request = this->request(west(crossing), east(crossing));
            request.start = {.point = on(segment).snappedMapCoord};
            request.start.street = segment.item;
            request.start.streetDirection = segment.direction;
            wouldChange |= is_on_main(calculate(request));
            /* it has nothing to do with the route, but the router doesn't know that */
            router.setTrafficPenalties({{.item = first->segments[0].item, .delay = 100 + ++lanes}}, false);
            QVERIFY(router.result()->number != number);
            QVERIFY2(!is_on_main(*router.result()), qPrintable(segment.names.name));
            QVERIFY(router.result()->isUsual);
            QCOMPARE(router.routes().front(), router.result());
        }
        QCOMPARE(lanes, 24);
        QVERIFY(wouldChange);
        /* there is no route to keep for another trip */
        router.setDestination(stop(place(crossing, 6600)), false);
        QVERIFY(is_on_main(*router.result()) || router.result()->segments.front().names.name == "Lane 24");
    }

    /** The way that nobody has chosen stays too. Without the last route it would change to the main road: from the
     * crossing on the lanes save less than 45 seconds. */
    void newStopKeepsTheRoute() {
        Router router;
        use(router, west(crossing), east(crossing));
        const std::shared_ptr<const RouteResult> first = router.result();
        QVERIFY(is_on_lanes(*first) && !is_on_main(*first));
        /* in the middle of the lanes, somewhat behind the crossing */
        const auto middle = std::ranges::find_if(first->segments, [&](const RouteSegment &s) {
            return is_lane(s) && s.distanceTo > first->totalDistance / 2;
        });
        QVERIFY(middle != first->segments.end());
        const RouteWaypoint here{middle->coords.back(), projection_mg, {}};
        router.setDestinations({here, stop(east(crossing))}, false);
        QCOMPARE(router.result()->status, RouteStatus::Done);
        QCOMPARE(router.result()->waypoints.size(), 2);
        QVERIFY(!is_on_main(*router.result()));
        QVERIFY(std::abs(router.result()->totalTime - first->totalTime) < 100);
    }

    /** The vehicle leaves the lanes, or the position is wrong for a moment. Where the ways meet it goes on there. */
    void comesBackToTheRoute() {
        Router router;
        use(router, west(crossing), east(crossing));
        const auto routes = router.routes();
        QCOMPARE(routes.size(), 2);
        QVERIFY(is_on_lanes(*routes[0]) && !is_on_main(*routes[0]));
        const auto main = std::ranges::find_if(routes[1]->segments, is_main);
        QVERIFY(main != routes[1]->segments.end());
        router.setPositionFromTracking(on(*std::ranges::find_if(routes[0]->segments, is_lane)), false);
        QCOMPARE(router.result(), routes[0]);

        router.setPositionFromTracking(on(*main), false);
        const std::shared_ptr<const RouteResult> next = router.result();
        QVERIFY(next != routes[0]);
        QVERIFY(is_main(next->segments.front()));
        QCOMPARE(std::ranges::count_if(next->segments, is_main), 1);
        QCOMPARE(std::ranges::count_if(next->segments, is_lane), 12);
    }

    /** The lanes are only faster with a turn that is forbidden during the day. The driver would never know about it. */
    void forbiddenTurnIsNotUsed() {
        for (const int hour : {3, 11}) {
            RouteRequest request = this->request(place(forbidden_turn, -200), place(forbidden_turn, 3200));
            request.departure = QDateTime(QDate(2027, 1, 13), QTime(hour, 0), QTimeZone::UTC);
            const RouteResult route = calculate(request);
            QCOMPARE(route.status, RouteStatus::Done);
            QCOMPARE(is_on_lanes(route), hour == 3);
        }
    }

    /** Valhalla adds a lot to the cost because there is a closer street, that is no reason against the lanes */
    void nearestStreetIsNotConnected() {
        GeoCoord beside = east(island);
        beside.lat += 0.0026;
        const RouteResult route = calculate(request(west(island), beside));
        QCOMPARE(route.status, RouteStatus::Done);
        QCOMPARE(route.segments.back().names.name, "East Road");
        QVERIFY(is_on_lanes(route));
    }

    /** Valhalla only finds a way through such a street if there is no other one, and then it searches again */
    void streetForDestinationsIsTheOnlyWay() {
        const RouteResult route = calculate(request(west(estate), east(estate)));
        QCOMPARE(route.status, RouteStatus::Done);
        QVERIFY(is_on_lanes(route));
    }

    /** The driver wants the main road, so a new route doesn't change that */
    void choiceOfTheDriverStays() {
        Router router;
        use(router, west(clearly), east(clearly));
        QCOMPARE(router.routes().size(), 2);
        QVERIFY(is_on_lanes(*router.result()));
        const uint64_t number = router.routes()[1]->number;
        QVERIFY(router.chooseRoute(number, false));
        QVERIFY(!is_on_lanes(*router.result()));
        /* the usual one is still the first in the list, although it costs more */
        QVERIFY(is_on_lanes(*router.routes()[0]));

        GeoCoord beside = west(clearly);
        beside.lat += 0.0006;
        beside.lng += 0.003;
        router.setPosition(at(beside), projection_mg, false);
        router.computeSync();
        QVERIFY(router.result()->number != number);
        QVERIFY(!is_on_lanes(*router.result()));
        /* and for another trip it starts over */
        router.setDestination(stop(place(clearly, 6600)), false);
        QVERIFY(is_on_lanes(*router.result()));
    }

    /** It is told that there is no way, the second search doesn't hide it */
    void otherRowsAreNotConnected() {
        const RouteResult route = calculate(request(west(clearly), east(long_way)));
        QVERIFY(route.status != RouteStatus::Done);
        QVERIFY(!route.error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestFirstRoute)
#include "testFirstRoute.moc"
