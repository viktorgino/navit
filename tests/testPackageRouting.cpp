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
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "lane_text.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "simulated_drive.h"
#include "street_network.h"
#include "tracking_ways.h"

namespace {

Point2i at(const GeoCoord &place) { return *from_geo(projection_mg, place); }
RouteWaypoint stop(const GeoCoord &place) { return {at(place), projection_mg, {}}; }

/* Places in data/routing/junctions.osm, it has a drawing of them */
constexpr GeoCoord south{45.2970, -29.9000}, east{45.3000, -29.8950}, north{45.3035, -29.9000}, west{45.3000, -29.9050},
    hill{45.3080, -29.9000}, back{45.3100, -29.9050}, high{45.3050, -29.9080}, market{45.3050, -29.8980},
    ring{45.3050, -29.8870}, long_road{45.2950, -29.9050}, far_road{45.3000, -29.8810}, west_of_town{45.3000, -29.9065};

/* Places in data/routing/signs.osm */
constexpr GeoCoord on_motorway{45.5000, -29.9340}, fish_lane{45.4960, -29.9050}, hill_motorway{45.4994, -29.8940},
    mill_street{45.4985, -29.9100}, on_link{45.4980, -29.9150}, sea_motorway{45.5006, -29.8940},
    quay_road{45.4930, -29.8880}, dock_street{45.4938, -29.8850};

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
    Map openSigns() {
        const QString folder = m_dir.filePath("signs");
        PackageFolder signs("xx-three", "Signs");
        signs.routing = PackageFolder::dataOf("signs.tar");
        signs.set(
            "area",
            PackageFolder::area({{-29.95, 45.48}, {-29.88, 45.48}, {-29.88, 45.51}, {-29.95, 45.51}, {-29.95, 45.48}}));
        signs.describeFiles();
        return QDir(folder).exists() || signs.write(folder) ? openPackage(folder) : Map();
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
        std::erase_if(ret, [](const RouteManeuver &maneuver) { return maneuver.onlyTurnAround; });
        return ret;
    }

    /** The same package, but it only has everything in the west of Market Street */
    Map openWest() {
        const QString folder = m_dir.filePath("west");
        PackageFolder west = package();
        west.set("name", QJsonObject{{"en", "West"}});
        west.set(
            "area", PackageFolder::area(
                        {{-29.92, 45.29}, {-29.8925, 45.29}, {-29.8925, 45.32}, {-29.92, 45.32}, {-29.92, 45.29}}));
        return QDir(folder).exists() || west.write(folder) ? openPackage(folder) : Map();
    }

    /** A package with a motorway that leads out of its area, the next exit is behind the border */
    Map openMotorway() {
        const QString folder = m_dir.filePath("motorway");
        PackageFolder motorway("xx-two", "Streets");
        motorway.set(
            "area",
            PackageFolder::area({{-30.05, 45.10}, {-29.97, 45.10}, {-29.97, 45.14}, {-30.05, 45.14}, {-30.05, 45.10}}));
        return QDir(folder).exists() || motorway.write(folder) ? openPackage(folder) : Map();
    }
    /** The motorway in another map, with the exit and a road back into the area */
    static std::shared_ptr<StreetNetwork> roadsAroundTheMotorway() {
        auto ret = std::make_shared<StreetNetwork>();
        const Point2i exit = at({45.120, -29.955});
        ret->add({.type = type_highway_land, .coords = {at({45.120, -30.0}), exit}, .flags = AF_ALL | AF_ONEWAY});
        ret->add({.type = type_street_3_land, .coords = {exit, at({45.119, -29.955}), at({45.1190, -30.036})}});
        return ret;
    }

    /** A vehicle with all that Navit does with its positions, all calculations are done at once */
    struct Car {
        Router router;
        Tracking tracking{tracking_way()};
        int routes = 0;
        Point2i last{};
        double seconds = 1'700'000'000;

        Car(const MapCollection &maps, const VehicleProfile &profile) {
            tracking.setProfile(&profile);
            tracking.setRouter(&router);
            router.setProfile(&profile);
            use(maps);
            QObject::connect(&router, &Router::routeChanged, &router, [this] { ++routes; });
        }
        ~Car() { use({}); }
        void use(const MapCollection &maps) {
            router.setMaps(maps, PackageRouting::of(maps));
            tracking.setMaps(maps);
            router.waitForIdle();
            QCoreApplication::processEvents();
        }
        void drive(const GeoCoord &place, double heading, double speed = 36) {
            /* as fast as it says */
            const Point2i now = *from_geo(projection_mg, place);
            seconds += std::min(map_distance(projection_mg, last, now) / (speed / 3.6), 600.);
            last = now;
            tracking.update(
                {.coord = place,
                 .speed = speed,
                 .direction = heading,
                 .valid = true,
                 .timestampSecs = static_cast<qint64>(seconds)});
            router.setPositionFromTracking(tracking.current(), false);
        }
        void start(const GeoCoord &from, double heading, const std::vector<GeoCoord> &to) {
            drive(from, heading);
            std::vector<RouteWaypoint> stops;
            for (const GeoCoord &place : to) stops.push_back(stop(place));
            router.setDestinations(stops, false);
            routes = 0;
        }
        /** Along a line with a position every so many meters, until something is reached. @return Whether it is */
        int follow(const RouteResult &way, double step = 10) {
            double rest = 0;
            for (const RouteSegment &segment : way.segments) {
                for (std::size_t i = 1; i < segment.coords.size(); i++) {
                    const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                    const double length = map_distance(projection_mg, a, b);
                    for (; rest < length; rest += step) {
                        const Point2i place{
                            a.x + static_cast<int>((b.x - a.x) * rest / length),
                            a.y + static_cast<int>((b.y - a.y) * rest / length)};
                        drive(to_geo(projection_mg, place), bearing(a, b), step * 3.6);
                        if (const int reached = router.destinationReached()) return reached;
                    }
                    rest -= length;
                }
            }
            return 0;
        }
        RouteState state() const { return router.state(); }
        QString street() const { return tracking.current().streetName; }
    };

