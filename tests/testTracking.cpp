#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/tracking.h"
#include "core/tunnel_drive.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "tracking_ways.h"

#include "core/item_type.h"
#include "core/street_flags.h"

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

/** Each one is 10 s after the last one */
VehicleFix makeFix(double lat, double lng, double speed, double direction, int fixType = 2, bool valid = true) {
    static qint64 timestampSecs = 1767268800;
    timestampSecs += 10;
    return VehicleFix{
        .coord = {lat, lng},
        .speed = speed,
        .direction = direction,
        .valid = valid,
        .fixType = fixType,
        .lag = 0,
        .timestampSecs = timestampSecs,
    };
}

}  // namespace

class TestTracking : public QObject {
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
        Map map;
        MapCollection mapset;
    };

    SyntheticMap openTextMap(const QString &filename, const QByteArray &content) {
        const QString path = m_dir.filePath(filename);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(content);
        file.close();
        Map map = MapFixture::open("textfile", path);
        if (!map) return {};
        return {map, MapCollection({map})};
    }

   private slots:
    void initTestCase_data() { add_tracking_ways(); }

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
    }

    /** Verifies exact regression parity with legacy track.c on search_test.bin */
    void goldenTrace() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapCollection mapset({map});

        Tracking tracking(tracking_way());
        tracking.setMaps(mapset);
        tracking.setProfile(profile("car"));
        tracking.setProjection(projection_mg);

        QSignalSpy spy(&tracking, &Tracking::updated);

        const FixInput trace[] = {
            // Ringallee (ref "B 1") heading NNE towards Hauptstraße
            {"ringallee_1", 48.0970, 11.4993, 50.0, 350.0, 2, true, "2026-01-01T12:00:15Z"},
            {"ringallee_2", 48.0990, 11.4995, 50.0, 20.0, 2, true, "2026-01-01T12:00:30Z"},
            // Hauptstraße (way 1000) heading ENE with slight lateral noise
            {"hauptstr_1", 48.10015, 11.50050, 40.0, 72.0, 2, true, "2026-01-01T12:00:45Z"},
            {"hauptstr_2", 48.10035, 11.50150, 40.0, 74.0, 2, true, "2026-01-01T12:01:00Z"},
            {"hauptstr_3", 48.10055, 11.50250, 35.0, 73.0, 2, true, "2026-01-01T12:01:15Z"},
            // Turn north onto Hafenweg (maxspeed=30)
            {"hafenweg_1", 48.10130, 11.50315, 28.0, 6.0, 2, true, "2026-01-01T12:01:30Z"},
            {"hafenweg_2", 48.10250, 11.50318, 28.0, 356.0, 2, true, "2026-01-01T12:01:45Z"},
            // Static stop on Hafenweg (below car static_speed=5 and static_distance=25)
            {"hafenweg_static", 48.10251, 11.50318, 1.0, 356.0, 2, true, "2026-01-01T12:02:00Z"},
            // U-turn south on Hafenweg
            {"hafenweg_uturn", 48.10180, 11.50312, 25.0, 185.0, 2, true, "2026-01-01T12:02:15Z"},
            // Off-road far from any street (in Alphasee)
            {"offroad", 48.10750, 11.49300, 30.0, 90.0, 2, true, "2026-01-01T12:02:30Z"},
            // Back on Hauptstraße (way 1001) heading ENE
            {"hauptstr_east", 48.10090, 11.50450, 45.0, 73.0, 2, true, "2026-01-01T12:02:45Z"},
            // Invalid GPS fix
            {"invalid_fix", 48.10090, 11.50450, 0.0, 0.0, 0, false, "2026-01-01T12:03:00Z"},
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
        MapFixture::compareWithGolden(
            lines, tracking_way().useHistory ? "tracking_golden_history.txt" : "tracking_golden.txt");
    }

    /** Synthetic normal road snapping, speed limit, and street name lookup */
    void normalRoadSnapping() {
        const SyntheticMap m = openTextMap(
            "normal.txt",
            "type=street_3_city street_name=\"Main Avenue\" street_name_systematic=\"A 1\" maxspeed=50 flags=" +
                QByteArray::number(AF_ALL | AF_SPEED_LIMIT) +
                "\n"
                "11.5000 48.1000\n"
                "11.5050 48.1000\n");
        QVERIFY(m.map);

        Tracking tracking(tracking_way());
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));

        // Fix offset ~8 m north of the east-west road centerline
        tracking.update(makeFix(48.10007, 11.5020, 45.0, 90.0));
        const TrackingUpdate &u = tracking.current();

        QCOMPARE(u.validity, TrackingValidity::Valid);
        QVERIFY(u.matchedItem.has_value());
        QCOMPARE(u.streetName, QString("Main Avenue"));
        QCOMPARE(u.streetNameSystematic, QString("A 1"));
        QCOMPARE(u.speedLimit, 50);
        QCOMPARE(u.streetDirection, 1);
        QCOMPARE(u.inTunnel, false);
        QVERIFY(std::abs(u.snappedCoord.lat - 48.1000) < 0.00002);
        QVERIFY(std::abs(u.snappedCoord.lng - 11.5020) < 0.00005);
        QVERIFY(u.offRouteDistance > 4.0 && u.offRouteDistance < 15.0);
    }

    /** The receiver is often faster than the maps, and somebody can load the first map while the vehicle is parked */
    void findsTheStreetWhileStanding() {
        Tracking tracking(tracking_way());
        tracking.setProfile(profile("car"));
        const auto stand = [&] {
            for (int i = 0; i < 5; i++) tracking.update(makeFix(48.1050, 11.50001, 0, 0));
        };
        stand();
        QCOMPARE(tracking.current().validity, TrackingValidity::Static);
        QVERIFY(!tracking.current().matchedItem);

        const SyntheticMap m = openTextMap(
            "standing.txt",
            "type=street_2_city street_name=\"High Street\" country_id=276\n"
            "11.5000 48.1000\n"
            "11.5000 48.1100\n");
        QVERIFY(m.map);
        tracking.setMaps(m.mapset);
        stand();
        QCOMPARE(tracking.current().validity, TrackingValidity::Static);
        QCOMPARE(tracking.current().countryId, 276);
        QCOMPARE(tracking.current().streetName, QString("High Street"));
    }

    /** Parallel one-way roads: heading disambiguates eastbound vs westbound carriageway */
    void parallelRoadDisambiguation() {
        const SyntheticMap m = openTextMap(
            "parallel.txt",
            "type=street_3_city street_name=\"Eastbound\" flags=" + QByteArray::number(AF_ALL | AF_ONEWAY) +
                "\n"
                "11.5000 48.10000\n"
                "11.5050 48.10000\n"
                "type=street_3_city street_name=\"Westbound\" flags=" +
                QByteArray::number(AF_ALL | AF_ONEWAYREV) +
                "\n"
                "11.5000 48.10012\n"
                "11.5050 48.10012\n");
        QVERIFY(m.map);

        Tracking tracking(tracking_way());
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));

        // Midpoint between both carriageways, heading east -> must snap to Eastbound
        tracking.update(makeFix(48.10006, 11.5020, 60.0, 90.0));
        QCOMPARE(tracking.current().streetName, QString("Eastbound"));
        QCOMPARE(tracking.current().streetDirection, 1);

        // Same latitude, heading west -> must snap to Westbound. It is another vehicle, nobody gets there.
        tracking.forgetWay();
        tracking.update(makeFix(48.10006, 11.5025, 60.0, 270.0));
        QCOMPARE(tracking.current().streetName, QString("Westbound"));
        QCOMPARE(tracking.current().streetDirection, -1);
    }

    /** U-turn on a two-way street flips streetDirection from +1 to -1 */
    void uTurnDetection() {
        const SyntheticMap m = openTextMap(
            "uturn.txt", "type=street_2_city street_name=\"Loop Street\" flags=" + QByteArray::number(AF_ALL) +
                             "\n"
                             "11.5000 48.1000\n"
                             "11.5040 48.1000\n");
        QVERIFY(m.map);

        Tracking tracking(tracking_way());
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));

        tracking.update(makeFix(48.1000, 11.5015, 35.0, 90.0));
        QCOMPARE(tracking.current().streetDirection, 1);

        tracking.update(makeFix(48.1000, 11.5025, 35.0, 90.0));
        QCOMPARE(tracking.current().streetDirection, 1);

        // Execute U-turn heading west
        tracking.update(makeFix(48.1000, 11.5022, 25.0, 270.0));
        QCOMPARE(tracking.current().streetDirection, -1);
        QCOMPARE(tracking.current().streetName, QString("Loop Street"));
    }

    /** Without the history a match is only sure if everything fits, a new route may be calculated because of it */
    void confidence() {
        const SyntheticMap m = openTextMap(
            "confidence.txt",
            "type=street_2_city street_name=\"First\"\n"
            "11.5000 48.1000\n"
            "11.5040 48.1000\n"
            "type=street_2_city street_name=\"Second\"\n"
            "11.5040 48.1000\n"
            "11.5080 48.1000\n"
            "type=street_2_city street_name=\"Beside\"\n"
            "11.5080 48.1003\n"
            "11.5120 48.1003\n");
        QVERIFY(m.map);
        Tracking tracking({.useHistory = false});
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));
        const auto confidence = [&](const VehicleFix &fix) {
            tracking.update(fix);
            return tracking.current().confidence;
        };

        QCOMPARE(confidence(makeFix(48.1000, 11.5010, 40.0, 90.0)), 0.0); /* it wasn't on this street before */
        QCOMPARE(confidence(makeFix(48.1000, 11.5015, 40.0, 90.0)), 1.0);
        QCOMPARE(confidence(makeFix(48.1000, 11.5020, 40.0, 285.0)), 1.0); /* the other direction of the street */
        QCOMPARE(confidence(makeFix(48.1000, 11.5024, 40.0, 130.0)), 0.0);
        QCOMPARE(confidence(makeFix(48.1000, 11.5028, 8.0, 90.0)), 0.0);
        QCOMPARE(confidence(makeFix(48.10015, 11.5032, 40.0, 90.0)), 0.0); /* 17 m beside the street */
        QCOMPARE(tracking.current().streetName, QString("First"));
        QCOMPARE(confidence(makeFix(48.10005, 11.5045, 40.0, 90.0)), 1.0); /* the next street */
        QCOMPARE(tracking.current().streetName, QString("Second"));
        QCOMPARE(confidence(makeFix(48.1003, 11.5085, 40.0, 90.0)), 0.0); /* no connection */
        QCOMPARE(tracking.current().streetName, QString("Beside"));
        QCOMPARE(confidence(makeFix(48.1003, 11.5090, 40.0, 90.0)), 1.0);
        QCOMPARE(confidence(makeFix(48.1100, 11.5090, 40.0, 90.0)), 0.0);
        QVERIFY(!tracking.current().matchedItem);
    }

    /** Tunnel segment (AF_UNDERGROUND): sets inTunnel, and an estimated position can be used there */
    void tunnelDetectionAndEstimate() {
        const SyntheticMap m = openTextMap(
            "tunnel.txt", "type=street_3_city street_name=\"Approach\" flags=" + QByteArray::number(AF_ALL) +
                              "\n"
                              "11.5000 48.1000\n"
                              "11.5020 48.1000\n"
                              "type=street_3_city street_name=\"City Tunnel\" flags=" +
                              QByteArray::number(AF_ALL | AF_UNDERGROUND) +
                              "\n"
                              "11.5020 48.1000\n"
                              "11.5060 48.1000\n"
                              "type=street_3_city street_name=\"Exit Road\" flags=" +
                              QByteArray::number(AF_ALL) +
                              "\n"
                              "11.5060 48.1000\n"
                              "11.5080 48.1000\n");
        QVERIFY(m.map);

        Tracking tracking(tracking_way());
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));

        // Surface approach
        tracking.update(makeFix(48.1000, 11.5010, 54.0, 90.0, 2));
        QCOMPARE(tracking.current().streetName, QString("Approach"));
        QCOMPARE(tracking.current().inTunnel, false);

        tracking.update(makeFix(48.1000, 11.5025, 54.0, 90.0, 0));
        QCOMPARE(tracking.current().streetName, QString("City Tunnel"));
        QCOMPARE(tracking.current().inTunnel, true);
        QVERIFY(tracking.current().streetFlags & AF_UNDERGROUND);

        // The only way goes on up to the end, because there is no junction
        const OnlyWay way = tracking.onlyWay(100, 1000);
        QCOMPARE(way.streets.size(), std::size_t(2));
        QCOMPARE(way.streets[0].item, *tracking.current().matchedItem);
        QCOMPARE(way.streets[0].line.front(), tracking.current().snappedMapCoord);
        QCOMPARE(way.streets[1].line.front(), way.streets[0].line.back());
        QVERIFY(!(way.streets[1].flags & AF_UNDERGROUND));

        // Where the vehicle probably is, until there is a position again
        const OnlyWay::Street &street = way.streets[0];
        const Point2i end = street.line.back();
        tracking.useEstimate(
            {.street = street.item,
             .streetFlags = street.flags,
             .streetDirection = street.direction,
             .begin = street.line.front(),
             .end = end,
             .position = {end.x - 10, end.y},
             .speed = 20,
             .ahead = {}});
        QVERIFY(tracking.current().estimated && tracking.current().inTunnel);
        QCOMPARE(tracking.current().validity, TrackingValidity::Valid);
        QCOMPARE(tracking.current().snappedMapCoord, Point2i(end.x - 10, end.y));
        QCOMPARE(tracking.current().streetName, QString("City Tunnel"));
        QCOMPARE(tracking.current().speed, 20.);
        QCOMPARE(tracking.current().confidence, 0.);

        // It stands behind the tunnel. This is close to the estimate, but it isn't the same place.
        tracking.update(makeFix(48.1000, 11.5061, 0.0, 90.0, 2));
        QCOMPARE(tracking.current().streetName, QString("Exit Road"));
        QCOMPARE(tracking.current().inTunnel, false);
        QCOMPARE(tracking.current().estimated, false);
    }

    /** Noisy heading smoothing across 359/1 wraparound + extreme off-road fallback */
    void noisyFixAndHeadingSmoothing() {
        const SyntheticMap m = openTextMap(
            "noisy.txt", "type=street_3_city street_name=\"North Road\" flags=" + QByteArray::number(AF_ALL) +
                             "\n"
                             "11.5000 48.1000\n"
                             "11.5000 48.1050\n");
        QVERIFY(m.map);

        TrackingConfig cfg = tracking_way();
        cfg.cdfHistSize = 4;
        Tracking tracking(cfg);
        tracking.setMaps(m.mapset);
        tracking.setProfile(profile("car"));

        // Feed oscillating headings around North (0 deg): 350, 10, 352, 8 -> circular mean ~0 deg
        const double noisyHeadings[] = {350.0, 10.0, 352.0, 8.0};
        for (int i = 0; i < 4; ++i) {
            tracking.update(makeFix(48.1010 + i * 0.0005, 11.50002, 50.0, noisyHeadings[i]));
        }
        const double dir = tracking.current().direction;
        QVERIFY2(dir < 5.0 || dir > 355.0, qPrintable(QString("Expected smoothed heading near 0, got %1").arg(dir)));
        QCOMPARE(tracking.current().streetName, QString("North Road"));
        QCOMPARE(tracking.current().streetDirection, 1);

        // Feed > kMaxCdfHistSize fixes to verify bounded history stability
        for (int i = 0; i < TrackingConfig::kMaxCdfHistSize * 2; ++i) {
            tracking.update(makeFix(48.1025 + (i % 10) * 0.0001, 11.5000, 40.0, 0.0));
        }
        QCOMPARE(tracking.current().streetName, QString("North Road"));

        // Far off-road fix (~400 m east) -> must fall back to raw fix. With the history a single one isn't enough.
        if (cfg.useHistory) {
            tracking.update(makeFix(48.1025, 11.5055, 40.0, 90.0));
            QCOMPARE(tracking.current().streetName, QString("North Road"));
            QCOMPARE(tracking.current().confidence, 0.);
        }
        tracking.update(makeFix(48.1025, 11.5055, 40.0, 90.0));
        QVERIFY(!tracking.current().matchedItem.has_value());
        QCOMPARE(tracking.current().streetDirection, 0);
        QVERIFY(tracking.current().streetName.isEmpty());
        QVERIFY(std::abs(tracking.current().snappedCoord.lng - 11.5055) < 0.0001);
    }
};

QTEST_MAIN(TestTracking)
#include "testTracking.moc"
