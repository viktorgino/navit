#include <QTest>

#include <memory>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

extern "C" {
#include "item.h"
#include "map.h"
#include "route.h"
}

namespace {

struct RouteDeleter {
    void operator()(struct route *r) const { route_destroy(r); }
};

struct pcoord makePcoord(double lat, double lng) {
    const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
    return {projection_mg, c->x, c->y};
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

    QByteArray runLegacyRoute(
        struct mapset *mapset, const char *label, const VehicleProfile &prof, struct pcoord start,
        const std::vector<struct pcoord> &dests) {
        struct attr *attrs[] = {nullptr};
        const std::unique_ptr<struct route, RouteDeleter> rt(route_new(nullptr, attrs));
        route_set_mapset(rt.get(), mapset);
        route_set_projection(rt.get(), projection_mg);
        route_set_profile(rt.get(), &prof);
        route_set_position(rt.get(), &start);
        std::vector<struct pcoord> d = dests;
        route_set_destinations(rt.get(), d.data(), static_cast<int>(d.size()), 0);

        struct attr status{}, len{}, time{};
        const int st = route_get_attr(rt.get(), attr_route_status, &status, nullptr) ? int(status.u.num) : -1;
        const int length = route_get_attr(rt.get(), attr_destination_length, &len, nullptr) ? int(len.u.num) : -1;
        const int eta = route_get_attr(rt.get(), attr_destination_time, &time, nullptr) ? int(time.u.num) : -1;

        int segCount = 0;
        if (struct map *rmap = route_get_map(rt.get())) {
            if (struct map_rect *mr = map_rect_new(rmap, nullptr)) {
                while (struct item *it = map_rect_get_item(mr)) {
                    if (it->type == type_street_route) ++segCount;
                }
                map_rect_destroy(mr);
            }
        }
        return QString::asprintf("%s status=%d len=%d time=%d segs=%d", label, st, length, eta, segCount).toUtf8();
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        route_init();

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

    /** Characterization test against legacy route.c on search_test.bin */
    void goldenRoutes() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        QList<QByteArray> lines;

        // 1. Ringallee south -> Hafenweg north (car)
        lines << runLegacyRoute(
            mapset.get(), "car_ringallee_to_hafenweg", *profile("car"), makePcoord(48.0970, 11.4993),
            {makePcoord(48.1030, 11.5031)});

        // 2. Reverse: Hafenweg north -> Ringallee south (car)
        lines << runLegacyRoute(
            mapset.get(), "car_hafenweg_to_ringallee", *profile("car"), makePcoord(48.1030, 11.5031),
            {makePcoord(48.0970, 11.4993)});

        // 3. Hauptstraße west -> Am Markt footway (pedestrian uses footway)
        lines << runLegacyRoute(
            mapset.get(), "ped_to_footway", *profile("pedestrian"), makePcoord(48.1002, 11.5010),
            {makePcoord(48.1039, 11.5045)});

        // 4. Multi-waypoint: Ringallee -> Hafenweg -> Hauptstraße east (car)
        lines << runLegacyRoute(
            mapset.get(), "car_multi_waypoint", *profile("car"), makePcoord(48.0970, 11.4993),
            {makePcoord(48.1025, 11.5031), makePcoord(48.1011, 11.5055)});

        // 5. Disconnected component (Alphastadt -> Dorfstraße in Alphaville, no connecting road)
        lines << runLegacyRoute(
            mapset.get(), "car_unreachable", *profile("car"), makePcoord(48.1002, 11.5010),
            {makePcoord(48.1502, 11.6015)});

        MapFixture::compareWithGolden(lines, "routing_golden.txt");
    }
};

QTEST_GUILESS_MAIN(TestRouting)
#include "testRouting.moc"
