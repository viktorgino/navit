#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/street_flags.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "sanitizers.h"
#include "test_parts.h"
#include "tracking_ways.h"
#include "tunnel_trip.h"

namespace {

/** In meters to the east and the north of 48 N 11 E */
struct Place {
    double east, north;
};

Point2i on_map(Place place) {
    const Point2i origin = *from_geo(projection_mg, {48, 11});
    static const double unit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000;
    return {
        origin.x + static_cast<int>(std::lround(place.east / unit)),
        origin.y + static_cast<int>(std::lround(place.north / unit))};
}

VehicleFix moved(VehicleFix fix, double east, double north) {
    const GeoCoord base = to_geo(projection_mg, on_map({0, 0})), other = to_geo(projection_mg, on_map({east, north}));
    fix.coord.lat += other.lat - base.lat;
    fix.coord.lng += other.lng - base.lng;
    return fix;
}

const VehicleFix unknown{.valid = false, .fixType = 0};

}  // namespace

#define VERIFY_BETWEEN(value, low, high) \
    QVERIFY2((value) >= (low) && (value) <= (high), qPrintable(QString::number(value)))

/**
 * A receiver without positions in a tunnel
 *
 * The road goes 1000 m to the east, then 2000 m through a tunnel with a bend. A side tunnel begins in the middle of it.
 * Behind it there is a junction after 100 m, where the route turns off.
 */
class TestTunnelDrive : public QObject {
    Q_OBJECT

    static constexpr double entrance = 1000, fork = 2000, tunnel_end = 3000;

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;
    MapCollection m_maps;

    struct Street {
        const char *type, *name;
        int flags;
        std::vector<Place> line;
    };
    QByteArray m_text;
    void add(const Street &street) {
        m_text += QByteArray("type=") + street.type + " flags=" + QByteArray::number(AF_ALL | street.flags) +
                  " street_name=\"" + street.name + "\"\n";
        for (const Place &place : street.line) {
            const GeoCoord geo = to_geo(projection_mg, on_map(place));
            m_text += QByteArray::number(geo.lng, 'f', 7) + ' ' + QByteArray::number(geo.lat, 'f', 7) + '\n';
        }
    }

    /** Everything that takes part in a trip */
    struct Car {
        Router router;
        Tracking tracking{tracking_way()};
        Navigation navigation;
        TunnelTrip trip{router, tracking, navigation};

        Car(const MapCollection &maps, const VehicleProfile &profile) {
            navigation.setRouter(&router);
            tracking.setProfile(&profile);
            tracking.setRouter(&router);
            tracking.setMaps(maps);
            router.setProfile(&profile);
            router.setMaps(maps);
        }
        void goTo(Place start, Place end) {
            router.setPosition(on_map(start), projection_mg, false);
            router.setDestination({on_map(end), projection_mg, {}}, false);
            trip.newRoutes = 0;
        }
    };
    std::unique_ptr<Car> car() const { return std::make_unique<Car>(m_maps, m_profiles.front()); }
    /** On the route through the tunnel, the destination is far behind it */
    std::unique_ptr<Car> carOnRoute() const {
        auto ret = car();
        ret->goTo({0, 0}, {3090, 1990});
        return ret;
    }

    /** The receiver finds its position again a bit behind the tunnel */
    static bool isInside(double driven) { return driven >= entrance + 10 && driven < tunnel_end + 30; }
    static std::optional<VehicleFix> loses(const VehicleFix &real, double driven, double) {
        return isInside(driven) ? unknown : real;
    }

    static PointList line(const std::vector<Place> &places) {
        PointList ret;
        for (const Place &place : places) ret.push_back(on_map(place));
        return ret;
    }
    static const TunnelTrip::Second *lastInside(const TunnelTrip &trip) {
        const TunnelTrip::Second *ret = nullptr;
        for (const TunnelTrip::Second &second : trip.seconds) {
            if (second.driven <= tunnel_end) ret = &second;
        }
        return ret;
    }

