#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/geometry.h"
#include "core/maneuver.h"
#include "core/map_set.h"
#include "core/navigation.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/region_package.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "street_network.h"

namespace {

Point2i at(const GeoCoord &place) { return *from_geo(projection_mg, place); }
RouteWaypoint stop(const GeoCoord &place) { return {at(place), projection_mg, {}}; }

/* Places in data/routing/junctions.osm, it has a drawing of them */
constexpr GeoCoord south{45.2970, -29.9000}, east{45.3000, -29.8950}, north{45.3035, -29.9000}, west{45.3000, -29.9050},
    hill{45.3080, -29.9000}, back{45.3100, -29.9050}, high{45.3050, -29.9080}, market{45.3050, -29.8980},
    ring{45.3050, -29.8870}, long_road{45.2950, -29.9050}, far_road{45.3000, -29.8810};

bool is_same(const RouteResult &a, const RouteResult &b) {
    return std::ranges::equal(a.segments, b.segments, [](const RouteSegment &x, const RouteSegment &y) {
        return x.item == y.item && x.direction == y.direction && x.coords == y.coords &&
               std::abs(x.duration - y.duration) <= 1; /* the parts of a street are rounded */
    });
}

double length_of(const PointList &line) { return polyline_length(projection_mg, line); }

}  // namespace