    struct ShownLanes {
        QByteArray lanes;
        int distance; /**< To the next junction with lanes when they have changed, in meters */
    };
    /** Drive the whole way, without a speed: only the distances decide when something is shown */
    static std::vector<ShownLanes> drive(Car &car, const Navigation &navigation, const RouteResult &way) {
        std::vector<ShownLanes> ret;
        for (const RouteSegment &segment : way.segments) {
            for (std::size_t i = 1; i < segment.coords.size(); i++) {
                const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                const double length = map_distance(projection_mg, a, b);
                for (double done = 0; done < length; done += 10) {
                    const double part = done / length;
                    car.router.setPosition(
                        {a.x + static_cast<int>((b.x - a.x) * part), a.y + static_cast<int>((b.y - a.y) * part)},
                        projection_mg, false);
                    const QByteArray now = LaneText::of(navigation.lanes());
                    if (!ret.empty() && ret.back().lanes == now) continue;
                    const RouteState state = car.state();
                    const RouteResult &route = *state.route;
                    const auto next =
                        std::ranges::lower_bound(route.lanes, state.progress.segment, {}, &RouteLanes::segment);
                    int distance = 0;
                    if (next != route.lanes.end()) {
                        const RouteSegment &last = route.segments[next->segment];
                        distance =
                            last.distanceTo + last.length - (route.totalDistance - state.progress.remainingDistance);
                    }
                    ret.push_back({.lanes = now, .distance = distance});
                }
            }
        }
        return ret;
    }

   private slots:
    void initTestCase_data() { add_tracking_ways(); }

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
            << GeoCoord{45.2950, -29.9030} << std::vector{west} << QStringList{"Long Road", "West Road"};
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

    void knowsTheSigns() {
        const Map map = openSigns();
        QVERIFY(map);
        const auto calculate = [&](const GeoCoord &to) {
            return PackageRouting(map).calculate({.request = request(on_motorway, {to})}, nullptr).route;
        };
        /* the first three places and all numbers, the route uses the first one */
        const std::vector<RouteManeuver> exit = maneuvers(calculate(fish_lane));
        QCOMPARE(exit.size(), std::size_t(5));
        QCOMPARE(exit[0].action, ManeuverAction::ExitRight);
        const Signpost &sign = exit[0].sign;
        QCOMPARE(sign.exit, "12");
        QCOMPARE(sign.places, QStringList({"Harbour", "Old Town", "Airport"}));
        QCOMPARE(sign.roads, QList<RoadNumber>({{"A7", RoadClass::Primary}, {"B12", RoadClass::Unknown}}));
        QCOMPARE(sign.road, RoadClass::Motorway);
        for (std::size_t i = 1; i < exit.size(); i++) QVERIFY(exit[i].sign.isEmpty());

        const std::vector<RouteManeuver> split = maneuvers(calculate(hill_motorway));
        QCOMPARE(split.size(), std::size_t(2));
        QCOMPARE(split[0].sign.exit, QString());
        QCOMPARE(split[0].sign.places, QStringList({"Southport", "Lighthouse"}));
        QCOMPARE(split[0].sign.roads, QList<RoadNumber>({{"M2", RoadClass::Motorway}}));
    }

    void knowsTheLanes_data() {
        QTest::addColumn<GeoCoord>("from");
        QTest::addColumn<GeoCoord>("to");
        QTest::addColumn<QByteArrayList>("lanes");
        QTest::newRow("an exit, then to the left and to the right at once")
            << on_motorway << fish_lane << QByteArrayList{"T|*T;sr|*sr", "?L|*L|R", "L;T|*R"};
        QTest::newRow("a motorway that splits")
            << on_motorway << hill_motorway << QByteArrayList{"*T|*T;sr|sr", "sl|sl|*sr|*sr"};
        QTest::newRow("no arrow leads to the right") << mill_street << fish_lane << QByteArrayList();
        QTest::newRow("the way back has the same arrows")
            << quay_road << dock_street << QByteArrayList{"*L|*L|R|R|R|R|R|R|R|R"};
    }
    void knowsTheLanes() {
        QFETCH(GeoCoord, from);
        QFETCH(GeoCoord, to);
        QFETCH(QByteArrayList, lanes);
        const Map map = openSigns();
        QVERIFY(map);
        Car car(MapCollection({map}), m_car);
        car.start(from, 90, {to});
        QByteArrayList found;
        for (const RouteLanes &junction : car.router.result()->lanes) found << LaneText::of(junction.lanes);
        QCOMPARE(found, lanes);
    }

    /** They come in time and are gone behind the junction, also if the maps are replaced on the way */
    void showsTheLanesOnTheWay() {
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        Car car(maps, m_car);
        Navigation navigation;
        navigation.setRouter(&car.router);
        car.start(on_motorway, 90, {fish_lane});
        QVERIFY(navigation.lanes().empty()); /* 1100 m before the exit */
        const RouteResult way = *car.router.result();
        QByteArrayList shown;
        const int metersToExit = way.segments[0].length + way.segments[1].length;
        int driven = 0, first = 0;
        for (const RouteSegment &segment : way.segments) {
            for (std::size_t i = 1; i < segment.coords.size(); i++) {
                const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                const double length = map_distance(projection_mg, a, b);
                for (double done = 0; done < length; done += 10) {
                    const double part = done / length;
                    car.router.setPosition(
                        {a.x + static_cast<int>((b.x - a.x) * part), a.y + static_cast<int>((b.y - a.y) * part)},
                        projection_mg, false);
                    const QByteArray now = LaneText::of(navigation.lanes());
                    if (!shown.isEmpty() && shown.back() == now) continue;
                    shown << now;
                    if (shown.size() == 2) first = metersToExit - driven - static_cast<int>(done);
                    /* they are the same after a new calculation and with a new edition of the map */
                    car.router.computeSync();
                    QCOMPARE(LaneText::of(navigation.lanes()), now);
                    car.use(maps);
                    car.router.computeSync();
                    QCOMPARE(LaneText::of(navigation.lanes()), now);
                }
            }
            driven += segment.length;
        }
        QCOMPARE(shown, QByteArrayList({"", "T|*T;sr|*sr", "", "?L|*L|R", "L;T|*R", ""}));
        QCOMPARE_GE(first, 500);

        /* nobody drives on the road any more that they belong to */
        car.router.setPosition(at(on_link), projection_mg, false);
        QVERIFY(!navigation.lanes().empty());
        car.router.setPosition(at({45.4960, -29.9400}), projection_mg, false);
        QVERIFY(navigation.lanes().empty());
        navigation.setRouter(nullptr);
        QVERIFY(navigation.lanes().empty());
    }