   private slots:
    void initTestCase_data() { add_tracking_ways(); }

    void initTestCase() {
        QVERIFY(MapFixture::init());
        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error));
        m_profiles = VehicleProfile::fromConfig(config);
        std::erase_if(m_profiles, [](const VehicleProfile &p) { return p.name != "car"; });
        QCOMPARE(m_profiles.size(), std::size_t(1));

        const char *road = "street_4_city";
        add({road, "Approach", 0, {{0, 0}, {1000, 0}}});
        add({road, "Main Tunnel", AF_UNDERGROUND, {{1000, 0}, {1500, 0}, {2000, 0}}});
        add({road, "Main Tunnel", AF_UNDERGROUND, {{2000, 0}, {2400, 0}, {2600, 0}, {3000, 0}}});
        add({road, "Exit Road", 0, {{3000, 0}, {3100, 0}}});
        add({road, "Turning Road", 0, {{3100, 0}, {3100, 2000}}});
        add({road, "Exit Road", 0, {{3100, 0}, {6000, 0}}});
        add({road, "Side Tunnel", AF_UNDERGROUND, {{2000, 0}, {2300, -300}, {2300, -800}}});
        add({road, "Side Road", 0, {{2300, -800}, {2300, -4000}}});
        add({road, "Turning Road", 0, {{3100, 0}, {3100, -3000}, {2300, -3000}}});
        add({"street_2_city", "Upper Street", 0, {{900, 70}, {2900, 70}}});
        /* another one without a junction, but there is one behind it */
        add({road, "Lonely Road", 0, {{0, 9000}, {1000, 9000}}});
        add({road, "Lonely Tunnel", AF_UNDERGROUND, {{1000, 9000}, {1400, 9000}}});
        add({road, "Lonely Tunnel", AF_UNDERGROUND, {{2000, 9000}, {1400, 9000}}});
        add({"footway", "Emergency Exit", AF_UNDERGROUND, {{1400, 9000}, {1400, 9100}}});
        add({road, "Lonely Road", 0, {{2000, 9000}, {3000, 9000}}});
        add({road, "Left", 0, {{3000, 9000}, {4000, 9500}}});
        add({road, "Right", 0, {{3000, 9000}, {4000, 8500}}});
        /* a car park below a house */
        add({"street_service", "Garage", AF_UNDERGROUND, {{0, 12000}, {500, 12000}}});
        QFile file(m_dir.filePath("tunnel.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(m_text), m_text.size());
        file.close();
        const Map map = MapFixture::open("textfile", file.fileName());
        QVERIFY(map);
        m_maps = MapCollection({map});
    }

    /** What the receiver says is the last known speed. The real one is another one in the tunnel. */
    void goesOnAlongTheRoute_data() {
        QTest::addColumn<double>("factor");
        QTest::addColumn<double>("largest"); /* meters */
        QTest::newRow("same speed") << 1. << 60.;
        QTest::newRow("faster") << 1.1 << 240.;
        QTest::newRow("slower") << 0.9 << 200.;
    }
    void goesOnAlongTheRoute() {
        QFETCH(double, factor);
        QFETCH(double, largest);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.speed = [&](double driven, double) { return isInside(driven) ? 80 * factor : 80.; };
        trip.receiver = loses;
        trip.run(trip.line(), 3700);
        /* the same with all positions */
        const auto known = carOnRoute();
        known->trip.speed = trip.speed;
        known->trip.run(trip.line(), 3700);

        for (std::size_t i = 0; i < trip.seconds.size(); i++) {
            const TunnelTrip::Second &now = trip.seconds[i];
            const QByteArray where = QByteArray::number(now.driven, 'f', 0);
            if (now.time < 1) continue;
            QVERIFY2(now.valid, where);
            QCOMPARE(now.estimated, isInside(now.driven));
            QVERIFY2(std::abs(now.shown - now.driven) <= (now.estimated ? largest : 3), where);
            /* it waits in the tunnel */
            if (now.estimated) QVERIFY2(now.shown < tunnel_end, where);
            /* 10 % of the time in the tunnel */
            QVERIFY2(std::abs(now.arrival - known->trip.seconds[i].arrival) <= 15, where);
        }
        const TunnelTrip::Second *end = lastInside(trip);
        qInfo() << "At the end of the tunnel:" << end->shown - end->driven << "m, step back" << trip.largestStepBack;
        if (factor == 1) VERIFY_BETWEEN(end->shown - end->driven, -45., 1.);
        QVERIFY(trip.largestStepBack < 0.7);
        QCOMPARE(trip.newRoutes, 0);
        QVERIFY(std::abs(trip.last().seen - trip.last().driven) < 3);
    }

    /** Also for the one directly behind the tunnel, the driver would hear it too late otherwise */
    void tellsTheManeuverBehindTheTunnel() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            /* it needs some seconds until it works again */
            return driven >= entrance && driven < tunnel_end + 80 ? unknown : real;
        };
        trip.run(trip.line(), 3400);
        QStringList told;
        for (const TunnelTrip::Prompt &prompt : trip.prompts) {
            if (prompt.text.contains("Turning Road") && prompt.driven > entrance) told << prompt.text;
        }
        QVERIFY2(told.size() >= 2, qPrintable(told.join(" / ")));
        /* the distance is the right one for the place where the vehicle really is */
        const TunnelTrip::Second *now = trip.find([](const TunnelTrip::Second &s) { return s.driven >= 2500; });
        QVERIFY(now && now->estimated);
        VERIFY_BETWEEN(now->toManeuver, 580., 625.);
    }

    /** Nobody knows about it. The vehicle isn't shown behind the tunnel where it can't be, and not for ever. */
    void waitsInTheTunnelInAJam() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        double lost = 0;
        trip.speed = [](double driven, double) { return driven > 1800 && driven < tunnel_end ? 9. : 80.; };
        trip.receiver = [&](const VehicleFix &real, double driven, double time) {
            if (!lost && isInside(driven)) lost = time;
            return loses(real, driven, time);
        };
        trip.run(trip.line(), 3700);
        const TunnelTrip::Second *waits =
            trip.find([](const TunnelTrip::Second &s) { return s.estimated && s.speed < 0.1; });
        QVERIFY(waits);
        VERIFY_BETWEEN(waits->shown, tunnel_end - 8, tunnel_end - 3);
        const TunnelTrip::Second *unknown =
            trip.find([](const TunnelTrip::Second &s) { return s.time > 1 && !s.valid; });
        QVERIFY(unknown);
        VERIFY_BETWEEN(unknown->time - lost, 179., 183.);
        QVERIFY(!trip.last().estimated && trip.last().valid);
        VERIFY_BETWEEN(trip.last().shown - trip.last().driven, -3., 3.);
        QCOMPARE(trip.newRoutes, 0);
    }

    /** A hole in the roof, or a jam: the first position is far behind the one that was estimated */
    void comesBackWithoutANewRoute() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.speed = [](double driven, double) { return driven > 1050 && driven < tunnel_end ? 40. : 80.; };
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven >= entrance && driven < 2200 ? unknown : real;
        };
        trip.run(trip.line(), 3700);
        const auto *wrong = trip.find([](const TunnelTrip::Second &s) { return s.driven > 2150; });
        QVERIFY(wrong && wrong->shown - wrong->driven > 600);
        /* it is believed after three positions */
        const auto *right = trip.find([](const TunnelTrip::Second &s) { return s.driven > 2260; });
        QVERIFY(right && !right->estimated);
        VERIFY_BETWEEN(right->shown - right->driven, -3., 3.);
        QCOMPARE(trip.newRoutes, 0);
        QVERIFY(std::abs(trip.last().seen - trip.last().driven) < 3);
    }

    /** The driver takes the other half of the fork in the tunnel */
    void noticesAnotherWayOut_data() {
        QTest::addColumn<int>("period"); /* milliseconds */
        QTest::addColumn<double>("speed");
        for (const int period : {1000, 200, 100}) {
            for (const double speed : {15., 30., 50., 80., 110.})
                QTest::addRow("each %d ms, %.0f km/h", period, speed) << period << speed;
        }
    }
    void noticesAnotherWayOut() {
        QFETCH(int, period);
        QFETCH(double, speed);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.period = period;
        /* it isn't estimated any more after three minutes */
        trip.speed = [&](double driven, double) { return isInside(driven) ? std::max(speed, 40.) : speed; };
        const PointList way = line({{0, 0}, {2000, 0}, {2300, -300}, {2300, -4000}});
        const double exit = 2000 + 300 * std::numbers::sqrt2 + 500;
        trip.receiver = [&](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven >= entrance && driven < exit + 20 ? unknown : real;
        };
        /* a bit wrong, like the ones of a real receiver */
        trip.receiver = [&, receive = trip.receiver](const VehicleFix &real, double driven, double time) {
            std::optional<VehicleFix> ret = receive(real, driven, time);
            if (ret->valid && driven > exit) ret = moved(*ret, 1.5 * std::sin(time * 7), 1.5 * std::cos(time * 5));
            return ret;
        };
        trip.run(way, exit + 700);
        const auto *seen = trip.find([&](const TunnelTrip::Second &s) { return s.driven > exit + 20 && !s.estimated; });
        QVERIFY(seen);
        QVERIFY2(seen->driven < exit + 120, qPrintable(QString::number(seen->driven - exit)));
        QVERIFY(trip.newRoutes >= 1);
        VERIFY_BETWEEN(trip.last().shown - trip.last().driven, -5., 5.);
    }

    /** Whatever the receiver makes of the lost signals, it is the same as without them */
    void ignoresNonsense_data() {
        QTest::addColumn<int>("kind");
        QTest::addColumn<int>("period"); /* milliseconds */
        QTest::addColumn<double>("speed");
        const char *kinds[] = {
            "nothing",
            "the last position again and again",
            "the same, and the vehicle seems to stand",
            "reflections beside the entrance",
            "jumps",
            "a position without a fix",
            "slowly back to the entrance",
            "the last position with a new time",
            "close to the last position"};
        /* The tools that check the memory need minutes for all of them. A third still has each kind with each period
           and with each speed. */
        const int step = slower > 1 ? 3 : 1;
        for (int kind = 0; kind < int(std::size(kinds)); kind++) {
            int count = kind;
            for (const int period : {1000, 200, 100}) {
                count++; /* other speeds than with the period before */
                for (const double speed : {15., 30., 40., 48., 80., 110.}) {
                    if (count++ % step) continue;
                    QTest::addRow("%s, each %d ms, %.0f km/h", kinds[kind], period, speed) << kind << period << speed;
                }
            }
        }
    }
    void ignoresNonsense() {
        QFETCH(int, kind);
        QFETCH(int, period);
        QFETCH(double, speed);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.period = period;
        trip.speed = [&](double, double) { return speed; };
        std::optional<VehicleFix> last;
        double lost = 0;
        trip.receiver = [&](const VehicleFix &real, double driven, double time) -> std::optional<VehicleFix> {
            if (!isInside(driven)) {
                last = real;
                lost = time;
                return real;
            }
            const int count = static_cast<int>(std::ceil(time - lost)); /* seconds */
            VehicleFix fix = *last;
            switch (kind) {
                case 1:
                    return fix;
                case 2:
                    fix.speed = 0;
                    fix.timestampSecs = real.timestampSecs;
                    return fix;
                case 3:
                    fix = moved(fix, count % 3 * 25 - 10, 55 + count % 4 * 15);
                    fix.speed = 20 + count % 5;
                    fix.timestampSecs = real.timestampSecs;
                    return count < 20 ? fix : unknown;
                case 4:
                    if (count % 5) return unknown;
                    fix = moved(real, count % 2 ? 900 : -1500, 400);
                    return fix;
                case 5:
                    fix = moved(real, 0, 30);
                    fix.fixType = 0;
                    return fix;
                case 6:
                    fix = moved(fix, -3. * count, 5);
                    fix.speed = 11;
                    fix.timestampSecs = real.timestampSecs;
                    return count < 15 ? fix : unknown;
                case 7:
                    fix.timestampSecs = real.timestampSecs;
                    return fix;
                case 8:
                    fix = moved(fix, 4 * std::sin(time * 5), 4 * std::cos(time * 3));
                    fix.timestampSecs = real.timestampSecs;
                    return fix;
                default:
                    return std::nullopt;
            }
        };
        /* it isn't estimated any more after three minutes */
        trip.run(trip.line(), std::min(3700., entrance + speed / 3.6 * 170));
        /* a fast one has to begin earlier to get slower at the end */
        const double largest = speed > 100 ? 110 : 60;
        for (const TunnelTrip::Second &now : trip.seconds) {
            if (now.time < 1) continue;
            const QByteArray where = QByteArray::number(now.driven, 'f', 0) + " but " + QByteArray::number(now.shown);
            QVERIFY2(now.valid && std::abs(now.shown - now.driven) < largest, where);
        }
        const TunnelTrip::Second *inside = trip.find([](const TunnelTrip::Second &s) { return s.driven > 1100; });
        QVERIFY(inside && inside->estimated);
        QCOMPARE(trip.newRoutes, 0);
        QVERIFY(trip.largestStepBack < 0.7);
    }

    /** In a cutting before the tunnel. Nobody stands there only because the receiver says so. */
    void repeatsItBeforeTheTunnel_data() {
        QTest::addColumn<int>("period"); /* milliseconds */
        QTest::addColumn<double>("speed");
        QTest::addColumn<bool>("stands");
        for (const int period : {1000, 200, 100}) {
            for (const double speed : {15., 40., 80.}) {
                for (const bool stands : {false, true})
                    QTest::addRow("each %d ms, %.0f km/h%s", period, speed, stands ? ", seems to stand" : "")
                        << period << speed << stands;
            }
        }
    }
    void repeatsItBeforeTheTunnel() {
        QFETCH(int, period);
        QFETCH(double, speed);
        QFETCH(bool, stands);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.period = period;
        trip.speed = [&](double, double) { return speed; };
        std::optional<VehicleFix> last;
        trip.receiver = [&](const VehicleFix &real, double driven, double) {
            if (driven < entrance - 100) last = real;
            VehicleFix fix = *last;
            fix.timestampSecs = real.timestampSecs;
            if (stands && driven >= entrance - 100) fix.speed = 0;
            return fix;
        };
        trip.run(trip.line(), 1300);
        for (const TunnelTrip::Second &now : trip.seconds) {
            const QByteArray where = QByteArray::number(now.driven, 'f', 0) + " but " + QByteArray::number(now.shown);
            QVERIFY2(now.time < 1 || (now.valid && std::abs(now.shown - now.driven) < 45), where);
        }
        QVERIFY(trip.last().estimated);
    }

    /** After three minutes nobody knows where the vehicle is. The place where it was before the tunnel is wrong. */
    void neverGoesBackToTheEntrance() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.speed = [](double driven, double) { return isInside(driven) ? 20. : 50.; };
        std::optional<VehicleFix> last;
        trip.receiver = [&](const VehicleFix &real, double driven, double) {
            if (!isInside(driven)) last = real;
            VehicleFix fix = *last;
            fix.timestampSecs = real.timestampSecs;
            return fix;
        };
        trip.run(trip.line(), 3200);
        QVERIFY(trip.find([](const TunnelTrip::Second &s) { return s.driven > entrance && !s.valid; }));
        for (const TunnelTrip::Second &now : trip.seconds) {
            const QByteArray where = QByteArray::number(now.driven, 'f', 0) + " but " + QByteArray::number(now.shown);
            if (now.driven > entrance + 30) QVERIFY2(!now.valid || now.shown > entrance + 30, where);
        }
        QVERIFY(trip.last().valid && !trip.last().estimated);
        VERIFY_BETWEEN(trip.last().shown - trip.last().driven, -3., 3.);
        QCOMPARE(trip.newRoutes, 0);
    }

    /** There are tunnels with transmitters, and vehicles whose receiver knows the speed of the wheels */
    void believesAReceiverThatWorks_data() {
        QTest::addColumn<int>("period"); /* milliseconds */
        QTest::addColumn<double>("before");
        QTest::addColumn<double>("inside");
        for (const int period : {1000, 200, 100}) {
            QTest::addRow("each %d ms, slower", period) << period << 80. << 40.;
            QTest::addRow("each %d ms, slowly", period) << period << 30. << 12.;
            QTest::addRow("each %d ms, faster", period) << period << 30. << 80.;
        }
    }
    void believesAReceiverThatWorks() {
        QFETCH(int, period);
        QFETCH(double, before);
        QFETCH(double, inside);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.period = period;
        trip.receiver = [](const VehicleFix &real, double driven, double time) {
            return moved(real, 1.5 * std::sin(time), (isInside(driven) ? 12 : 0) + 1.5 * std::cos(time * 0.7));
        };
        trip.speed = [&](double driven, double) {
            if (!isInside(driven)) return before;
            /* with 5 m/s² */
            const double change = 2 * 5 * (driven - entrance - 10 + 0.1) * 3.6 * 3.6;
            return inside < before ? std::max(inside, std::sqrt(std::max(before * before - change, 0.)))
                                   : std::min(inside, std::sqrt(before * before + change));
        };
        trip.run(trip.line(), 3700);
        QVERIFY(!trip.find([](const TunnelTrip::Second &s) { return s.estimated; }));
        QCOMPARE(trip.newRoutes, 0);
    }

    /** There is a red light before the tunnel, and the receiver works. Nothing may go on alone there. */
    void standsBeforeTheTunnel_data() {
        QTest::addColumn<int>("period"); /* milliseconds */
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("braking"); /* m/s² */
        for (const int period : {1000, 200, 100}) {
            for (const double speed : {15., 30., 50., 80.}) {
                for (const double braking : {2.5, 5., 9.})
                    QTest::addRow("each %d ms, %.0f km/h, %.1f m/s2", period, speed, braking)
                        << period << speed << braking;
            }
        }
    }
    void standsBeforeTheTunnel() {
        QFETCH(int, period);
        QFETCH(double, speed);
        QFETCH(double, braking);
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.period = period;
        std::optional<double> stood;
        trip.speed = [&](double driven, double time) {
            const double left = 2 * braking * (980 - driven);
            const double fast = std::min(speed, std::sqrt(std::max(left, 0.)) * 3.6);
            if (fast < 1 && !stood) stood = time;
            return !stood ? fast : time < *stood + 60 ? 0. : std::min(speed, (time - *stood - 60) * 7);
        };
        trip.receiver = [](const VehicleFix &real, double, double time) {
            return moved(real, 0.5 * std::sin(time * 0.7), 0.5 * std::cos(time * 0.5));
        };
        trip.run(trip.line(), 1500);
        for (const TunnelTrip::Second &now : trip.seconds) {
            const QByteArray where = QByteArray::number(now.driven, 'f', 0) + " but " + QByteArray::number(now.shown);
            QVERIFY2(!now.estimated, where);
        }
        QCOMPARE(trip.newRoutes, 0);
    }

    /** It stands before the tunnel, and the position is lost there, too */
    void staysWhereItHasStopped() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.speed = [](double driven, double time) {
            if (driven < 800 || time > 90) return 60.;
            return std::sqrt(std::max(2 * 2.5 * (960 - driven), 0.0)) * 3.6;
        };
        trip.receiver = [](const VehicleFix &real, double, double time) {
            return time > 75 && time < 90 ? unknown : real;
        };
        trip.run(trip.line(), 1600);
        QVERIFY(!trip.find([](const TunnelTrip::Second &s) { return s.estimated && s.time < 90; }));
        for (const TunnelTrip::Second &now : trip.seconds) {
            if (now.time > 76 && now.time < 90) QVERIFY(!now.valid);
        }
        QCOMPARE(trip.newRoutes, 0);
    }

    /** Below trees or between high houses. It is only lost then, like before. */
    void onlyEstimatesInTunnels() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven > 200 && driven < 500 ? unknown : real;
        };
        trip.run(trip.line(), 900);
        QVERIFY(!trip.find([](const TunnelTrip::Second &s) { return s.estimated; }));
        const auto *lost = trip.find([](const TunnelTrip::Second &s) { return s.driven > 250; });
        QVERIFY(lost && !lost->valid);
    }

    /** Up to where the driver has to decide something */
    void goesOnWithoutARoute() {
        {
            const auto c = car();
            TunnelTrip &trip = c->trip;
            trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
                return driven >= 900 && driven < 2020 ? unknown : real;
            };
            trip.run(line({{0, 9000}, {2900, 9000}}), 2600);
            for (const TunnelTrip::Second &now : trip.seconds) {
                if (now.time < 1) continue;
                const QByteArray where = QByteArray::number(now.driven, 'f', 0);
                QVERIFY2(now.valid && std::abs(now.shown - now.driven) < 60, where);
                QCOMPARE(now.estimated, now.driven >= 900 && now.driven < 2020);
            }
        }
        const auto c = car();
        TunnelTrip &trip = c->trip;
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven >= entrance ? unknown : real;
        };
        trip.run(line({{0, 0}, {3000, 0}}), 2900);
        QVERIFY(trip.last().estimated);
        VERIFY_BETWEEN(trip.last().shown, fork - 8, fork);
    }

    void ignoresCarParks() {
        const auto c = car();
        TunnelTrip &trip = c->trip;
        trip.speed = [](double, double) { return 20.; };
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven >= 100 ? unknown : real;
        };
        trip.run(line({{0, 12000}, {500, 12000}}), 400);
        QVERIFY(!trip.find([](const TunnelTrip::Second &s) { return s.estimated; }));
        QVERIFY(!trip.last().valid);
    }

    /** Somebody chooses another destination in the tunnel */
    void takesTheWayOfANewRoute() {
        const auto c = carOnRoute();
        TunnelTrip &trip = c->trip;
        const double exit = 2000 + 300 * std::numbers::sqrt2 + 500;
        bool isChosen = false;
        trip.receiver = [&](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            if (driven > 1500 && !std::exchange(isChosen, true))
                c->router.setDestination({on_map({2300, -2500}), projection_mg, {}}, false);
            return driven >= entrance && driven < exit + 20 ? unknown : real;
        };
        trip.run(line({{0, 0}, {2000, 0}, {2300, -300}, {2300, -4000}}), exit + 500);
        for (const TunnelTrip::Second &now : trip.seconds) {
            if (now.time < 1) continue;
            const QByteArray where = QByteArray::number(now.driven, 'f', 0) + " but " + QByteArray::number(now.shown);
            QVERIFY2(now.valid && std::abs(now.shown - now.driven) < 60, where);
        }
        QCOMPARE(trip.newRoutes, 1);
    }

    /** The trip ends where the vehicle is, and not where it is only expected */
    void stopsBeforeAWaypoint() {
        const auto c = car();
        c->goTo({0, 0}, {2500, 0});
        TunnelTrip &trip = c->trip;
        trip.receiver = [](const VehicleFix &real, double driven, double) -> std::optional<VehicleFix> {
            return driven >= entrance ? unknown : real;
        };
        trip.run(line({{0, 0}, {3000, 0}}), 2900);
        QVERIFY(trip.last().estimated);
        VERIFY_BETWEEN(trip.last().shown, 2490., 2500.);
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    TestTunnelDrive test;
    return run_test_part(test);
}

#include "testTunnelDrive.moc"
