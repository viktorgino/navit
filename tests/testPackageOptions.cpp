#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <memory>
#include <utility>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "core/route_options.h"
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

/** What a driver wants to avoid, on the data of a map package */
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
};

QTEST_GUILESS_MAIN(TestPackageOptions)
#include "testPackageOptions.moc"
