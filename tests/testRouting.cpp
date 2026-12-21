#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <cmath>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/indexed_heap.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

extern "C" {
#include "attr.h"
#include "item.h"
#include "map.h"
}

namespace {

Point2i makePoint(double lat, double lng) {
    const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
    return *c;
}

RouteWaypoint makeWaypoint(double lat, double lng, const QString &desc = {}) {
    return {makePoint(lat, lng), projection_mg, desc};
}

QByteArray flagsAttr(int flags) { return " flags=" + QByteArray::number(flags); }

}  // namespace

class TestRouting : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

    struct SyntheticMap {
        MapFixture::MapPtr map;
        MapFixture::MapsetPtr mapset;
    };

    SyntheticMap openTextMap(const QString &filename, const QByteArray &content) {
        const QString path = m_dir.filePath(filename);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(content);
        file.close();
        MapFixture::MapPtr map = MapFixture::open("textfile", path);
        if (!map) return {};
        MapFixture::MapsetPtr ms = MapFixture::mapset({map.get()});
        return {std::move(map), std::move(ms)};
    }

    QByteArray runRouter(
        struct mapset *mapset, const char *label, const VehicleProfile &prof, Point2i start,
        const std::vector<RouteWaypoint> &dests) {
        Router router;
        router.setMapSet(MapSet(mapset));
        router.setProjection(projection_mg);
        router.setProfile(&prof);
        router.setPosition(start, projection_mg, false);
        router.setDestinations(dests, false);

        const RouteResult res = router.result();
        const int length = res.segments.empty() ? -1 : res.totalDistance;
        const int eta = res.segments.empty() ? -1 : res.totalTime;
        return QString::asprintf(
                   "%s status=%d len=%d time=%d segs=%d", label, static_cast<int>(res.status), length, eta,
                   static_cast<int>(res.segments.size()))
            .toUtf8();
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
        QVERIFY(profile("pedestrian") != nullptr);
        QVERIFY(profile("car_shortest") != nullptr);
    }

    /** Verifies exact parity with legacy route.c golden baseline on search_test.bin */
    void goldenRoutes() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        QList<QByteArray> lines;

        // 1. Ringallee south -> Hafenweg north (car)
        lines << runRouter(
            mapset.get(), "car_ringallee_to_hafenweg", *profile("car"), makePoint(48.0970, 11.4993),
            {makeWaypoint(48.1030, 11.5031)});

        // 2. Reverse: Hafenweg north -> Ringallee south (car)
        lines << runRouter(
            mapset.get(), "car_hafenweg_to_ringallee", *profile("car"), makePoint(48.1030, 11.5031),
            {makeWaypoint(48.0970, 11.4993)});

        // 3. Hauptstraße west -> Am Markt footway (pedestrian uses footway)
        lines << runRouter(
            mapset.get(), "ped_to_footway", *profile("pedestrian"), makePoint(48.1002, 11.5010),
            {makeWaypoint(48.1039, 11.5045)});

        // 4. Multi-waypoint: Ringallee -> Hafenweg -> Hauptstraße east (car)
        lines << runRouter(
            mapset.get(), "car_multi_waypoint", *profile("car"), makePoint(48.0970, 11.4993),
            {makeWaypoint(48.1025, 11.5031), makeWaypoint(48.1011, 11.5055)});

        // 5. Disconnected component (Alphastadt -> Dorfstraße in Alphaville, no connecting road)
        lines << runRouter(
            mapset.get(), "car_unreachable", *profile("car"), makePoint(48.1002, 11.5010),
            {makeWaypoint(48.1502, 11.6015)});

        MapFixture::compareWithGolden(lines, "routing_golden.txt");
    }

    /** Stress test for IndexedMinHeap push, decreaseKey, ignore larger keys, and pop ordering */
    void indexedMinHeap() {
        constexpr uint32_t kCount = 2000;
        IndexedMinHeap heap;
        heap.reset(kCount);

        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(0, 100000);
        std::vector<int> expected(kCount, INT_MAX);

        for (uint32_t i = 0; i < kCount; ++i) {
            const int v = dist(rng);
            expected[i] = v;
            heap.pushOrDecrease(i, v);
        }
        // Perform random decrease-key and larger-key no-ops
        for (uint32_t iter = 0; iter < kCount * 2; ++iter) {
            const uint32_t id = iter % kCount;
            const int v = dist(rng);
            heap.pushOrDecrease(id, v);
            if (v < expected[id]) expected[id] = v;
        }
        QCOMPARE(heap.size(), std::size_t(kCount));

        int prev = -1;
        uint32_t popped = 0;
        while (!heap.empty()) {
            const IndexedMinHeap::Entry e = heap.popMin();
            QVERIFY(e.key >= prev);
            QCOMPARE(e.key, expected[e.id]);
            prev = e.key;
            ++popped;
        }
        QCOMPARE(popped, kCount);
    }

    /** Turn restrictions: both type_street_turn_restriction_no and type_street_turn_restriction_only */
    void turnRestrictionsNoAndOnly() {
        // Junction layout:
        //   A(11.500, 48.100) -- B(11.502, 48.100) -- C(11.504, 48.100)
        //                           |                    |
        //                        D(11.502, 48.102) -- E(11.504, 48.102)
        // Going A -> B -> D is short (~370m). Going A -> B -> C -> E -> D is longer (~670m).
        const QByteArray baseRoads =
            "type=street_3_city label=\"AB\"\n11.5000 48.1000\n11.5020 48.1000\n"
            "type=street_3_city label=\"BC\"\n11.5020 48.1000\n11.5040 48.1000\n"
            "type=street_3_city label=\"BD\"\n11.5020 48.1000\n11.5020 48.1020\n"
            "type=street_3_city label=\"CE\"\n11.5040 48.1000\n11.5040 48.1020\n"
            "type=street_3_city label=\"DE\"\n11.5020 48.1020\n11.5040 48.1020\n";

        // 1. Unrestricted baseline: takes direct left turn A -> B -> D
        const SyntheticMap open = openTextMap("tr_open.txt", baseRoads);
        QVERIFY(open.map && open.mapset);
        Router rOpen;
        rOpen.setMapSet(MapSet(open.mapset.get()));
        rOpen.setProfile(profile("car"));
        rOpen.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rOpen.setDestination(makeWaypoint(48.1018, 11.5020), false);
        const int directDist = rOpen.result().totalDistance;
        QCOMPARE(rOpen.result().status, RouteStatus::DoneNew);
        QVERIFY2(directDist > 250 && directDist < 400, QByteArray::number(directDist));

        // 2. 'no' restriction: A -> B -> D is forbidden, must detour via C -> E -> D
        const SyntheticMap noLeft = openTextMap(
            "tr_no.txt",
            baseRoads + "type=street_turn_restriction_no\n11.5000 48.1000\n11.5020 48.1000\n11.5020 48.1020\n");
        QVERIFY(noLeft.map && noLeft.mapset);
        Router rNo;
        rNo.setMapSet(MapSet(noLeft.mapset.get()));
        rNo.setProfile(profile("car"));
        rNo.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rNo.setDestination(makeWaypoint(48.1018, 11.5020), false);
        QCOMPARE(rNo.result().status, RouteStatus::DoneNew);
        QVERIFY2(
            rNo.result().totalDistance > directDist + 200,
            qPrintable(QString("Expected detour > %1, got %2").arg(directDist + 200).arg(rNo.result().totalDistance)));

        // 3. 'only' restriction: A -> B -> C is the only allowed exit from B when arriving from A
        const SyntheticMap onlyStraight = openTextMap(
            "tr_only.txt",
            baseRoads + "type=street_turn_restriction_only\n11.5000 48.1000\n11.5020 48.1000\n11.5040 48.1000\n");
        QVERIFY(onlyStraight.map && onlyStraight.mapset);
        Router rOnly;
        rOnly.setMapSet(MapSet(onlyStraight.mapset.get()));
        rOnly.setProfile(profile("car"));
        rOnly.setPosition(makePoint(48.1000, 11.5005), projection_mg, false);
        rOnly.setDestination(makeWaypoint(48.1018, 11.5020), false);
        QCOMPARE(rOnly.result().status, RouteStatus::DoneNew);
        QCOMPARE(rOnly.result().totalDistance, rNo.result().totalDistance);
    }

    void takesTheShortestWayAndOneWayStreets() {
        // Two ways from A to B: "direct", and "detour" to the north that is more than twice as long
        const auto distance = [&](const QByteArray &direct_flags, const char *name, const QString &profile_name) {
            const SyntheticMap map = openTextMap(
                QString("oneway_%1.txt").arg(name),
                "type=street_3_city label=\"start\"\n11.4980 48.1000\n11.5000 48.1000\n"
                "type=street_3_city label=\"direct\"" +
                    direct_flags +
                    "\n11.5000 48.1000\n11.5040 48.1000\n"
                    "type=street_3_city label=\"detour\"\n11.5000 48.1000\n11.5000 48.1030\n11.5040 48.1030\n11.5040 "
                    "48.1000\n"
                    "type=street_3_city label=\"end\"\n11.5040 48.1000\n11.5060 48.1000\n");
            Router router;
            router.setMapSet(MapSet(map.mapset.get()));
            router.setProfile(profile(profile_name));
            router.setPosition(makePoint(48.1000, 11.4990), projection_mg, false);
            router.setDestination(makeWaypoint(48.1000, 11.5050), false);
            return router.result().segments.empty() ? -1 : router.result().totalDistance;
        };
        const int direct = distance({}, "both", "car");
        QVERIFY2(direct > 400 && direct < 500, QByteArray::number(direct));
        QCOMPARE(distance(flagsAttr(AF_ALL | AF_ONEWAY), "forward", "car"), direct);
        const int detour = distance(flagsAttr(AF_ALL | AF_ONEWAYREV), "backward", "car");
        QVERIFY2(detour > direct + 600, QByteArray::number(detour));
        QCOMPARE(distance(flagsAttr(AF_ALL | AF_ONEWAYREV), "walking", "pedestrian"), direct);
    }

    /** Upstream ETA model: car_shortest chooses short slow road via route_weight, estimates ETA via real speed */
    void upstreamEtaVsRouteWeight() {
        const SyntheticMap m = openTextMap(
            "eta.txt",
            "type=street_1_city label=\"SlowDirect\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=highway_land label=\"FastDetour\"\n11.5000 48.1000\n11.5050 48.1050\n11.5100 48.1000\n");
        QVERIFY(m.map && m.mapset);

        // car_shortest has route_weight=60 on both, so it takes the shorter SlowDirect (~740m),
        // but SlowDirect has speed=10 km/h -> ETA should be ~740 * 36 / 10 = ~2664 (266s), NOT 444 (44s)!
        Router router;
        router.setMapSet(MapSet(m.mapset.get()));
        router.setProfile(profile("car_shortest"));
        router.setPosition(makePoint(48.1000, 11.5001), projection_mg, false);
        router.setDestination(makeWaypoint(48.1000, 11.5099), false);

        const RouteResult res = router.result();
        QCOMPARE(res.status, RouteStatus::DoneNew);
        QVERIFY(res.totalDistance < 800);
        // At 10 km/h (~2.78 m/s), ~730 m takes ~260 s (~2600 tenths of a second)
        QVERIFY2(res.totalTime > 2000, QByteArray::number(res.totalTime));
    }

    /** Traffic edge penalties force a reroute and restore original route when cleared */
    void trafficEdgePenalties() {
        const SyntheticMap m = openTextMap(
            "traffic.txt",
            "type=street_3_city label=\"Start\"\n11.4950 48.1000\n11.5000 48.1000\n"
            "type=street_3_city label=\"Direct\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=street_3_city label=\"Detour\"\n11.5000 48.1000\n11.5050 48.1050\n11.5100 48.1000\n"
            "type=street_3_city label=\"End\"\n11.5100 48.1000\n11.5150 48.1000\n");
        QVERIFY(m.map && m.mapset);

        Router router;
        router.setMapSet(MapSet(m.mapset.get()));
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.1000, 11.4975), projection_mg, false);
        router.setDestination(makeWaypoint(48.1000, 11.5125), false);

        const RouteResult base = router.result();
        QCOMPARE(base.status, RouteStatus::DoneNew);
        QCOMPARE(base.segments.size(), std::size_t(3));
        const ItemRef directItem = base.segments[1].item;

        // Add severe delay on Direct -> must switch to Detour
        router.setTrafficPenalties({RouteTrafficPenalty{.item = directItem, .delay = 5000}}, false);
        const RouteResult rerouted = router.result();
        QCOMPARE(rerouted.status, RouteStatus::DoneNew);
        QVERIFY(rerouted.totalDistance > base.totalDistance + 300);
        QVERIFY(!router.contains(directItem));

        // Clear penalties -> returns to Direct
        router.clearTrafficPenalties(false);
        QCOMPARE(router.result().totalDistance, base.totalDistance);
        QVERIFY(router.contains(directItem));
    }

    /** Traffic information that arrives while the graph is being built must not bring back the graph of the old route
     */
    void trafficDuringGraphBuild() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        Router router;
        router.setMapSet(MapSet(mapset.get()));
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.0970, 11.4993), projection_mg, false);
        router.setDestination(makeWaypoint(48.1030, 11.5031), false);
        QCOMPARE(router.result().status, RouteStatus::DoneNew);
        const std::shared_ptr<const RouteGraph> old_graph = router.graph();
        const ItemRef first = router.result().segments.front().item;

        /* the old graph only has the streets around the old route. That can't be seen here, because the map is so small
         * that the graph always has all of it. */
        router.setDestination(makeWaypoint(48.1011, 11.5055), true);
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 100}}, true);
        QTRY_VERIFY(!router.isRunning());
        QCOMPARE(router.result().status, RouteStatus::DoneNew);
        QVERIFY(router.graph() != old_graph);

        /* the graph is kept if only the traffic changes */
        const std::shared_ptr<const RouteGraph> new_graph = router.graph();
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 200}}, true);
        QTRY_VERIFY(!router.isRunning());
        QVERIFY(router.graph() == new_graph);

        /* nothing to do if nothing has changed */
        router.setTrafficPenalties({RouteTrafficPenalty{.item = first, .delay = 200}}, true);
        QVERIFY(!router.isRunning());
    }

    /** Multi-waypoint removal, incremental tracking updates, off-route reroute, and destinationReached */
    void multiWaypointTrackingAndOffRoute() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        Tracking tracking;
        tracking.setMapSet(MapSet(mapset.get()));
        tracking.setProfile(profile("car"));

        Router router(50);
        router.setMapSet(MapSet(mapset.get()));
        router.setProfile(profile("car"));
        tracking.setRouter(&router);

        // Start on Hauptstraße west, route via Hafenweg mid to Hauptstraße east
        tracking.update(VehicleFix{.coord = {48.1001, 11.5005}, .speed = 40, .direction = 73, .valid = true});
        router.setPositionFromTracking(tracking.current(), false);
        router.setDestinations({makeWaypoint(48.1020, 11.5032, "WP1"), makeWaypoint(48.1011, 11.5055, "Final")}, false);

        QCOMPARE(router.destinationCount(), 2);
        QCOMPARE(router.destinationDescription(0), QString("WP1"));
        const int initialDist = router.result().totalDistance;
        QVERIFY(initialDist > 500);

        // Advance along Hauptstraße (still on route) -> incremental update with shorter remaining distance
        tracking.update(VehicleFix{.coord = {48.1004, 11.5020}, .speed = 40, .direction = 73, .valid = true});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.result().status, RouteStatus::DoneIncremental);
        QVERIFY(router.result().totalDistance < initialDist);

        // Reach WP1 on Hafenweg -> destinationReached() returns 1 (intermediate waypoint)
        tracking.update(VehicleFix{.coord = {48.1019, 11.5032}, .speed = 25, .direction = 5, .valid = true});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.destinationReached(), 1);

        // Remove first waypoint -> only "Final" remains
        router.removeWaypoint(false);
        QCOMPARE(router.destinationCount(), 1);
        QCOMPARE(router.destinationDescription(0), QString("Final"));

        // Go off-route onto Ringallee south -> triggers full recalculation (DoneNew)
        tracking.update(VehicleFix{.coord = {48.0970, 11.4993}, .speed = 40, .direction = 350, .valid = true});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.result().status, RouteStatus::DoneNew);
        QVERIFY(router.result().totalDistance > 600);

        // Arrive at Final -> destinationReached() returns 2
        tracking.update(VehicleFix{.coord = {48.10105, 11.5053}, .speed = 20, .direction = 73, .valid = true});
        router.setPositionFromTracking(tracking.current(), false);
        QCOMPARE(router.destinationReached(), 2);
    }

    /** Async route calculation and rapid mid-flight cancellation */
    void asyncRoutingAndCancellation() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        // 1. Pre-canceled token aborts RouteGraph::build immediately
        std::atomic<bool> alreadyCanceled{true};
        const std::vector<Map> files = MapSet(mapset.get()).files(MapUse::Route);
        QVERIFY(
            RouteGraph::build(
                files, {makePoint(48.0970, 11.4993), makePoint(48.1030, 11.5031)}, projection_mg, *profile("car"),
                &alreadyCanceled) == nullptr);

        // 2. Rapidly replace destinations asynchronously: only the final destination's route must win
        Router router;
        router.setMapSet(MapSet(mapset.get()));
        router.setProfile(profile("car"));
        router.setPosition(makePoint(48.0970, 11.4993), projection_mg, false);

        QSignalSpy updatedSpy(&router, &Router::routeUpdated);
        for (int i = 0; i < 15; ++i) {
            const double lat = (i % 2 == 0) ? 48.1030 : 48.1011;
            const double lng = (i % 2 == 0) ? 11.5031 : 11.5055;
            router.setDestination(makeWaypoint(lat, lng, QString("Dest %1").arg(i)), true);
        }
        // Final target: Hafenweg north
        router.setDestination(makeWaypoint(48.1030, 11.5031, "Winner"), true);

        QTRY_VERIFY_WITH_TIMEOUT(
            !router.isRunning() && router.result().status == RouteStatus::DoneNew &&
                router.destinationDescription(0) == "Winner",
            5000);
        QVERIFY(updatedSpy.count() >= 1);
        QCOMPARE(router.result().totalDistance, 845);
        QCOMPARE(router.result().totalTime, 1404);
    }
};

QTEST_GUILESS_MAIN(TestRouting)
#include "testRouting.moc"
