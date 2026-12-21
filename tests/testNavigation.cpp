#include <QTest>

#include <memory>
#include <vector>

#include "config_loader.h"
#include "core/coordinates.h"
#include "core/map_set.h"
#include "core/router.h"
#include "core/router_c_bridge.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

extern "C" {
#include "attr.h"
#include "item.h"
#include "map.h"
#include "navigation.h"
#include "route.h"
}

namespace {

struct NavDeleter {
    void operator()(struct navigation *n) const { navigation_destroy(n); }
};

Point2i makePoint(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

RouteWaypoint makeWaypoint(double lat, double lng) { return {makePoint(lat, lng), projection_mg, {}}; }

}  // namespace

class TestNavigation : public QObject {
    Q_OBJECT

    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

    QList<QByteArray> runLegacyNav(
        struct mapset *mapset, const char *label, const VehicleProfile &prof, Point2i start, Point2i end) {
        Router router;
        router.setMapSet(MapSet(mapset));
        router.setProjection(projection_mg);
        router.setProfile(&prof);
        struct route bridge(&router);

        struct attr parent{};
        parent.type = attr_navit;
        parent.u.navit = nullptr;
        struct attr *attrs[] = {nullptr};
        std::unique_ptr<struct navigation, NavDeleter> nav(navigation_new(&parent, attrs));
        int levels[3] = {50, 200, 500};
        navigation_set_announce(nav.get(), type_street_2_city, levels);
        navigation_set_announce(nav.get(), type_street_3_city, levels);
        navigation_set_announce(nav.get(), type_street_4_city, levels);
        navigation_set_announce(nav.get(), type_footway, levels);
        navigation_set_route(nav.get(), &bridge);

        router.setPosition(start, projection_mg, false);
        router.setDestination({end, projection_mg, {}}, false);

        QList<QByteArray> out;
        struct attr st{};
        const int status = navigation_get_attr(nav.get(), attr_nav_status, &st, nullptr) ? int(st.u.num) : -99;
        out << QString::asprintf("%s status=%d", label, status).toUtf8();

        if (struct map *nmap = navigation_get_map(nav.get())) {
            MapCursor cursor({Map(nmap)});
            while (MapItem *item = cursor.next()) {
                if (item->type() == type_nav_position || item->type() == type_nav_none) continue;
                const int len = item->number(attr_length).value_or(-1);
                const QString text = item->text(attr_navigation_long);
                out << QString::asprintf("  %s len=%d text=%s", item->type().name(), len, text.toUtf8().constData())
                           .toUtf8();
            }
        }
        return out;
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        route_init();
        navigation_init();

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
        QVERIFY(profile("pedestrian") != nullptr);
    }

    /** Characterization test against legacy navigation.c on search_test.bin */
    void goldenNavigation() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        QList<QByteArray> lines;
        lines << runLegacyNav(
            mapset.get(), "car_ringallee_to_hafenweg", *profile("car"), makePoint(48.0970, 11.4993),
            makePoint(48.1030, 11.5031));
        lines << runLegacyNav(
            mapset.get(), "car_hafenweg_to_ringallee", *profile("car"), makePoint(48.1030, 11.5031),
            makePoint(48.0970, 11.4993));
        lines << runLegacyNav(
            mapset.get(), "ped_to_footway", *profile("pedestrian"), makePoint(48.1002, 11.5010),
            makePoint(48.1039, 11.5045));

        MapFixture::compareWithGolden(lines, "navigation_golden.txt");
    }
};

QTEST_GUILESS_MAIN(TestNavigation)
#include "testNavigation.moc"
