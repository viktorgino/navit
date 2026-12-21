#include <QTest>

#include <memory>
#include <vector>

#include "config_loader.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "vehicle.h"

extern "C" {
#include "track.h"
}

namespace {

struct TrackingDeleter {
    void operator()(struct tracking *tr) const { tracking_destroy(tr); }
};

class MockVehiclePlugin : public QObject, public NavitVehiclePlugin {
    Q_OBJECT

   public:
    bool valid = true;
    coord_geo pos{0, 0};
    QString time = "2026-01-01T12:00:00Z";
    double speed = 0;
    double direction = 0;
    int fixType = 2;
    int lag = 0;

    int set_attr(struct attr *) override { return 0; }
    bool isPositionValid() override { return valid; }
    coord_geo getPosition() override { return pos; }
    QString getIso8601Time() override { return time; }
    double getSpeed() override { return speed; }
    double getDirection() override { return direction; }
    int getFixType() override { return fixType; }
    int getLag() override { return lag; }

   signals:
    void positionValidChanged(const bool &isValid) override;
    void positionChanged(const coord_geo &position) override;
};

class MockVehicleFactory : public NavitVehicleFactory {
   public:
    MockVehiclePlugin *plugin = nullptr;
    NavitVehiclePlugin *instantiate(NavitInterface *) override {
        plugin = new MockVehiclePlugin();
        return plugin;
    }
};

struct FixInput {
    const char *label;
    double lat;
    double lng;
    double speed;
    double direction;
    int fixType = 2;
    bool valid = true;
    const char *time = "2026-01-01T12:00:00Z";
};

}  // namespace

class TestTracking : public QObject {
    Q_OBJECT

    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        tracking_init();

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
    }

    /** Characterization test against legacy track.c on search_test.bin */
    void goldenTrace() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        struct attr *attrs[] = {nullptr};
        const std::unique_ptr<struct tracking, TrackingDeleter> tr(tracking_new(nullptr, attrs));
        QVERIFY(tr != nullptr);
        tracking_set_mapset(tr.get(), mapset.get());

        MockVehicleFactory factory;
        Vehicle vehicle(nullptr, nullptr, &factory);
        const VehicleProfile *car = profile("car");

        const FixInput trace[] = {
            // Ringallee (ref "B 1") heading NNE towards Hauptstraße
            {"ringallee_1", 48.0970, 11.4993, 50.0, 350.0, 2, true, "2026-01-01T12:00:01Z"},
            {"ringallee_2", 48.0990, 11.4995, 50.0, 20.0, 2, true, "2026-01-01T12:00:02Z"},
            // Hauptstraße (way 1000) heading ENE with slight lateral noise
            {"hauptstr_1", 48.10015, 11.50050, 40.0, 72.0, 2, true, "2026-01-01T12:00:03Z"},
            {"hauptstr_2", 48.10035, 11.50150, 40.0, 74.0, 2, true, "2026-01-01T12:00:04Z"},
            {"hauptstr_3", 48.10055, 11.50250, 35.0, 73.0, 2, true, "2026-01-01T12:00:05Z"},
            // Turn north onto Hafenweg (maxspeed=30)
            {"hafenweg_1", 48.10130, 11.50315, 28.0, 6.0, 2, true, "2026-01-01T12:00:06Z"},
            {"hafenweg_2", 48.10250, 11.50318, 28.0, 356.0, 2, true, "2026-01-01T12:00:07Z"},
            // Static stop on Hafenweg (below car static_speed=5 and static_distance=25)
            {"hafenweg_static", 48.10251, 11.50318, 1.0, 356.0, 2, true, "2026-01-01T12:00:08Z"},
            // U-turn south on Hafenweg
            {"hafenweg_uturn", 48.10180, 11.50312, 25.0, 185.0, 2, true, "2026-01-01T12:00:09Z"},
            // Off-road far from any street (in Alphasee)
            {"offroad", 48.10750, 11.49300, 30.0, 90.0, 2, true, "2026-01-01T12:00:10Z"},
            // Back on Hauptstraße (way 1001) heading ENE
            {"hauptstr_east", 48.10090, 11.50450, 45.0, 73.0, 2, true, "2026-01-01T12:00:11Z"},
            // Invalid GPS fix
            {"invalid_fix", 48.10090, 11.50450, 0.0, 0.0, 0, false, "2026-01-01T12:00:12Z"},
        };

        QList<QByteArray> lines;
        for (const FixInput &fix : trace) {
            factory.plugin->valid = fix.valid;
            factory.plugin->pos = {static_cast<float>(fix.lng), static_cast<float>(fix.lat)};
            factory.plugin->speed = fix.speed;
            factory.plugin->direction = fix.direction;
            factory.plugin->fixType = fix.fixType;
            factory.plugin->time = QString::fromLatin1(fix.time);

            tracking_update(tr.get(), &vehicle, car, projection_mg);

            struct attr a_valid{}, a_dir{}, a_dir_matched{}, a_speed{}, a_maxspeed{}, a_street{}, a_sys{};
            const int valid =
                tracking_get_attr(tr.get(), attr_position_valid, &a_valid, nullptr) ? int(a_valid.u.num) : -1;
            const double dir =
                tracking_get_attr(tr.get(), attr_position_direction, &a_dir, nullptr) ? *a_dir.u.numd : -1.0;
            const double dir_matched =
                tracking_get_attr(tr.get(), attr_position_direction_matched, &a_dir_matched, nullptr)
                    ? *a_dir_matched.u.numd
                    : -1.0;
            const double speed =
                tracking_get_attr(tr.get(), attr_position_speed, &a_speed, nullptr) ? *a_speed.u.numd : -1.0;
            const int maxspeed =
                tracking_get_attr(tr.get(), attr_maxspeed, &a_maxspeed, nullptr) ? int(a_maxspeed.u.num) : -1;
            QByteArray street =
                tracking_get_attr(tr.get(), attr_street_name, &a_street, nullptr) ? QByteArray(a_street.u.str) : "-";
            QByteArray sys = tracking_get_attr(tr.get(), attr_street_name_systematic, &a_sys, nullptr)
                                 ? QByteArray(a_sys.u.str)
                                 : "-";
            const struct coord *pos = tracking_get_pos(tr.get());
            const int seg_pos = tracking_get_segment_pos(tr.get());
            const int street_dir = tracking_get_street_direction(tr.get());
            const int tunnel = tracking_get_current_tunnel(tr.get());

            lines << QString::asprintf(
                         "%s valid=%d pos=%d,%d seg=%d sdir=%d dir=%.1f mdir=%.1f spd=%.1f max=%d tunnel=%d "
                         "street=%s sys=%s",
                         fix.label, valid, pos->x, pos->y, seg_pos, street_dir, dir, dir_matched, speed, maxspeed,
                         tunnel, street.constData(), sys.constData())
                         .toUtf8();
        }
        MapFixture::compareWithGolden(lines, "tracking_golden.txt");
    }
};

QTEST_MAIN(TestTracking)
#include "testTracking.moc"