    /** The voice knows the numbers of the exits and the lanes. Each one is told once, and only if there is time. */
    void tellsTheLanes_data() {
        QTest::addColumn<GeoCoord>("to");
        QTest::addColumn<QStringList>("prompts"); /**< The first ones */
        /* the first one comes before the lanes can be seen */
        QTest::newRow("an exit") << fish_lane
                                 << QStringList{
                                        "In one kilometer, take exit 12 on the right towards Harbour",
                                        "Take exit 12 on the right towards Harbour"};
        QTest::newRow("past the exit") << sea_motorway
                                       << QStringList{
                                              "In 3 kilometers, you will reach your destination",
                                              "In 800 meters, keep in the two left lanes",
                                              "In 2 kilometers, you will reach your destination"};
        /* who has to keep right soon doesn't hear anything about the left lanes */
        QTest::newRow("where the motorway splits")
            << hill_motorway
            << QStringList{
                   "In two and a half kilometers, keep right onto M2", "In 2 kilometers, keep right onto M2",
                   "In one kilometer, keep right onto M2. Use the two right lanes", "Keep right onto M2"};
    }
    void tellsTheLanes() {
        QFETCH(GeoCoord, to);
        QFETCH(QStringList, prompts);
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        Car car(maps, m_car);
        Navigation navigation;
        SimulatedDrive vehicle(car.router, navigation);
        vehicle.speedLimit = [](double) { return 100.; };
        navigation.setRouter(&car.router);
        car.start(on_motorway, 90, {to});
        vehicle.run();
        QStringList found;
        for (const SimulatedDrive::Prompt &prompt : vehicle.prompts) {
            found << prompt.text;
            QCOMPARE(prompt.waited, 0.);
        }
        QCOMPARE(found.first(std::min(found.size(), prompts.size())), prompts);
    }

    /** Another route cuts the voice off. The driver has to hear about the lanes in any case, but not twice. */
    void tellsTheLanesOnAnotherRoute() {
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        for (const double delay : {1., 5.}) {
            Car car(maps, m_car);
            Navigation navigation;
            SimulatedDrive vehicle(car.router, navigation);
            vehicle.speedLimit = [](double) { return 100.; };
            navigation.setRouter(&car.router);
            const auto lanes = [&] {
                return std::ranges::count_if(vehicle.prompts, [](const SimulatedDrive::Prompt &prompt) {
                    return prompt.text.contains("keep in");
                });
            };
            double first = 0;
            vehicle.afterPosition = [&] {
                if (first == 0 && lanes() == 1) first = vehicle.time();
                if (first > 0 && vehicle.time() == first + delay) car.router.computeSync();
            };
            car.start(on_motorway, 90, {sea_motorway});
            vehicle.run();
            QVERIFY(first > 0);
            QCOMPARE(lanes(), delay < 3 ? 2 : 1);
        }
    }

    /** The driver comes to the same junction twice. The lanes were shown there, but that is long ago. */
    void showsTheLanesInTimeAgain_data() {
        QTest::addColumn<bool>("misses");
        QTest::newRow("after a missed exit") << true;
        QTest::newRow("after a stop") << false;
    }
    void showsTheLanesInTimeAgain() {
        QFETCH(bool, misses);
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        Car car(maps, m_car);
        Navigation navigation;
        navigation.setRouter(&car.router);
        car.start(on_motorway, 90, misses ? std::vector{on_link} : std::vector{sea_motorway, on_link});
        if (misses) {
            car.router.setPosition(at({45.5000, -29.9210}), projection_mg, false);
            QCOMPARE(LaneText::of(navigation.lanes()), "T|*T;sr|*sr");
            car.router.setPosition(at({45.4930, -29.9100}), projection_mg, false); /* some km further on */
            car.router.computeSync();
        }
        std::vector<int> distances;
        for (const ShownLanes &shown : drive(car, navigation, *car.router.result())) {
            if (!shown.lanes.isEmpty()) distances.push_back(shown.distance);
        }
        QCOMPARE(distances.size(), std::size_t(misses ? 1 : 2));
        const int limit = navigation.announceThreshold(type_highway_land).level1;
        for (const int distance : distances) QVERIFY2(distance <= limit, QByteArray::number(distance));
        QCOMPARE_GE(distances.back(), limit - 50);
    }

    /** Nobody knows that the wrong lanes at the exit before are something else than those for the next instruction */
    void hasNoLanesThatContradictTheInstruction_data() {
        QTest::addColumn<GeoCoord>("to");
        QTest::addColumn<int>(
            "early"); /**< The distance of the first prompt, the motorway splits 1560 m behind exit 12 */
        QTest::addColumn<QByteArrayList>("lanes");
        QTest::newRow("to the right, but the right lane leaves before")
            << hill_motorway << 2000 << QByteArrayList{"", "sl|sl|*sr|*sr", ""};
        QTest::newRow("there is still time")
            << hill_motorway << 1200 << QByteArrayList{"", "*T|*T;sr|sr", "", "sl|sl|*sr|*sr", ""};
        QTest::newRow("no other instruction") << sea_motorway << 2000 << QByteArrayList{"", "*T|*T;sr|sr", ""};
    }
    void hasNoLanesThatContradictTheInstruction() {
        QFETCH(GeoCoord, to);
        QFETCH(int, early);
        QFETCH(QByteArrayList, lanes);
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        Car car(maps, m_car);
        Navigation navigation;
        navigation.setAnnounceThreshold(type_highway_land, {300, 1000, early});
        navigation.setRouter(&car.router);
        car.start(on_motorway, 90, {to});
        const RouteResult way = *car.router.result();
        QCOMPARE(LaneText::of(way.lanes.at(0).lanes), "*T|*T;sr|sr");
        QByteArrayList found;
        for (const ShownLanes &shown : drive(car, navigation, way)) found << shown.lanes;
        QCOMPARE(found, lanes);
    }

