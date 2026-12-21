#include <QDateTime>
#include <QSignalSpy>
#include <QTest>

#include <vector>

#include "config_loader.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"

namespace {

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

        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
        QVERIFY(profile("car") != nullptr);
    }

    /** Verifies exact regression parity with legacy track.c on search_test.bin */
    void goldenTrace() {
        const MapFixture::MapPtr map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map != nullptr);
        const MapFixture::MapsetPtr mapset = MapFixture::mapset({map.get()});
        QVERIFY(mapset != nullptr);

        Tracking tracking;
        tracking.setMapSet(MapSet(mapset.get()));
        tracking.setProfile(profile("car"));
        tracking.setProjection(projection_mg);

        QSignalSpy spy(&tracking, &Tracking::updated);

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
        for (const FixInput &input : trace) {
            VehicleFix fix;
            fix.coord = {
                static_cast<double>(static_cast<float>(input.lat)), static_cast<double>(static_cast<float>(input.lng))};
            fix.speed = input.speed;
            fix.direction = input.direction;
            fix.fixType = input.fixType;
            fix.valid = input.valid;
            fix.timestampSecs = QDateTime::fromString(QString::fromLatin1(input.time), Qt::ISODate).toSecsSinceEpoch();

            tracking.update(fix);
            const TrackingUpdate &u = tracking.current();

            const QByteArray street = u.streetName.isEmpty() ? QByteArray("-") : u.streetName.toUtf8();
            const QByteArray sys = u.streetNameSystematic.isEmpty() ? QByteArray("-") : u.streetNameSystematic.toUtf8();

            lines << QString::asprintf(
                         "%s valid=%d pos=%d,%d seg=%d sdir=%d dir=%.1f mdir=%.1f spd=%.1f max=%d tunnel=%d "
                         "street=%s sys=%s",
                         input.label, static_cast<int>(u.validity), u.snappedMapCoord.x, u.snappedMapCoord.y,
                         u.segmentIndex, u.streetDirection, u.direction, u.matchedDirection, u.speed, u.speedLimit,
                         u.inTunnel ? 1 : 0, street.constData(), sys.constData())
                         .toUtf8();
        }
        QCOMPARE(spy.count(), static_cast<int>(std::size(trace)));
        MapFixture::compareWithGolden(lines, "tracking_golden.txt");
    }
};

QTEST_MAIN(TestTracking)
#include "testTracking.moc"