/** Routes on the data of a map package: what the engine finds has to be a complete route of Navit */
class TestPackageRouting : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    VehicleProfile m_car, m_shortest, m_truck, m_bike;
    Map m_map;

    static PackageFolder package() {
        PackageFolder ret("xx-one", "Junctions");
        ret.routing = PackageFolder::dataOf("junctions.tar");
        ret.set(
            "area",
            PackageFolder::area({{-29.92, 45.29}, {-29.88, 45.29}, {-29.88, 45.32}, {-29.92, 45.32}, {-29.92, 45.29}}));
        ret.describeFiles();
        return ret;
    }
    static Map openPackage(const QString &path) { return Map::open({.type = "package", .path = path}); }

    RouteRequest request(const GeoCoord &from, const std::vector<GeoCoord> &to) const {
        RouteRequest ret{.start = {at(from)}, .profile = m_car};
        for (const GeoCoord &place : to) ret.waypoints.push_back(stop(place));
        return ret;
    }
    RouteResult calculate(const RouteRequest &request, const std::atomic<bool> *canceled = nullptr) const {
        return PackageRouting(m_map).calculate({.request = request}, canceled).route;
    }

    /** Let the vehicle drive on a street of a route, into the same direction or the other one */
    static void driveOn(RouteRequest &request, const RouteSegment &segment, bool same) {
        request.start.street = segment.item;
        request.start.streetDirection = same ? segment.direction : -segment.direction;
    }

    /** The names of the streets, each one only once */
    static QStringList names(const RouteResult &route) {
        QStringList ret;
        for (const RouteSegment &segment : route.segments) {
            if (ret.isEmpty() || ret.back() != segment.names.name) ret.append(segment.names.name);
        }
        return ret;
    }

    /** What the rest of Navit needs from any route */
    void verify(const RouteResult &route, const RouteRequest &request) const {
        QCOMPARE(route.error, QString());
        QCOMPARE(route.status, RouteStatus::Done);
        QVERIFY(!route.segments.empty());
        QCOMPARE(route.waypoints, request.waypoints);
        QCOMPARE(route.maps, std::vector{m_map});
        /* the places are on the streets */
        QCOMPARE_LE(map_distance(projection_mg, route.segments.front().coords.front(), request.start.point), 1.5);
        QCOMPARE_LE(
            map_distance(projection_mg, route.segments.back().coords.back(), request.waypoints.back().point), 1.5);

        const std::unique_ptr<ItemReader> reader = m_map.routing()->streets()->read(std::nullopt);
        double length = 0;
        int duration = 0, meters = 0, leg = 0;
        for (std::size_t i = 0; i < route.segments.size(); i++) {
            const RouteSegment &segment = route.segments[i];
            QVERIFY(segment.coords.size() > 1);
            if (i) QCOMPARE(segment.coords.front(), route.segments[i - 1].coords.back());
            length += length_of(segment.coords);
            meters += segment.length;
            duration += segment.duration;
            QCOMPARE_LE(std::abs(length - meters), 1 + 0.1 * static_cast<double>(i + 1));
            QCOMPARE(segment.duration, travel_time(segment.length, segment.speed, segment.delay));
            QVERIFY(segment.duration > 0 && segment.speed > 0 && segment.speed < 150);

            /* a street of the map that Tracking has too, and that is allowed */
            QVERIFY(segment.item.map == m_map.routing()->streets()->id());
            QVERIFY(reader->find({segment.item.id_hi, segment.item.id_lo}));
            MapItem item(*reader);
            QCOMPARE(item.type(), segment.item.type);
            QCOMPARE(item.text(attr_street_name), segment.names.name);
            QCOMPARE(item.number(attr_flags).value_or(0), segment.flags);
            QVERIFY(std::abs(segment.direction) == 1);
            QVERIFY(request.profile.allows(segment.flags, segment.direction > 0));

            QVERIFY(segment.legIndex == leg || segment.legIndex == leg + 1);
            leg = segment.legIndex;
            for (const RouteBranch &branch : segment.branches) QVERIFY(branch.type != type_none);
        }
        QCOMPARE(leg + 1, static_cast<int>(request.waypoints.size()));
        QCOMPARE(route.totalDistance, meters);
        QCOMPARE(route.totalTime, duration);
        const std::vector<RouteManeuver> maneuvers = find_maneuvers(route);
        QVERIFY(!maneuvers.empty());
        QCOMPARE(maneuvers.back().action, ManeuverAction::Arrive);
        QCOMPARE(
            std::ranges::count(maneuvers, ManeuverAction::Waypoint, &RouteManeuver::action),
            static_cast<std::ptrdiff_t>(request.waypoints.size()) - 1);
    }

    /** What a driver has to do who begins in the right direction */
    static std::vector<RouteManeuver> maneuvers(const RouteResult &route) {
        std::vector<RouteManeuver> ret = find_maneuvers(route);
        std::erase_if(ret, &RouteManeuver::onlyTurnAround);
        return ret;
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid() && MapFixture::init());
        QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
        QVERIFY(package().write(m_dir.filePath("junctions")));
        m_map = openPackage(m_dir.filePath("junctions"));
        QVERIFY(m_map && m_map.routing() && m_map.routing()->streets());

        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_car = profile;
            if (profile.name == "car_shortest") m_shortest = profile;
            if (profile.name == "Truck") m_truck = profile;
            if (profile.name == "bike") m_bike = profile;
        }
        for (const VehicleProfile &profile : {m_car, m_shortest, m_truck, m_bike}) QVERIFY(!profile.roads.empty());
    }

    void findsTheWay_data() {
        QTest::addColumn<GeoCoord>("from");
        QTest::addColumn<std::vector<GeoCoord>>("to");
        QTest::addColumn<QStringList>("streets");

        QTest::newRow("one street") << high << std::vector{GeoCoord{45.3050, -29.9020}} << QStringList{"High Street"};
        QTest::newRow("a turn") << high << std::vector{north} << QStringList{"High Street", "North Road"};
        QTest::newRow("no left turn") << north << std::vector{high}
                                      << QStringList{"North Road", "Hill Road", "Back Road", "High Street"};
        QTest::newRow("a roundabout") << south << std::vector{east}
                                      << QStringList{"South Road", "Round Square", "East Road"};
        QTest::newRow("a one-way street")
            << west << std::vector{north} << QStringList{"West Road", "Round Square", "North Road"};
        QTest::newRow("not against a one-way street")
            << south << std::vector{west} << QStringList{"South Road", "Long Road", "West Road"};
        QTest::newRow("around because the place is behind in a one-way street")
            << GeoCoord{45.3000, -29.9030} << std::vector{GeoCoord{45.3000, -29.9070}}
            << QStringList{"West Road", "Round Square", "North Road", "Hill Road",
                           "Back Road", "Link Road",    "West Road"};
        QTest::newRow("into a loop") << market << std::vector{ring} << QStringList{"Market Street", "Ring Close"};
        QTest::newRow("out of a loop") << ring << std::vector{market} << QStringList{"Ring Close", "Market Street"};
        QTest::newRow("over a stop") << south << std::vector{hill, back}
                                     << QStringList{
                                            "South Road", "Round Square", "North Road", "Hill Road", "Back Road"};
        QTest::newRow("two stops") << south << std::vector{east, hill, market}
                                   << QStringList{"South Road", "Round Square", "East Road",    "Round Square",
                                                  "North Road", "Hill Road",    "Market Street"};
    }
    void findsTheWay() {
        QFETCH(GeoCoord, from);
        QFETCH(std::vector<GeoCoord>, to);
        const RouteRequest request = this->request(from, to);
        const RouteResult route = calculate(request);
        verify(route, request);
        QTEST(names(route), "streets");
        QVERIFY(!route.startReverse);
        /* each leg ends at its place */
        for (std::size_t i = 0; i + 1 < route.segments.size(); i++) {
            const RouteSegment &segment = route.segments[i];
            if (segment.legIndex == route.segments[i + 1].legIndex) continue;
            const Point2i place = request.waypoints[static_cast<std::size_t>(segment.legIndex)].point;
            QCOMPARE_LE(map_distance(projection_mg, segment.coords.back(), place), 1.5);
        }
    }

    void bothWaysOnOneStreet() {
        const GeoCoord a{45.2950, -29.9020}, b{45.2950, -29.9070};
        for (const auto &[from, to] : {std::pair{a, b}, std::pair{b, a}}) {
            const RouteRequest request = this->request(from, {to});
            const RouteResult route = calculate(request);
            verify(route, request);
            QCOMPARE(route.segments.size(), std::size_t(1));
            QCOMPARE_LE(std::abs(route.totalDistance - 391), 1);
        }
        /* and a very short one */
        const RouteRequest request = this->request(a, {{45.2950, -29.90201}});
        const RouteResult route = calculate(request);
        QCOMPARE(route.status, RouteStatus::Done);
        QCOMPARE(route.segments.size(), std::size_t(1));
        QCOMPARE_LE(route.totalDistance, 2);
    }

    void knowsTheRoundabouts() {
        for (const auto &[to, exit, angle] : {std::tuple{east, 1, 90}, std::tuple{north, 2, 0}}) {
            const RouteResult route = calculate(request(south, {to}));
            const RouteManeuver maneuver = maneuvers(route).front();
            QCOMPARE(maneuver.action, ManeuverAction::RoundaboutExit);
            QCOMPARE(maneuver.exitNumber, exit);
            QCOMPARE_LE(std::abs(maneuver.roundaboutTurn - angle), 20);
            QVERIFY(!maneuver.roundaboutLeft);

            QCOMPARE(route.roundabouts.size(), std::size_t(1));
            const PointList &line = route.roundabouts.front().line;
            QCOMPARE(route.segments[route.roundabouts.front().firstSegment].names.name, "Round Square");
            QCOMPARE(line.front(), line.back());
            QCOMPARE_LE(std::abs(length_of(line) - 183), 3.);
        }
    }

    /** They decide whether there is an instruction */
    void knowsTheOtherRoads() {
        const RouteResult route = calculate(request(high, {market}));
        QCOMPARE(names(route), QStringList({"High Street", "Market Street"}));
        const std::vector<RouteBranch> &branches = route.segments.front().branches;
        QCOMPARE(branches.size(), std::size_t(2));
        for (const RouteBranch &branch : branches) {
            QCOMPARE(branch.type, type_street_3_city);
            QVERIFY(branch.isDrivable && !branch.isOneway && !branch.isRoundabout);
            QCOMPARE_LE(std::abs(std::remainder(branch.bearing, 180)), 1.);
        }
        QVERIFY(branches[0].bearing != branches[1].bearing);

        /* nobody can go from the roundabout to West Road, but it is there */
        const RouteResult around = calculate(request(north, {south}));
        const auto before = std::ranges::find_if(around.segments, [](const RouteSegment &segment) {
            return std::ranges::any_of(
                segment.branches, [](const RouteBranch &b) { return b.isOneway && !b.isRoundabout; });
        });
        QVERIFY(before != around.segments.end());
        QCOMPARE(before->names.name, "Round Square");
        QVERIFY(!before->branches.front().isDrivable);

        /* a path isn't a road for cars */
        const RouteResult straight = calculate(request(market, {{45.3050, -29.8920}}));
        QCOMPARE(maneuvers(straight).size(), std::size_t(1));
        for (const RouteSegment &segment : straight.segments) QVERIFY(segment.branches.empty());
    }

    void hasNamesAndTimes() {
        const RouteResult route = calculate(request(south, {north}));
        const RouteSegment &first = route.segments.front();
        QCOMPARE(first.names.systematic, "A1");
        QCOMPARE(first.speedLimit, 50);
        QCOMPARE_LE(first.speed, 50);
        QCOMPARE(first.item.type, type_street_3_city);
        QCOMPARE_LE(std::abs(first.length - 301), 2);
        QCOMPARE(route.segments.back().names.name, "North Road");
        /* shared by the segments of a street */
        const RouteResult hill_and_back = calculate(request(north, {hill}));
        QCOMPARE(
            hill_and_back.segments.front().names.systematic.constData(),
            hill_and_back.segments.back().names.systematic.constData());
    }

    /** It goes on in its direction if that isn't much longer */
    void startsInTheDirectionOfTheVehicle() {
        const GeoCoord destination{45.3050, -29.9090};
        RouteRequest request = this->request(back, {destination});
        const RouteResult shortest = calculate(request);
        QCOMPARE(names(shortest), QStringList({"Back Road", "High Street"}));

        driveOn(request, shortest.segments.front(), true);
        const RouteResult same = calculate(request);
        verify(same, request);
        QVERIFY(is_same(same, shortest) && !same.startReverse);

        driveOn(request, shortest.segments.front(), false);
        const RouteResult other = calculate(request);
        verify(other, request);
        QCOMPARE(names(other), QStringList({"Back Road", "Hill Road", "High Street"}));
        QCOMPARE(other.segments.front().item, shortest.segments.front().item);
        QCOMPARE(other.segments.front().direction, -shortest.segments.front().direction);
        QVERIFY(!other.startReverse);
        QCOMPARE_GT(other.totalDistance, shortest.totalDistance);

        /* only the street is known, the vehicle hasn't moved yet */
        request.start.streetDirection = 0;
        QVERIFY(is_same(calculate(request), shortest));
    }

    /** There is no other way for a long time */
    void turnsAroundIfNecessary() {
        RouteRequest request = this->request(north, {east});
        const RouteResult ahead = calculate(request);
        QCOMPARE(names(ahead), QStringList({"North Road", "Round Square", "East Road"}));
        driveOn(request, ahead.segments.front(), false);
        const RouteResult route = calculate(request);
        verify(route, request);
        QVERIFY(is_same(route, ahead));
        QVERIFY(route.startReverse);
        QVERIFY(find_maneuvers(route).front().onlyTurnAround);
        /* the driver sees how long the way is, without what the turn has cost in the search */
        QCOMPARE_LE(std::abs(route.totalTime - ahead.totalTime), 1);
    }

    /** Tracking doesn't go farther than to the last point of a street, so this is where a vehicle at a junction is */
    void startsAtTheEndOfAStreet_data() {
        QTest::addColumn<int>("direction"); /* on Hill Road, 1 is to the north */
        QTest::addColumn<bool>("isAtItsEnd");
        QTest::addColumn<GeoCoord>("to");
        QTest::addColumn<QStringList>("streets");
        QTest::addColumn<bool>("turnsAround");

        QTest::newRow("into the next street") << 1 << true << back << QStringList{"Back Road"} << false;
        QTest::newRow("farther") << 1 << true << high << QStringList{"Back Road", "High Street"} << false;
        QTest::newRow("into the next street in the south")
            << -1 << true << market << QStringList{"Market Street"} << false;
        QTest::newRow("farther in the south")
            << -1 << true << ring << QStringList{"Market Street", "Ring Close"} << false;
        QTest::newRow("back on the same street") << 1 << true << hill << QStringList{"Hill Road"} << true;
        QTest::newRow("back") << 1 << true << market << QStringList{"Hill Road", "Market Street"} << true;
        QTest::newRow("ahead at the start") << 1 << false << back << QStringList{"Hill Road", "Back Road"} << false;
        /* it doesn't drive on Hill Road at all, but it has to turn around for that */
        QTest::newRow("back at the start") << 1 << false << market << QStringList{"Market Street"} << true;
        QTest::newRow("back at the start, farther")
            << 1 << false << ring << QStringList{"Market Street", "Ring Close"} << true;
    }
    void startsAtTheEndOfAStreet() {
        QFETCH(int, direction);
        QFETCH(bool, isAtItsEnd);
        QFETCH(GeoCoord, to);
        const GeoCoord upper{45.3100, -29.9000}, lower{45.3050, -29.9000};
        RouteRequest request = this->request((direction > 0) == isAtItsEnd ? upper : lower, {to});
        const RouteSegment street = calculate(this->request(hill, {upper})).segments.front();
        QCOMPARE(street.names.name, "Hill Road");
        driveOn(request, street, direction > 0);
        request.start.heading = direction > 0 ? 0 : 180;
        const RouteResult route = calculate(request);
        verify(route, request);
        QTEST(names(route), "streets");
        QTEST(route.startReverse, "turnsAround");
    }

    /** At the end of a dead end the only way is back */
    void turnsAroundInADeadEnd() {
        RouteRequest request = this->request({45.3000, -29.8803}, {east});
        driveOn(request, calculate(this->request(east, {far_road})).segments.back(), true);
        const RouteResult route = calculate(request);
        verify(route, request);
        QCOMPARE(route.segments.front().names.name, "Far Road");
        QVERIFY(route.startReverse);
    }

    /** The vehicle is beside another street that is closer, but it knows its own one */
    void startsInTheStreetOfTheVehicle() {
        RouteRequest request = this->request({45.3004, -29.9010}, {south});
        const RouteResult beside = calculate(request);
        QCOMPARE(beside.segments.front().names.name, "West Road");
        driveOn(request, calculate(this->request(north, {hill})).segments.front(), true);
        const RouteResult route = calculate(request);
        QCOMPARE(route.status, RouteStatus::Done);
        QCOMPARE(route.segments.front().names.name, "North Road");
    }

    /** Then nobody knows the street, but the vehicle still drives somewhere */
    void usesTheHeadingAfterAChangeOfTheMaps() {
        const GeoCoord destination{45.3050, -29.9090};
        RouteRequest request = this->request(back, {destination});
        request.start.lostStreet = true;
        request.start.heading = 270;
        QCOMPARE(names(calculate(request)), QStringList({"Back Road", "High Street"}));
        request.start.heading = 90;
        const RouteResult other = calculate(request);
        /* turned around, or driven on: but never as if it was in the right direction */
        QVERIFY(other.startReverse || names(other) == QStringList({"Back Road", "Hill Road", "High Street"}));
    }

    void avoidsRoads() {
        RouteRequest request = this->request(south, {west});
        QVERIFY(names(calculate(request)).contains("Long Road"));
        request.options.avoid = RoadKind::Unpaved;
        const RouteResult route = calculate(request);
        verify(route, request);
        QCOMPARE(
            names(route),
            QStringList(
                {"South Road", "Round Square", "North Road", "Hill Road", "Back Road", "Link Road", "West Road"}));
        /* the only way */
        request = this->request(south, {long_road});
        request.options.avoid = RoadKind::Unpaved;
        const RouteResult unpaved = calculate(request);
        verify(unpaved, request);
        QCOMPARE(names(unpaved), QStringList({"South Road", "Long Road"}));
        /* nothing of this is here */
        request.options.avoid = {RoadKind::Toll | RoadKind::Ferry | RoadKind::Motorway};
        QVERIFY(is_same(calculate(request), unpaved));
    }

    /** Also if the driver wants the shortest way */
    void avoidsMotorways() {
        const QStringList fast{"East Road", "Motorway", "Far Road"}, slow{"East Road", "Old Road", "Far Road"};
        for (const VehicleProfile &profile : {m_car, m_shortest, m_truck}) {
            RouteRequest request = this->request(east, {far_road});
            request.profile = profile;
            const RouteResult route = calculate(request);
            verify(route, request);
            QCOMPARE(names(route), fast);
            request.options.avoid = RoadKind::Motorway;
            const RouteResult other = calculate(request);
            verify(other, request);
            QCOMPARE(names(other), slow);
        }
    }

    /** It must not become an ordinary one because Valhalla doesn't know such big ones */
    void hugeVehicleIsStillTooHeavy() {
        RouteRequest request = this->request(east, {far_road});
        request.options.avoid = RoadKind::Motorway;
        request.profile = m_truck;
        QVERIFY(names(calculate(request)).contains("Old Road"));
        request.profile.weight = 120000;
        const RouteResult route = calculate(request);
        verify(route, request);
        QVERIFY(!names(route).contains("Old Road"));
    }

    /** Two minutes are the same for the shortest way, not 120 m */
    void shortestWayDoesNotTurnAroundEarly() {
        RouteRequest request = this->request(back, {{45.3050, -29.9090}});
        request.profile = m_shortest;
        const RouteResult shortest = calculate(request);
        QCOMPARE(names(shortest), QStringList({"Back Road", "High Street"}));
        driveOn(request, shortest.segments.front(), false);
        const RouteResult route = calculate(request);
        verify(route, request);
        QVERIFY(!route.startReverse);
        QCOMPARE_GT(route.totalDistance, shortest.totalDistance + 200);
    }

    void isUsedForItsRegionAndItsVehicles() {
        const PackageRouting routing(m_map);
        const GeoCoord outside{45.3, -29.8};
        QVERIFY(routing.hasProfile(m_car) && routing.hasProfile(m_truck) && !routing.hasProfile(m_bike));
        QVERIFY(routing.covers(std::vector{south, north, ring}));
        QVERIFY(!routing.covers(std::vector{south, outside}));

        QCOMPARE(PackageRouting::of(MapCollection({m_map, m_map})).size(), std::size_t(2));
        QVERIFY(PackageRouting::of(MapCollection({MapFixture::open("binfile", "search_test.bin")})).empty());
    }

    void tellsWhyThereIsNoRoute() {
        Router router;
        const MapCollection maps({m_map});
        router.setMaps(maps, PackageRouting::of(maps));
        router.setProfile(&m_car);
        router.setPosition(at(south), projection_mg);
        const auto error = [&](const GeoCoord &destination) {
            router.setDestination(stop(destination), false);
            return router.result()->error;
        };
        QCOMPARE(error(north), QString());
        QCOMPARE(router.result()->status, RouteStatus::Done);
        QVERIFY(!router.result()->maneuvers.empty());
        QCOMPARE(error({45.3, -29.8}), "The destination isn't in the map 'Junctions'. It needs another map.");
        QCOMPARE(router.result()->status, RouteStatus::NotFound);
        router.setProfile(&m_bike);
        QCOMPARE(error(north), "The map 'Junctions' has no routes for this kind of vehicle. Choose another one.");

        /* a map with streets may have the rest of the way, so nobody can say what is missing */
        router.setProfile(&m_car);
        const auto roads = std::make_shared<StreetNetwork>();
        roads->add({.coords = {at(south), at(north)}});
        const MapCollection both({m_map, Map(roads, {})});
        router.setMaps(both, PackageRouting::of(both));
        QCOMPARE(error({45.3, -29.8}), QString());
        /* all of the trip is in the package again */
        QCOMPARE(error(ring), QString());
        QVERIFY(router.result()->maps == std::vector{m_map});
        router.setMaps({});
    }

    /** The driver has to know what he can do. Nothing is said about a map that has nothing to do with the trip. */
    void explainsWhatIsMissing() {
        PackageFolder folder = package();
        folder.set("name", QJsonObject{{"en", "Elsewhere"}});
        folder.set(
            "area",
            PackageFolder::area({{-29.82, 45.29}, {-29.78, 45.29}, {-29.78, 45.32}, {-29.82, 45.32}, {-29.82, 45.29}}));
        QVERIFY(folder.write(m_dir.filePath("elsewhere")));
        const Map elsewhere = openPackage(m_dir.filePath("elsewhere"));
        const GeoCoord other{45.3, -29.8}, sea{45.3, -29.6};
        QVERIFY(elsewhere && elsewhere.package()->contains(other));
        const auto why = [&](const std::vector<Map> &maps, const std::vector<GeoCoord> &places,
                             const std::vector<bool> &others = {}) {
            return PackageRouting::whyNoRoute(MapCollection(maps), m_car, places, others);
        };

        QCOMPARE(why({}, {south, north}), QString());
        QCOMPARE(why({m_map}, {south, north}), QString());
        QCOMPARE(
            why({m_map}, {sea, south}), "The vehicle isn't in the map 'Junctions'. The route begins when it is there.");
        QCOMPARE(
            why({m_map}, {sea, sea}), "The vehicle isn't in the map 'Junctions'. The route begins when it is there.");
        QCOMPARE(why({m_map}, {south, sea}), "The destination isn't in the map 'Junctions'. It needs another map.");
        QCOMPARE(why({m_map}, {south, sea, north}), "A stop isn't in the map 'Junctions'. Remove it to get a route.");
        /* the order in the settings doesn't matter */
        for (const std::vector<Map> &maps : {std::vector{m_map, elsewhere}, std::vector{elsewhere, m_map}}) {
            QCOMPARE(why(maps, {sea, south}), "The vehicle isn't in any installed map.");
            QCOMPARE(why(maps, {south, sea}), "The destination isn't in any installed map.");
            QCOMPARE(why(maps, {south, sea, other}), "A stop isn't in any installed map. Remove it to get a route.");
            QCOMPARE(
                why(maps, {south, other}),
                "The vehicle and the destination are in different maps. Choose a place in 'Junctions' first.");
            QCOMPARE(
                why(maps, {other, south}),
                "The vehicle and the destination are in different maps. Choose a place in 'Elsewhere' first.");
            QCOMPARE(why(maps, {south, other, north}), "The places of this trip are in different maps.");
        }
        /* a map that isn't a package has no name */
        QCOMPARE(why({m_map}, {sea, south}, {true, false}), "The vehicle and the destination are in different maps.");
        QCOMPARE(why({m_map}, {south, sea}, {false, false}), "The destination isn't in any installed map.");
    }

    /** The user can switch it off, or its files can be damaged */
    void packageHasNoRoutes() {
        QVERIFY(package().write(m_dir.filePath("off")));
        Map map = openPackage(m_dir.filePath("off"));
        const PackageRouting routing(map);
        QVERIFY(routing.covers(std::vector{south, north}));
        map.setActive(false);
        QVERIFY(!routing.covers(std::vector{south, north}));
        const auto why = [&](const std::vector<Map> &maps) {
            return PackageRouting::whyNoRoute(MapCollection(maps), m_car, std::vector{south, north});
        };
        const QString off = "The map 'Junctions' is switched off. Switch it on in the settings.";
        QCOMPARE(why({map}), off);

        PackageFolder damaged = package();
        damaged.routing.replace(512 + 8, 8, QByteArray(8, '\xff'));
        QVERIFY(damaged.write(m_dir.filePath("damaged")));
        const Map other = openPackage(m_dir.filePath("damaged"));
        QVERIFY(PackageRouting::of(MapCollection({other})).empty());
        QCOMPARE(why({other}), "The routes of the map 'Junctions' are damaged. Load the map again.");
        QCOMPARE(why({map, other}), "The routes of the map 'Junctions' are damaged. Load the map again.");
    }

    void isCanceled() {
        const std::atomic<bool> canceled = true;
        const RouteResult route = calculate(request(south, {north}), &canceled);
        QCOMPARE(route.status, RouteStatus::NotFound);
        QVERIFY(route.segments.empty() && route.error.isEmpty());

        /* at any time, it is either a complete route or none */
        const RouteRequest request = this->request(south, {east, hill, market, back, ring});
        for (int i = 0; i < 100; i++) {
            std::atomic<bool> stop = false;
            std::thread thread([&stop, i] {
                QElapsedTimer timer;
                timer.start();
                while (timer.nsecsElapsed() < i * 20000) std::this_thread::yield();
                stop = true;
            });
            const RouteResult result = calculate(request, &stop);
            thread.join();
            if (result.status == RouteStatus::Done)
                verify(result, request);
            else
                QVERIFY(result.segments.empty() && result.roundabouts.empty() && result.error.isEmpty());
        }
        const RouteResult result = calculate(request);
        verify(result, request);
    }

    void packageIsReplacedDuringTheCalculation() {
        const QString folder = m_dir.filePath("replaced");
        for (int i = 0; i < 20; i++) {
            QVERIFY(package().write(folder));
            Map map = openPackage(folder);
            QVERIFY(map && map.routing());
            Router router;
            {
                const MapCollection maps({map});
                router.setMaps(maps, PackageRouting::of(maps));
            }
            router.setProfile(&m_car);
            router.setPosition(at(south), projection_mg);
            router.setDestinations({stop(east), stop(hill), stop(market), stop(back), stop(ring)});
            if (i % 2) std::this_thread::sleep_for(std::chrono::microseconds(100 * i));
            const std::weak_ptr<NavitRoutingData> data = map.routing();
            map = {};
            router.setMaps({});
            router.waitForIdle();
            QCoreApplication::processEvents();
            router.setDestinations({});
            QVERIFY(data.expired());
            /* nothing has it open, Windows wouldn't delete it otherwise */
            QVERIFY(QDir(folder).removeRecursively());
        }
    }

    /** Then the calculation still ends, and the next one doesn't use it any more */
    void packageIsSwitchedOffDuringTheCalculation() {
        QVERIFY(package().write(m_dir.filePath("switched")));
        for (int i = 0; i < 20; i++) {
            Map map = openPackage(m_dir.filePath("switched"));
            QVERIFY(map && map.routing());
            Router router;
            const MapCollection maps({map});
            router.setMaps(maps, PackageRouting::of(maps));
            router.setProfile(&m_car);
            router.setPosition(at(south), projection_mg);
            router.setDestinations({stop(east), stop(hill), stop(market), stop(back), stop(ring)});
            if (i % 2) std::this_thread::sleep_for(std::chrono::microseconds(100 * i));
            map.setActive(false);
            QTRY_COMPARE(router.result()->status, RouteStatus::Done);
            QCOMPARE(router.result()->segments.back().names.name, "Ring Close");
            router.setDestination(stop(north), false);
            QCOMPARE(router.result()->status, RouteStatus::NotFound);
            map.setActive(true);
            router.setDestination(stop(north), false);
            QCOMPARE(router.result()->status, RouteStatus::Done);
            router.setMaps({});
        }
    }

    /** The router and the navigation don't know where the route comes from */
    void isFollowed() {
        Router router;
        Navigation navigation;
        navigation.setRouter(&router);
        const MapCollection maps({m_map});
        router.setMaps(maps, PackageRouting::of(maps));
        router.setProfile(&m_car);
        router.setPosition(at(south), projection_mg);
        router.setDestination(stop(high), false);
        const std::shared_ptr<const RouteResult> route = router.result();
        QCOMPARE(route->status, RouteStatus::Done);
        QVERIFY(navigation.nextManeuver());
        for (const RouteSegment &segment : route->segments) {
            for (const Point2i &point : segment.coords) router.setPosition(point, projection_mg, false);
            QVERIFY(router.state().progress.onRoute);
        }
        QCOMPARE(router.result(), route);
        QCOMPARE_LE(router.state().progress.remainingDistance, 5);
        router.setMaps({});
    }
};

QTEST_GUILESS_MAIN(TestPackageRouting)
#include "testPackageRouting.moc"