    /** Below an instruction they would be taken for the lanes of that one */
    void hasNoLanesBeforeAnotherManeuver() {
        const MapCollection maps({openSigns()});
        QVERIFY(!maps.all().empty() && maps.all().front());
        const GeoCoord harbour_road{45.4972, -29.9130}, shop{45.4980, -29.9130};
        for (const bool stops : {false, true}) {
            Car car(maps, m_car);
            Navigation navigation;
            navigation.setRouter(&car.router);
            car.start(harbour_road, 0, stops ? std::vector{shop, mill_street} : std::vector{mill_street});
            const RouteResult &route = *car.router.result();
            QCOMPARE(route.lanes.size(), std::size_t(1));
            QCOMPARE(LaneText::of(route.lanes.front().lanes), "L;T|*R");
            QCOMPARE(LaneText::of(navigation.lanes()), stops ? "" : "L;T|*R");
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

    /** Junctions take time too, and all of it is in the arrival time */
    void timesAddUp() {
        for (const RouteRequest &request : {this->request(south, {high}), this->request(north, {east, hill, ring})}) {
            const RouteResult route = calculate(request);
            verify(route, request);
            int driving = 0, waiting = 0;
            for (const RouteSegment &segment : route.segments) {
                driving += travel_time(segment.length, segment.speed, 0);
                waiting += segment.delay;
            }
            QCOMPARE_LE(std::abs(route.totalTime - driving - waiting), 10);
            QCOMPARE_GT(waiting, 50); /* some turns */
            QCOMPARE_LT(waiting, driving);
        }
        /* a left turn isn't the only thing that needs time, but it needs more than going on */
        const auto delay = [this](const GeoCoord &to) { return calculate(request(high, {to})).segments; };
        const std::vector<RouteSegment> straight = delay(market), left = delay(hill);
        const auto at_junction = [](const std::vector<RouteSegment> &segments) {
            return std::ranges::find_if(
                       segments,
                       [](const RouteSegment &segment) {
                           return !segment.branches.empty() && segment.names.name == "High Street" &&
                                  segment.coords.back() == at({45.3050, -29.9000});
                       })
                ->delay;
        };
        QCOMPARE_GT(at_junction(left), at_junction(straight) + 10);
    }

    /** The highest speed of the profile counts, the way over the motorway is still the fastest */
    void vehicleIsSlow() {
        RouteRequest request = this->request(east, {far_road});
        const RouteResult car = calculate(request);
        QCOMPARE_GT(std::ranges::max(car.segments, {}, &RouteSegment::speed).speed, 80);
        for (auto &[type, road] : request.profile.roads) road.speed = std::min(road.speed, 50);
        const RouteResult van = calculate(request);
        verify(van, request);
        QVERIFY(names(van).contains("Motorway"));
        for (const RouteSegment &segment : van.segments) QCOMPARE_LE(segment.speed, 51);
        QCOMPARE_GT(van.totalTime, car.totalTime * 5 / 4);
        /* slower than anything that Valhalla allows */
        for (auto &[type, road] : request.profile.roads) road.speed = 5;
        verify(calculate(request), request);
        QCOMPARE_GT(calculate(request).totalTime, van.totalTime);
    }

    /** Neither while driving nor with a new route from the middle of the trip */
    void arrivalTimeDoesNotJump() {
        Car car(MapCollection({m_map}), m_car);
        car.start(south, 0, {hill, ring});
        const RouteResult way = *car.router.result();
        QCOMPARE(way.status, RouteStatus::Done);
        QCOMPARE_GT(way.totalTime, 1500);
        int checked = 0;
        for (const RouteSegment &segment : way.segments) {
            if (segment.legIndex > 0) break;
            for (const double part : {0.3, 0.7}) {
                const Point2i a = segment.coords[0], b = segment.coords[1];
                const Point2i place{
                    a.x + static_cast<int>((b.x - a.x) * part), a.y + static_cast<int>((b.y - a.y) * part)};
                const double done = segment.length > 0 ? map_distance(projection_mg, a, place) / segment.length : 0;
                car.drive(to_geo(projection_mg, place), bearing(a, b));
                /* as if the vehicle was as fast as expected */
                const double now = segment.durationTo + done * (segment.duration - segment.delay);
                QCOMPARE_LE(std::abs(now + car.state().progress.remainingTime - way.totalTime), 20);
                RouteRequest request = this->request(to_geo(projection_mg, place), {hill, ring});
                driveOn(request, segment, true);
                QCOMPARE_LE(std::abs(now + calculate(request).totalTime - way.totalTime), 20);
                checked++;
            }
        }
        QCOMPARE_GT(checked, 6);
        QCOMPARE(car.routes, 0);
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
        request.profile = m_shortest;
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
        /* and nobody knows why there is no route on it */
        QCOMPARE(why({m_map}, {south, sea}, {true, true}), QString());

        /* A map that is switched off is still installed. Switching it on doesn't help, no map has the whole trip. */
        Map off = openPackage(m_dir.filePath("elsewhere"));
        off.setActive(false);
        QCOMPARE(
            why({m_map, off}, {south, other}),
            "The vehicle and the destination are in different maps. Choose a place in 'Junctions' first.");
        QCOMPARE(why({m_map, off}, {other, south}), "The vehicle and the destination are in different maps.");
        QCOMPARE(why({m_map, off}, {south, other, north}), "The places of this trip are in different maps.");
        QCOMPARE(
            why({m_map, off}, {south, sea}), "The destination isn't in the map 'Junctions'. It needs another map.");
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

        /* the driver gets to know it, also if there is another map that has nothing here */
        PackageFolder folder = package();
        folder.routing.clear();
        folder.set("parts.2", QJsonValue::Undefined);
        QVERIFY(folder.write(m_dir.filePath("without")));
        const Map without = openPackage(m_dir.filePath("without"));
        const auto roads = std::make_shared<StreetNetwork>();
        roads->add({.coords = {at({45.6, -29.9}), at({45.6, -29.8})}});
        for (const auto &[package, error] :
             {std::pair{other, "The routes of the map 'Junctions' are damaged. Load the map again."},
              std::pair{without, "The map 'Junctions' has no routes."}}) {
            for (const std::vector<Map> &list : {std::vector{package}, std::vector{package, Map(roads, {})}}) {
                Car car(MapCollection(list), m_car);
                car.start(south, 0, {north});
                QCOMPARE(car.state().status, RouteStatus::NotFound);
                QCOMPARE(car.state().error, error);
            }
        }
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

    /** One in a street, one that is passed at 90 km/h, one beside the streets and one in a dead end */
    void drivesOverStops() {
        const std::vector<GeoCoord> places{hill, high, {45.3012, -29.8965}, ring, far_road};
        for (const double step : {10., 25.}) {
            Car car(MapCollection({m_map}), m_car);
            car.start(south, 0, places);
            QCOMPARE(car.state().status, RouteStatus::Done);
            for (std::size_t i = 0; i < places.size(); i++) {
                const std::shared_ptr<const RouteResult> route = car.router.result();
                QCOMPARE(route->segments.back().legIndex, static_cast<int>(places.size() - 1 - i));
                QCOMPARE(car.follow(*route, step), i + 1 < places.size() ? 1 : 2);
                const Point2i end = std::ranges::find_if(route->segments, [&](const RouteSegment &segment) {
                                        return &segment == &route->segments.back() || (&segment + 1)->legIndex > 0;
                                    })->coords.back();
                QCOMPARE_LE(map_distance(projection_mg, end, car.tracking.current().snappedMapCoord), 50);
                /* it didn't have to ask for another one, except for turning around after a stop */
                QCOMPARE_LE(car.routes, 1);
                if (i + 1 < places.size()) car.router.removeWaypoint(false);
                car.routes = 0;
            }
        }
    }

    /** A new build of the region is used again and again while the vehicle drives, and the driver doesn't notice it */
    void hearsTheSameWithNewBuilds_data() {
        QTest::addColumn<int>("every");   /* a new build after so many positions */
        QTest::addColumn<int>("late");    /* its route comes so many positions later */
        QTest::addColumn<int>("closest"); /* not closer to a maneuver, in meters */
        QTest::newRow("at a good moment") << 3 << 0 << 300;
        QTest::newRow("after each position") << 1 << 0 << 0;
        QTest::newRow("route comes later") << 7 << 3 << 0;
        QTest::newRow("before the route has come") << 2 << 5 << 0;
    }
    void hearsTheSameWithNewBuilds() {
        QFETCH(int, every);
        QFETCH(int, late);
        QFETCH(int, closest);
        const QString other = m_dir.filePath("other build");
        PackageFolder next = package();
        next.set("build", 2026120101);
        QVERIFY(next.write(other));
        const std::vector<MapOptions> builds[] = {
            {{.type = "package", .path = m_dir.filePath("junctions")}}, {{.type = "package", .path = other}}};
        const std::vector<GeoCoord> places{hill, high, ring, far_road};
        struct Driven {
            struct Prompt {
                int position;
                QString text;
                bool operator==(const Prompt &) const = default;
            };
            std::vector<Prompt> prompts;
            QStringList streets;
            std::vector<int> distances; /**< To the destination, -1 without a route */
            int stops = 0, builds = 0;
        };
        const auto drive = [&](bool swaps) {
            Driven ret;
            MapCollection maps = MapCollection::open(builds[0]);
            Car car(maps, m_car);
            Navigation navigation;
            navigation.setRouter(&car.router);
            QObject::connect(&navigation, &Navigation::announceRequested, &navigation, [&](const QString &text) {
                ret.prompts.push_back({static_cast<int>(ret.streets.size()), text});
            });
            car.start(south, 0, places);
            const RouteResult way = *car.router.result(); /* over all stops */
            int wait = 0;
            for (const RouteSegment &segment : way.segments) {
                for (std::size_t i = 1; i < segment.coords.size(); i++) {
                    const Point2i a = segment.coords[i - 1], b = segment.coords[i];
                    const int steps = std::max(qRound(map_distance(projection_mg, a, b) / 12), 1);
                    for (int step = 0; step < steps; step++) {
                        const Point2i place{a.x + (b.x - a.x) * step / steps, a.y + (b.y - a.y) * step / steps};
                        navigation.setSpeed(43, Navigation::Time(1000 * ret.streets.size()));
                        car.drive(to_geo(projection_mg, place), bearing(a, b), 43);
                        if (car.router.destinationReached() == 1) {
                            car.router.removeWaypoint(false);
                            ret.stops++;
                        }
                        const RouteState state = car.state();
                        const bool has_route = !state.lost && !state.outdated && !state.route->segments.empty();
                        ret.streets << car.tracking.current().streetName;
                        ret.distances.push_back(has_route ? state.progress.remainingDistance : -1);
                        if (!swaps) continue;
                        const std::optional<Maneuver> maneuver = navigation.nextManeuver();
                        const bool is_good = !maneuver || maneuver->distance >= closest;
                        if (is_good && ret.streets.size() % every == 0) {
                            maps = MapCollection::open(builds[++ret.builds % 2], maps);
                            car.router.setMaps(maps, PackageRouting::of(maps));
                            car.tracking.setMaps(maps);
                            wait = late;
                        }
                        if (wait-- > 0) continue;
                        car.router.waitForIdle();
                        QCoreApplication::processEvents();
                    }
                }
            }
            QObject::disconnect(&navigation, nullptr, nullptr, nullptr);
            return ret;
        };
        const Driven expected = drive(false), result = drive(true);
        QCOMPARE_GE(expected.prompts.size(), std::size_t(30));
        QCOMPARE_GE(result.builds, 30);
        QCOMPARE(expected.stops, 3);
        QCOMPARE(result.stops, 3);
        QCOMPARE(result.streets, expected.streets);
        int others = 0;
        for (std::size_t i = 0; i < expected.distances.size(); i++) {
            QVERIFY(expected.distances[i] >= 0 && result.distances[i] >= 0);
            /* each route is rounded on its own */
            others += std::abs(result.distances[i] - expected.distances[i]) > 12;
        }
        /* It is only another way while the vehicle turns around at a stop. Navit doesn't choose that moment. */
        QCOMPARE_LE(others, closest ? 0 : 20);
        if (closest) {
            QVERIFY(result.prompts == expected.prompts);
            return;
        }
        /* A new route doesn't know that something was left out there. So it can be said a bit later, but nothing is
         * missing or said twice. */
        for (const Driven::Prompt &prompt : expected.prompts) {
            QVERIFY2(
                std::ranges::any_of(
                    result.prompts,
                    [&](const Driven::Prompt &other) {
                        return other.text == prompt.text && std::abs(other.position - prompt.position) <= 3;
                    }),
                qPrintable(prompt.text));
        }
        QCOMPARE_LE(result.prompts.size(), expected.prompts.size() + 4);
        for (std::size_t i = 1; i < result.prompts.size(); i++)
            QVERIFY2(result.prompts[i].text != result.prompts[i - 1].text, qPrintable(result.prompts[i].text));
    }

    void changesTheStops() {
        Car car(MapCollection({m_map}), m_car);
        car.start(south, 0, {north});
        const auto legs = [&] {
            QStringList ret;
            const std::vector<RouteSegment> &segments = car.router.result()->segments;
            for (std::size_t i = 0; i < segments.size(); i++) {
                if (i + 1 == segments.size() || segments[i].legIndex != segments[i + 1].legIndex)
                    ret << segments[i].names.name;
            }
            return ret;
        };
        QCOMPARE(legs(), QStringList{"North Road"});
        car.router.appendDestination(stop(high), false);
        QCOMPARE(legs(), QStringList({"North Road", "High Street"}));
        car.router.setDestinations({stop(high), stop(market), stop(north)}, false);
        QCOMPARE(legs(), QStringList({"High Street", "Market Street", "North Road"}));
        car.router.setDestinations({stop(market), stop(high), stop(north)}, false);
        QCOMPARE(legs(), QStringList({"Market Street", "High Street", "North Road"}));
        car.router.removeNthWaypoint(1, false);
        QCOMPARE(legs(), QStringList({"Market Street", "North Road"}));
        car.router.removeNthWaypoint(1, false);
        QCOMPARE(legs(), QStringList({"Market Street"}));
    }

    /** The map has the rest of the street outside of its region. After that there is no route, but still the last one.
     */
    void leavesTheRegion() {
        const MapCollection maps({openWest()});
        QVERIFY(maps.all()[0]);
        std::vector<RouteStatus> statuses; /* the car still tells something at its end */
        Car car(maps, m_car);
        car.start(south, 0, {north});
        const RouteResult wrong = calculate(request(south, {far_road}));
        QCOMPARE(names(wrong).first(3), QStringList({"South Road", "Round Square", "East Road"}));
        car.follow(wrong);
        QVERIFY(!maps.all()[0].package()->contains(to_geo(projection_mg, wrong.segments.back().coords.back())));
        QCOMPARE(car.street(), "Far Road");
        QCOMPARE(car.state().status, RouteStatus::Done);
        QCOMPARE(car.state().error, QString());
        QCOMPARE_LE(car.routes, 6);

        const std::shared_ptr<const RouteResult> last = car.router.result();
        QVERIFY(!last->segments.empty());
        connect(&car.router, &Router::statusChanged, &car.router, [&](RouteStatus s) { statuses.push_back(s); });
        for (int i = 0; i < 100; i++) car.drive({45.3, -29.875 + i * 0.0003}, 90);
        QVERIFY(car.state().lost && !car.state().outdated);
        QCOMPARE(car.state().error, "The vehicle isn't in the map 'West'. The route begins when it is there.");
        QCOMPARE(car.router.result(), last);
        /* it isn't told each time that there is still none */
        QCOMPARE(std::ranges::count(statuses, RouteStatus::NotFound), std::ptrdiff_t(1));

        for (int i = 0; i < 20; i++) car.drive({45.3, -29.8940 - i * 0.0001}, 270);
        QVERIFY(!car.state().lost);
        QCOMPARE(car.state().status, RouteStatus::Done);
        QCOMPARE(car.state().error, QString());
        /* the driver has come back to the route that he had */
        QCOMPARE(car.router.result(), last);
        QVERIFY(car.state().progress.onRoute);
    }

    /** A map that isn't a package begins where the package ends. A route is only on one of them. */
    void changesToAnotherMap() {
        const auto roads = std::make_shared<StreetNetwork>();
        const GeoCoord east_end{45.3, -29.86};
        roads->add({.coords = {at({45.3, -29.8925}), at(east_end)}});
        const Map other(roads, {}), west = openWest();
        for (const std::vector<Map> &list : {std::vector{west, other}, std::vector{other, west}}) {
            Car car(MapCollection(list), m_car);
            /* the next street of the other map is 600 m away, that would be a wrong route */
            car.start(west_of_town, 90, {{45.3, -29.865}});
            QCOMPARE(car.state().status, RouteStatus::NotFound);
            QCOMPARE(
                car.state().error,
                "The vehicle and the destination are in different maps. Choose a place in 'West' first.");
            QVERIFY(!car.router.hasPath());
            for (int i = 0; i < 60; i++) car.drive({45.3, -29.8960 + i * 0.0003}, 90);
            QCOMPARE(car.state().status, RouteStatus::Done);
            QVERIFY(car.router.result()->maps == std::vector{other});
            QCOMPARE(car.state().error, QString());
            /* and back */
            car.router.setDestination(stop(west_of_town), false);
            QCOMPARE(car.state().status, RouteStatus::NotFound);
            for (int i = 0; i < 20; i++) car.drive({45.3, -29.8935 - i * 0.0001}, 270);
            QCOMPARE(car.state().status, RouteStatus::Done);
            QVERIFY(car.router.result()->maps == std::vector{west});
        }
    }

    /**
     * The other map also has the place of the package, like the binfile of a whole country. A trip from outside is on
     * the other map up to its end, and the next one in the area is on the package.
     */
    void staysOnTheMapOfTheTrip() {
        const auto roads = std::make_shared<StreetNetwork>();
        const GeoCoord outside{45.3, -29.865};
        roads->add({.coords = {at({45.3, -29.86}), at({45.3, -29.8925}), at({45.3, -29.91})}});
        const Map other(roads, {}), west = openWest();
        for (const std::vector<Map> &list : {std::vector{west, other}, std::vector{other, west}}) {
            Car car(MapCollection(list), m_car);
            const auto maps = [&] { return car.router.result()->maps; };
            const auto drive = [&](double from, double to) {
                for (double lng = from; lng > to; lng -= 0.0002) {
                    car.drive({45.3, lng}, 270);
                    QCOMPARE(car.state().status, RouteStatus::Done);
                    QVERIFY(car.state().progress.onRoute);
                    QVERIFY(maps() == std::vector{other});
                    QCOMPARE(car.tracking.current().matchedItem->map, other.id());
                }
            };
            car.start(outside, 270, {west_of_town});
            QVERIFY(maps() == std::vector{other});
            drive(-29.8652, -29.8940); /* the border is at -29.8925 */
            QCOMPARE(car.router.destinationReached(), 0);

            /* another destination in the area while driving */
            car.router.setDestination(stop({45.3, -29.8965}), false);
            QCOMPARE(car.state().status, RouteStatus::Done);
            QVERIFY(maps() == std::vector{west});
            car.drive({45.3, -29.8942}, 270);
            QCOMPARE(car.tracking.current().matchedItem->map, west.forUse(MapUse::Streets).id());

            /* a stop outside of it: the whole trip is on the other map again */
            car.router.setDestinations({stop(outside), stop(west_of_town)}, false);
            QCOMPARE(car.state().status, RouteStatus::Done);
            QVERIFY(maps() == std::vector{other});
            car.router.setDestination(stop(outside), false);
            QVERIFY(maps() == std::vector{other});
        }
    }

    /** The package knows that the closest street of a place in the hills is the right one, also if it is far away */
    void placeIsFarFromAStreet() {
        const GeoCoord hills{45.3195, -29.9195};
        Car car(MapCollection({m_map}), m_car);
        car.start(south, 0, {hills});
        QCOMPARE(car.state().status, RouteStatus::Done);
        const std::vector<RouteSegment> &segments = car.router.result()->segments;
        QCOMPARE(segments.back().names.name, "Back Road");
        QVERIFY(map_distance(projection_mg, segments.back().coords.back(), at(hills)) > 1000);

        /* the package can't help a bicycle, so everything that another map has nearby is good */
        const auto roads = std::make_shared<StreetNetwork>();
        roads->add({.coords = {at(south), at(high)}});
        car.router.setProfile(&m_bike);
        car.use(MapCollection({m_map, Map(roads, {})}));
        car.start(south, 0, {hills});
        QCOMPARE(car.state().status, RouteStatus::Done);
        QVERIFY(car.router.result()->maps != std::vector{m_map});
    }

    /** The motorway ends at the border of the map. The way back is only on its other side, that is never an
     * instruction. */
    void doesNotTurnAroundOnAMotorway() {
        PackageFolder folder("xx-two", "Streets");
        QVERIFY(folder.write(m_dir.filePath("streets")));
        const Map map = openPackage(m_dir.filePath("streets"));
        QVERIFY(map);
        const GeoCoord behind_exit{45.120, -29.990};
        RouteRequest request{.start = {at(behind_exit)}, .waypoints = {stop({45.120, -29.982})}, .profile = m_car};
        const RouteResult ahead = PackageRouting(map).calculate({.request = request}, nullptr).route;
        QCOMPARE(ahead.status, RouteStatus::Done);
        const RouteSegment &motorway = ahead.segments.front();
        QCOMPARE(motorway.item.type, type_highway_land);

        driveOn(request, motorway, true);
        request.start.heading = 90;
        QCOMPARE(PackageRouting(map).calculate({.request = request}, nullptr).route.status, RouteStatus::Done);
        /* Valhalla may only take the other side if that is the closest street with a way to the destination */
        request.start.point = at({45.1192, -29.990});
        request.waypoints = {stop({45.119, -30.035})};
        const RouteResult route = PackageRouting(map).calculate({.request = request}, nullptr).route;
        QCOMPARE(route.status, RouteStatus::NotFound);
        QVERIFY(route.segments.empty() && !route.startReverse);
        QCOMPARE(route.error, "There is no route in this direction, and you can't turn around here.");
    }

    /** The way to a place in the area can lead out of it: on the motorway the next exit is behind the border. Another
     * map with all of it has the route, the package is still asked first. */
    void wayLeadsOutOfTheRegion() {
        const Map region = openMotorway(), other(roadsAroundTheMotorway(), {});
        QVERIFY(region && region.routing());
        const GeoCoord start{45.120, -29.990}, destination{45.119, -30.035};

        const auto begin = [&](Car &car) {
            for (int i = 0; i < 5; i++) car.drive({start.lat, start.lng - 0.001 + i * 0.00025}, 90, 100);
            car.router.setDestination(stop(destination), false);
        };
        Car alone(MapCollection({region}), m_car);
        begin(alone);
        QCOMPARE(alone.state().status, RouteStatus::NotFound);
        QVERIFY(!alone.state().error.isEmpty());

        for (const std::vector<Map> &list : {std::vector{region, other}, std::vector{other, region}}) {
            Car car(MapCollection(list), m_car);
            begin(car);
            QCOMPARE(car.state().status, RouteStatus::Done);
            const std::shared_ptr<const RouteResult> route = car.router.result();
            QVERIFY(route->maps == std::vector{other});
            QVERIFY(!route->startReverse);
            /* over the border and back again, it stays on this map */
            car.follow(*route);
            QCOMPARE(car.router.result(), route);
        }

        /* a map without the destination doesn't help, and the package knows why there is no route */
        const auto elsewhere = std::make_shared<StreetNetwork>();
        elsewhere->add({.coords = {at({45.120, -29.955}), at({45.120, -29.90})}});
        Car car(MapCollection({region, Map(elsewhere, {})}), m_car);
        begin(car);
        QCOMPARE(car.state().status, RouteStatus::NotFound);
        QCOMPARE(car.state().error, alone.state().error);
    }

    /** What was made for a route on the other map is used again, although the package is asked before it */
    void keepsTheStreetsOfTheOtherMap() {
        const auto roads = roadsAroundTheMotorway();
        const Map region = openMotorway(), other(roads, {});
        Car car(MapCollection({region, other}), m_car);
        car.start({45.120, -29.990}, 90, {{45.119, -30.035}});
        QVERIFY(car.router.result()->maps == std::vector{other});
        const int read = roads->areasRead();
        car.router.setOptions({.avoid = RoadKind::Unpaved});
        car.router.waitForIdle();
        QCoreApplication::processEvents();
        QCOMPARE(car.state().status, RouteStatus::Done);
        QVERIFY(car.router.result()->maps == std::vector{other});
        QCOMPARE(roads->areasRead(), read);
    }

    /** The map is switched off, deleted or replaced while the vehicle drives on the route */
    void mapIsTakenAway() {
        const GeoCoord on_the_way{45.2985, -29.9000}, elsewhere{45.2950, -29.9040};
        Map map = openWest();
        const MapCollection maps({map});
        Car car(maps, m_car);
        car.start(south, 0, {north});
        const std::shared_ptr<const RouteResult> route = car.router.result();
        /* the driver doesn't lose his way */
        map.setActive(false);
        car.drive(on_the_way, 0);
        car.drive({45.2990, -29.9000}, 0);
        QCOMPARE(car.router.result(), route);
        QVERIFY(car.state().progress.onRoute && car.state().error.isEmpty());
        const QString off = "The map 'West' is switched off. Switch it on in the settings.";
        /* other costs are no reason to lose it either, but the driver should know that they aren't used */
        const RouteOptions paved{.avoid = RoadKind::Unpaved};
        car.router.setOptions(paved, false);
        QCOMPARE(car.router.result(), route);
        QVERIFY(car.state().outdated && !car.state().lost && car.state().progress.onRoute);
        QCOMPARE(car.state().error, off);
        /* he gets to know at once that he has left it */
        for (int i = 0; i < 3; i++) car.drive(elsewhere, 270);
        QVERIFY(car.state().lost);
        QCOMPARE(car.state().error, off);
        car.router.setTrafficPenalties({{.item = route->segments.back().item, .delay = 100}}, false);
        QCOMPARE(car.router.result(), route);
        QVERIFY(car.state().lost);
        map.setActive(true);
        car.router.mapSwitched();
        QTRY_VERIFY(!car.state().lost);
        QCOMPARE(car.state().status, RouteStatus::Done);
        QCOMPARE(car.state().error, QString());
        QVERIFY(!car.state().outdated);
        QVERIFY(car.router.result()->options == paved);

        car.start(south, 0, {north});
        const std::shared_ptr<const RouteResult> old = car.router.result();
        car.use({});
        QVERIFY(car.state().outdated && !car.state().lost);
        car.drive(on_the_way, 0);
        QCOMPARE(car.router.result(), old);
        QVERIFY(car.state().progress.onRoute);

        car.use(MapCollection({openWest()}));
        QVERIFY(!car.state().outdated);
        QCOMPARE(car.state().status, RouteStatus::Done);
        QVERIFY(car.router.result() != old);
        QVERIFY(car.state().progress.onRoute);
    }

    /** The same with a stop: the driver still wants to go on after it */
    void mapIsSwitchedOffBeforeAStop() {
        Map map = openWest();
        Car car(MapCollection({map}), m_car);
        car.start(south, 0, {hill, high});
        const std::shared_ptr<const RouteResult> route = car.router.result();
        map.setActive(false);
        car.router.mapSwitched();
        QCOMPARE(car.follow(*route), 1);
        car.router.removeWaypoint(false);
        QCOMPARE(car.router.destinationCount(), 1);
        QVERIFY(car.router.hasPath());
        QVERIFY(car.state().outdated && !car.state().lost);
        QCOMPARE(car.state().error, "The map 'West' is switched off. Switch it on in the settings.");
        QCOMPARE(car.router.result()->segments.back().item, route->segments.back().item);
        QCOMPARE(car.follow(*route), 2);
    }

    /** Something has changed while there was no route from the vehicle. It counts as soon as there is one. */
    void remembersTheOptions() {
        Car car(MapCollection({openWest()}), m_car);
        car.start(south, 0, {north});
        const std::shared_ptr<const RouteResult> last = car.router.result();
        for (int i = 0; i < 20; i++) car.drive({45.3, -29.875 + i * 0.0003}, 90);
        QVERIFY(car.state().lost);
        const RouteOptions paved{.avoid = RoadKind::Unpaved};
        car.router.setOptions(paved, false);
        QVERIFY(car.state().lost);
        QCOMPARE(car.router.result(), last);
        for (const double north : {45.2971, 45.2972, 45.2973}) car.drive({north, -29.9}, 0);
        QVERIFY(!car.state().lost && !car.state().outdated);
        QCOMPARE(car.state().status, RouteStatus::Done);
        QVERIFY(car.router.result()->options == paved);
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
