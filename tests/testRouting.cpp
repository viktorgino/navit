#include <QTest>

#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/router.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

namespace {

Point2i makePoint(double lat, double lng) {
    const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
    return *c;
}

RouteWaypoint makeWaypoint(double lat, double lng, const QString &desc = {}) {
    return {makePoint(lat, lng), projection_mg, desc};
}

}  // namespace

class TestRouting : public QObject {
    Q_OBJECT

    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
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
};

QTEST_GUILESS_MAIN(TestRouting)
#include "testRouting.moc"
