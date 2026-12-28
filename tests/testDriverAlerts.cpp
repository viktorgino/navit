#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

#include "benchmark/allocations.h"
#include "config_loader.h"
#include "core/alert_places.h"
#include "core/alert_watcher.h"
#include "core/camera_rules.h"
#include "core/geometry.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "sanitizers.h"

namespace {

/** In meters to the east and the north of 52 N 3 W */
struct Place {
    double east, north;
};

Point2i on_map(Place place) {
    const Point2i origin = *from_geo(projection_mg, {52, -3});
    static const double unit = map_distance(projection_mg, origin, {origin.x + 10000, origin.y}) / 10000;
    return {
        origin.x + static_cast<int>(std::lround(place.east / unit)),
        origin.y + static_cast<int>(std::lround(place.north / unit))};
}

using Line = std::vector<Place>;

PointList points(const Line &line) {
    PointList ret;
    std::ranges::transform(line, std::back_inserter(ret), on_map);
    return ret;
}

/** A way to the east with some places on it, and nothing else */
AlertWay straight(double length, std::vector<AlertPlace> places, int limit = -1) {
    AlertWay ret;
    ret.add(points({{0, 0}, {length, 0}}), type_street_2_land, AF_ALL, limit);
    for (AlertPlace &place : places) place.position = ret.at(place.distance);
    ret.places = std::move(places);
    return ret;
}

AlertPlace place(AlertKind kind, double distance, double speed = 0) {
    return {.kind = kind, .distance = distance, .length = kind == AlertKind::SharpBend ? 30. : 0., .speed = speed};
}

AlertSettings everything() {
    return {.levelCrossings = true, .sharpBends = true, .speedCameras = true, .schools = true, .voice = true};
}

/** Drives along a way */
struct Drive {
    struct Seen {
        double driven;
        DriverAlert alert;
    };

    DriverAlerts alerts;
    DriverAlerts::Position position{.direction = 90, .camerasAllowed = true};
    std::vector<Seen> seen;
    std::vector<AlertKind> said; /**< What the driver heard, if the voice is always ready */

    explicit Drive(AlertWay way, const AlertSettings &settings = everything()) {
        alerts.setSettings(settings);
        alerts.setWay(std::move(way));
    }
    std::optional<DriverAlert> at(double driven, double speed = 50) {
        position.point = alerts.way().at(driven);
        return show(driven, speed);
    }
    std::optional<DriverAlert> show(double driven, double speed) {
        position.speed = speed;
        position.time += std::chrono::seconds(1);
        const std::optional<DriverAlert> ret = alerts.update(position);
        if (ret) seen.push_back({driven, *ret});
        /* like Navit::findAlert() */
        if (ret && !alerts.isSaid(ret->number)) {
            if (ret->kind != AlertKind::School) said.push_back(ret->kind);
            alerts.setSaid(ret->number);
        }
        return ret;
    }
    void run(double from, double to, double speed = 50) {
        for (double driven = from; driven < to; driven += speed / 3.6) at(driven, speed);
    }
    /** How many different ones there were */
    int count() const {
        std::vector<uint64_t> numbers;
        for (const Seen &s : seen) numbers.push_back(s.alert.number);
        std::ranges::sort(numbers);
        const auto same = std::ranges::unique(numbers);
        return static_cast<int>(same.begin() - numbers.begin());
    }
};

/** Part of a circle that begins at a place, with a point every few meters */
void add_bend(Line &line, double radius, double degrees, bool isLeft, double &heading) {
    constexpr double degree = std::numbers::pi / 180;
    const int count = std::max(static_cast<int>(radius * degrees * degree / 6), 4);
    for (int i = 0; i < count; i++) {
        heading += (isLeft ? -1 : 1) * degrees / count;
        const double step = radius * degrees * degree / count;
        line.push_back(
            {line.back().east + step * std::sin(heading * degree),
             line.back().north + step * std::cos(heading * degree)});
    }
}

/** A Tuesday, when there are children at the schools */
QDateTime morning() { return QDateTime::fromString("2026-11-24T08:30:00Z", Qt::ISODate); }

AlertWay way_of(const Line &line, int flags = AF_ALL) {
    AlertWay ret;
    ret.add(points(line), type_street_2_land, flags, -1);
    return ret;
}

}  // namespace

/** Which alerts there are for a driver, with small invented streets */
class TestDriverAlerts : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;
    int m_files = 0;

    const VehicleProfile &car() const { return m_profiles.front(); }

    /** Streets and places in the memory, as a map of the type textfile */
    struct Town {
        QByteArray text;

        static QByteArray geo(Place place) {
            const GeoCoord geo = to_geo(projection_mg, on_map(place));
            return QByteArray::number(geo.lng, 'f', 7) + ' ' + QByteArray::number(geo.lat, 'f', 7);
        }
        void line(const char *type, const Line &line, const QByteArray &attributes = {}, int flags = AF_ALL) {
            text += QByteArray("type=") + type + " flags=" + QByteArray::number(flags) + " " + attributes + "\n";
            for (const Place &place : line) text += geo(place) + '\n';
        }
        void point(const char *type, Place place, const QByteArray &attributes = {}) {
            /* first, because behind a line it would be a part of it */
            text.prepend(geo(place) + " type=" + type + " " + attributes + '\n');
        }
        /** The road goes to the east, the railway goes over it at a place */
        void crossing(double east, double north = 0) {
            line("rail", {{east, north - 300}, {east, north}, {east, north + 300}});
            point("poi_level_crossing", {east, north});
        }
    };
    MapCollection open(const Town &town) {
        const QString path = m_dir.filePath(QString("map%1.txt").arg(m_files++));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(town.text) != town.text.size()) return {};
        file.close();
        return MapCollection({MapFixture::open("textfile", path)});
    }

    /** Along the street of a position on a map without a route */
    AlertWay ahead(const MapCollection &maps, Place start, double reach = 3000) {
        const Point2i position = on_map(start);
        MapCursor cursor(maps.maps(MapUse::Any), {.area = CoordRect::at(position)});
        while (MapItem *item = cursor.next()) {
            if (!item->type().defaultFlags()) continue;
            OnlyWay::Street street{.item = item->ref(), .flags = item->number(attr_flags).value_or(0), .line = {}};
            street.limit = item->number(attr_maxspeed).value_or(-1);
            std::ranges::copy(item->coords(), std::back_inserter(street.line));
            if (street.line.front() != position) continue;
            return alert_way(maps, car(), street, reach);
        }
        return {};
    }
    std::vector<AlertPlace> placesOn(const Town &town, const AlertSettings &settings = everything()) {
        const MapCollection maps = open(town);
        return find_alert_places(ahead(maps, {0, 0}), maps, car(), settings);
    }

    /** Everything that takes part in a trip on a map, with invented time */
    struct Car {
        Router router;
        Tracking tracking{TrackingConfig{.useHistory = true}};
        AlertWatcher watcher;
        const VehicleProfile &profile;
        MapCollection maps;
        qint64 time = 1'700'000'000;
        bool isOnRoute = false;
        std::vector<Drive::Seen> seen;

        Car(const MapCollection &maps_, const VehicleProfile &profile_, const AlertSettings &settings = everything())
            : profile(profile_), maps(maps_) {
            tracking.setProfile(&profile);
            tracking.setRouter(&router);
            tracking.setMaps(maps);
            router.setProfile(&profile);
            router.setMaps(maps);
            watcher.setSettings(settings);
            watcher.setMaps(maps);
        }
        void goTo(Place start, Place end) {
            router.setPosition(on_map(start), projection_mg, false);
            router.setDestination({on_map(end), projection_mg, {}}, false);
        }
        std::optional<DriverAlert> at(Place place, double direction, double speed) {
            tracking.update(
                {.coord = to_geo(projection_mg, on_map(place)),
                 .speed = speed,
                 .direction = direction,
                 .valid = true,
                 .timestampSecs = ++time});
            router.setPositionFromTracking(tracking.current(), false);
            isOnRoute = is_on_route(&router, tracking);
            const RouteState state = router.state();
            const std::optional<DriverAlert> ret = watcher.update(
                tracking.current(), isOnRoute ? state.route : nullptr, state.progress, tracking.currentStreetCoords(),
                &profile, std::chrono::seconds(time));
            /* in the program it is ready at the next position, a second later */
            watcher.waitForDone();
            return ret;
        }
        void drive(const Line &line, double speed) {
            const PointList way = points(line);
            AlertWay path;
            path.add(way, type_street_2_land, AF_ALL, -1);
            for (double driven = 0; driven < path.length(); driven += speed / 3.6) {
                const GeoCoord geo = to_geo(projection_mg, path.at(driven));
                const GeoCoord base = to_geo(projection_mg, on_map({0, 0})),
                               unit = to_geo(projection_mg, on_map({1e4, 1e4}));
                const Place place{
                    (geo.lng - base.lng) / (unit.lng - base.lng) * 1e4,
                    (geo.lat - base.lat) / (unit.lat - base.lat) * 1e4};
                if (const auto alert = at(place, path.directionAt(driven + 0.1), speed))
                    seen.push_back({driven, *alert});
            }
        }
    };

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error));
        m_profiles = VehicleProfile::fromConfig(config);
        std::erase_if(m_profiles, [](const VehicleProfile &p) { return p.name != "car"; });
        QCOMPARE(m_profiles.size(), std::size_t(1));
    }

    /* the rules, without a map */

    void tellsAPlaceOnceAndInTime_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("distance");
        QTest::newRow("in a town") << 30. << 100.;
        QTest::newRow("on a road") << 60. << 200.;
        QTest::newRow("fast") << 108. << 360.;
    }
    void tellsAPlaceOnceAndInTime() {
        QFETCH(double, speed);
        QFETCH(double, distance);
        Drive drive(straight(3000, {place(AlertKind::LevelCrossing, 1500)}));
        drive.run(0, 3000, speed);
        QCOMPARE(drive.count(), 1);
        const double step = speed / 3.6, first = 1500 - drive.seen.front().driven,
                     last = 1500 - drive.seen.back().driven;
        QVERIFY2(first <= distance + 1 && first > distance - step - 1, qPrintable(QString::number(first)));
        /* it is over as soon as the vehicle is there */
        QVERIFY2(last > -0.1 && last <= step + 1, qPrintable(QString::number(last)));
        QVERIFY(std::abs(drive.seen.front().alert.distance - first) <= 1);
        QCOMPARE(drive.seen.front().alert.position, drive.alerts.way().places.front().position);
    }

    void tellsNothingWithoutAGoodPosition() {
        Drive drive(straight(3000, {place(AlertKind::LevelCrossing, 1500)}));
        QVERIFY(!drive.at(1450, 4));
        drive.position.confidence = 0.5;
        QVERIFY(!drive.at(1400));
        drive.position.confidence = 1;
        /* in the other direction, and beside the way */
        drive.position.direction = 270;
        QVERIFY(!drive.at(1400));
        drive.position.direction = 90;
        drive.position.point = on_map({1400, 12});
        QVERIFY(!drive.show(1400, 50));
        const std::optional<DriverAlert> alert = drive.at(1410);
        QVERIFY(alert && alert->distance == 90);
        /* one that has begun goes on */
        drive.position.confidence = 0.5;
        QCOMPARE(drive.at(1420).value_or(DriverAlert()).number, alert->number);
    }

    void tellsNothingTooLate() {
        /* the position was found just before the place */
        Drive drive(straight(3000, {place(AlertKind::LevelCrossing, 1500)}));
        QVERIFY(!drive.at(1480));
        QVERIFY(!drive.at(1490));
        QCOMPARE(drive.count(), 0);
        /* a bend has a length, but its alert ends where it begins */
        Drive bend(straight(3000, {place(AlertKind::SharpBend, 1500, 35)}));
        QVERIFY(!bend.at(1460, 90));
        QVERIFY(!bend.at(1495, 90));
        /* there is still enough of a school zone */
        AlertPlace zone = place(AlertKind::School, 1500);
        zone.length = 300;
        const PlaceClock clock("Europe/London", 2026010100, morning());
        if (!clock.isKnown()) QSKIP("There are no time zones");
        Drive school(straight(3000, {zone}));
        school.position.clock = &clock;
        QVERIFY(!school.at(1795, 30));
        QCOMPARE(school.at(1600, 30).value_or(DriverAlert{.distance = -1}).distance, 0);
    }

    void doesntRepeatAPlace() {
        const AlertWay way = straight(3000, {place(AlertKind::LevelCrossing, 1500)});
        Drive drive(way);
        const uint64_t number = drive.at(1400).value_or(DriverAlert()).number;
        QVERIFY(number);
        /* another route on the same street, where the crossing is a bit beside the last place */
        AlertWay other = straight(2000, {place(AlertKind::LevelCrossing, 1504)});
        other.route = 7;
        drive.alerts.setWay(other);
        QCOMPARE(drive.at(1410).value_or(DriverAlert()).number, number);
        /* the position jumps back and forth */
        QCOMPARE(drive.at(1390).value_or(DriverAlert()).number, number);
        QVERIFY(!drive.at(1530));
        QVERIFY(!drive.at(1420));
        QVERIFY(!drive.at(1450));
        QCOMPARE(drive.count(), 1);
    }

    void doesntRepeatAPlaceAfterAStop() {
        Drive drive(straight(3000, {place(AlertKind::LevelCrossing, 1500)}));
        drive.run(1300, 1450);
        QCOMPARE(drive.count(), 1);
        /* the barriers are closed for some minutes */
        for (int i = 0; i < 200; i++) QVERIFY(!drive.at(1450, 0));
        drive.seen.clear();
        drive.run(1450, 1600, 20);
        QCOMPARE(drive.count(), 0);
    }

    void tellsAPlaceAgainAfterAWhile() {
        Drive drive(straight(6000, {place(AlertKind::LevelCrossing, 1500)}));
        drive.run(1000, 5000);
        QCOMPARE(drive.count(), 1);
        drive.run(1000, 2000);
        QCOMPARE(drive.count(), 2);
    }

    void tellsTheMoreUrgentOne() {
        Drive drive(straight(3000, {place(AlertKind::LevelCrossing, 1500), place(AlertKind::SpeedCamera, 1600)}));
        drive.run(1000, 2000, 80);
        QCOMPARE(drive.count(), 2);
        bool isFirst = true;
        for (const Drive::Seen &seen : drive.seen) {
            isFirst = isFirst && seen.alert.kind == AlertKind::LevelCrossing;
            QCOMPARE(seen.alert.kind, isFirst ? AlertKind::LevelCrossing : AlertKind::SpeedCamera);
            QCOMPARE(isFirst, seen.driven < 1500);
        }
        /* at the same place the crossing is more important */
        Drive both(straight(3000, {place(AlertKind::SpeedCamera, 1495), place(AlertKind::LevelCrossing, 1500)}));
        QCOMPARE(both.at(1400).value_or(DriverAlert{.kind = AlertKind::School}).kind, AlertKind::LevelCrossing);
    }

    /** Another one comes first for a while. The sign of the first one comes back, but nobody has to say it again. */
    void saysEachPlaceOnce() {
        Drive drive(straight(3000, {place(AlertKind::SharpBend, 1000, 35), place(AlertKind::LevelCrossing, 1080)}));
        drive.run(700, 960, 60);
        QCOMPARE(drive.seen.back().alert.kind, AlertKind::SharpBend);
        drive.run(960, 1200, 32);
        QCOMPARE(drive.seen.front().alert.kind, AlertKind::LevelCrossing);
        QCOMPARE(drive.seen.back().alert.kind, AlertKind::LevelCrossing);
        QCOMPARE(drive.seen.back().alert.number, drive.seen.front().alert.number);
        QCOMPARE(drive.said, (std::vector{AlertKind::LevelCrossing, AlertKind::SharpBend}));
        /* later it is another trip */
        drive.run(1200, 2900);
        drive.run(700, 1200, 60);
        QCOMPARE(drive.said.size(), std::size_t(4));
    }

    /** It is only a sign, and in a zone it would be there for a long time */
    void aSchoolHidesNothing_data() {
        QTest::addColumn<double>("begin");
        QTest::addColumn<double>("length");
        QTest::newRow("point") << 1240. << 0.;
        QTest::newRow("zone") << 1000. << 700.;
    }
    void aSchoolHidesNothing() {
        QFETCH(double, begin);
        QFETCH(double, length);
        const PlaceClock clock("Europe/London", 2026010100, morning());
        if (!clock.isKnown()) QSKIP("There are no time zones");
        AlertPlace school = place(AlertKind::School, begin);
        school.length = length;
        Drive drive(straight(
            3000, {school, place(AlertKind::LevelCrossing, 1300), place(AlertKind::SharpBend, 1450, 20),
                   place(AlertKind::SpeedCamera, 1650)}));
        drive.position.clock = &clock;
        drive.run(800, 2000, 50);
        QCOMPARE(drive.said, (std::vector{AlertKind::LevelCrossing, AlertKind::SharpBend, AlertKind::SpeedCamera}));
        /* the whole time, like without the school */
        QVERIFY(std::ranges::none_of(drive.seen, [](const Drive::Seen &seen) {
            return seen.alert.kind == AlertKind::School && seen.driven > 1140 && seen.driven < 1300;
        }));
        QCOMPARE(drive.count(), length > 0 ? 4 : 3);
    }

    /** The way is looked for again now and then, and it begins at the vehicle */
    void oneSignForASchoolAfterANewWay() {
        const PlaceClock clock("Europe/London", 2026010100, morning());
        if (!clock.isKnown()) QSKIP("There are no time zones");
        /* two points of the same school, the first one is already behind the new way */
        Drive drive(straight(3000, {place(AlertKind::School, 500)}));
        drive.position.clock = &clock;
        drive.run(300, 550, 30);
        QCOMPARE(drive.count(), 1);
        drive.alerts.setWay(straight(3000, {place(AlertKind::School, 650), place(AlertKind::School, 1500)}));
        drive.run(550, 800, 30);
        QCOMPARE(drive.count(), 1);
        drive.run(800, 1600, 30);
        QCOMPARE(drive.count(), 2);
    }

    void oneSignForAZoneAfterANewWay() {
        const PlaceClock clock("Europe/London", 2026010100, morning());
        if (!clock.isKnown()) QSKIP("There are no time zones");
        AlertPlace zone = place(AlertKind::School, 1000);
        zone.length = 600;
        const auto rest = [&](double from) {
            AlertWay way;
            way.add(points({{from, 0}, {3000, 0}}), type_street_2_land, AF_ALL, -1);
            AlertPlace there = zone;
            there.distance = 0;
            there.length = 1600 - from;
            there.position = way.at(0);
            way.places = {there};
            return way;
        };
        const auto along = [](Drive &drive, double from, double to, double speed) {
            for (double x = from; x < to; x += 8) {
                drive.position.point = on_map({x, 0});
                drive.show(x, speed);
            }
        };
        Drive drive(straight(3000, {zone}));
        drive.position.clock = &clock;
        along(drive, 850, 1300, 30);
        drive.alerts.setWay(rest(1290));
        along(drive, 1300, 1700, 30);
        QCOMPARE(drive.count(), 1);
        /* the mark on the map stays where it was */
        QCOMPARE(drive.seen.back().alert.position, drive.seen.front().alert.position);
        QVERIFY(drive.seen.back().driven > 1580);

        /* and it doesn't come back after a stop */
        Drive other(straight(3000, {zone}));
        other.position.clock = &clock;
        along(other, 850, 1300, 30);
        other.show(1300, 0);
        const std::size_t before = other.seen.size();
        along(other, 1300, 1400, 30);
        other.alerts.setWay(rest(1390));
        along(other, 1400, 1700, 30);
        QCOMPARE(other.seen.size(), before);
    }

    /** Without a route the way was the one of an exit, but the vehicle turns out to be still on the main road */
    void tellsNothingOfTheStreetBesideIt() {
        const ItemRef exit{.type = type_ramp, .id_lo = 1}, road{.type = type_highway_land, .id_lo = 2},
            next{.type = type_street_4_land, .id_lo = 3};
        AlertWay way;
        way.add(points({{0, 0}, {1200, 0}}), type_ramp, AF_ALL, -1, exit);
        way.add(points({{1200, 0}, {3000, 0}}), type_street_4_land, AF_ALL, -1, next);
        AlertPlace bend = place(AlertKind::SharpBend, 1000, 35);
        bend.position = way.at(1000);
        way.places = {bend};
        Drive drive(way);
        drive.position.street = road;
        QVERIFY(!drive.at(800, 90));
        QVERIFY(!drive.alerts.isOnStreet());
        drive.position.street = next;
        QVERIFY(!drive.at(810, 90));
        drive.position.street = exit;
        const std::optional<DriverAlert> alert = drive.at(820, 90);
        QVERIFY(alert && drive.alerts.isOnStreet());
        /* one that has begun goes on until there is another way */
        drive.position.street = road;
        QCOMPARE(drive.at(830, 90).value_or(DriverAlert()).number, alert->number);
    }

    void tellsABendOnlyIfTheVehicleIsTooFast() {
        const AlertWay way = straight(3000, {place(AlertKind::SharpBend, 1500, 35)});
        Drive slowOne(way);
        slowOne.run(1000, 2000, 55);
        QCOMPARE(slowOne.count(), 0);
        Drive fast(way);
        fast.run(1000, 1400, 90);
        QCOMPARE(fast.count(), 1);
        /* as soon as the driver has understood it there is no sign any more, also if he goes faster again */
        QVERIFY(!fast.at(1400, 34));
        QVERIFY(!fast.at(1410, 90));
        /* braking gently is enough at the distance where it is told */
        QCOMPARE(braking_lead(40 / 3.6, 35 / 3.6), 0.);
        const double lead = braking_lead(90 / 3.6, 35 / 3.6);
        QVERIFY2(lead > 200 && lead < 300, qPrintable(QString::number(lead)));
    }

    void tellsOnlyTheFirstBendOfAWindingRoad() {
        Drive drive(straight(
            6000, {place(AlertKind::SharpBend, 1000, 40), place(AlertKind::SharpBend, 1700, 38),
                   place(AlertKind::SharpBend, 2400, 20), place(AlertKind::SharpBend, 4500, 40)}));
        drive.run(0, 6000, 90);
        std::vector<double> places;
        for (const Drive::Seen &seen : drive.seen) {
            const double at = seen.driven + seen.alert.distance;
            if (places.empty() || std::abs(places.back() - at) > 10) places.push_back(std::round(at / 100) * 100);
        }
        /* the third one is much tighter, and the last one is far away */
        QCOMPARE(places, (std::vector<double>{1000, 2400, 4500}));
    }

    void staysQuietIfAKindIsOff() {
        const AlertWay way = straight(
            6000, {place(AlertKind::LevelCrossing, 1000), place(AlertKind::SharpBend, 2000, 30),
                   place(AlertKind::SpeedCamera, 3000)});
        for (const AlertKind kind : {AlertKind::LevelCrossing, AlertKind::SharpBend, AlertKind::SpeedCamera}) {
            AlertSettings settings = everything();
            settings.set(kind, false);
            Drive drive(way, settings);
            drive.run(0, 5000, 90);
            QCOMPARE(drive.count(), 2);
            QVERIFY(std::ranges::none_of(drive.seen, [&](const Drive::Seen &s) { return s.alert.kind == kind; }));
        }
        QVERIFY(!AlertSettings().speedCameras);
    }

    /** The vehicle drives from a country where cameras are told into another one */
    void stopsCamerasAtTheBorder() {
        Drive drive(straight(6000, {place(AlertKind::SpeedCamera, 1000), place(AlertKind::SpeedCamera, 3000)}));
        drive.position.camerasAllowed = cameras_allowed(40);
        drive.run(500, 940);
        QCOMPARE(drive.count(), 1);
        /* also the one that has begun */
        drive.position.camerasAllowed = cameras_allowed(756);
        QVERIFY(!drive.at(950));
        drive.run(960, 3500);
        QCOMPARE(drive.count(), 1);
    }

    void knowsWhereCamerasAreAllowed() {
        QCOMPARE(camera_rule(826), CameraRule::Allowed);
        QCOMPARE(camera_rule(40), CameraRule::Allowed);
        for (const int forbidden : {276, 756, 438}) QCOMPARE(camera_rule(forbidden), CameraRule::Forbidden);
        QCOMPARE(camera_rule(250), CameraRule::DangerZones);
        QVERIFY(!cameras_allowed(250));
        for (const int unknown : {0, -1, 616, 380, 999999}) {
            QCOMPARE(camera_rule(unknown), CameraRule::Unknown);
            QVERIFY(!cameras_allowed(unknown));
        }
    }

    void tellsSchoolsWhenThereAreChildren_data() {
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("zone");
        QTest::addColumn<bool>("expected");
        QTest::newRow("morning") << "2026-11-24T08:30:00Z" << "Europe/London" << true;
        QTest::newRow("evening") << "2026-11-24T19:30:00Z" << "Europe/London" << false;
        QTest::newRow("sunday") << "2026-11-22T08:30:00Z" << "Europe/London" << false;
        QTest::newRow("summer time") << "2026-06-23T06:10:00Z" << "Europe/London" << true;
        QTest::newRow("winter time") << "2026-11-24T06:10:00Z" << "Europe/London" << false;
        QTest::newRow("unknown zone") << "2026-11-24T08:30:00Z" << "" << false;
    }
    void tellsSchoolsWhenThereAreChildren() {
        QFETCH(QString, time);
        QFETCH(QString, zone);
        QFETCH(bool, expected);
        const PlaceClock clock(zone, 2026010100, QDateTime::fromString(time, Qt::ISODate));
        if (!zone.isEmpty() && !clock.isKnown()) QSKIP("There are no time zones");
        Drive drive(straight(3000, {place(AlertKind::School, 1500)}));
        QVERIFY(!drive.at(1420, 30));
        drive.position.clock = &clock;
        QCOMPARE(drive.at(1420, 30).has_value(), expected);
    }

    void usesTheHoursOfASchoolZone() {
        AlertPlace zone = place(AlertKind::School, 1000);
        zone.length = 300;
        zone.hours = OpeningHours::parse(QStringLiteral("Mo-Fr 08:00-09:00,15:00-16:00"));
        if (!zone.hours.isKnown()) QSKIP("The format of the hours is another one");
        const PlaceClock early("Europe/London", 2026010100, morning());
        const PlaceClock noon("Europe/London", 2026010100, QDateTime::fromString("2026-11-24T12:00:00Z", Qt::ISODate));
        if (!noon.isKnown()) QSKIP("There are no time zones");
        Drive drive(straight(3000, {zone}));
        drive.position.clock = &noon;
        drive.run(800, 1500, 30);
        QCOMPARE(drive.count(), 0);
        Drive other(straight(3000, {zone}));
        other.position.clock = &early;
        other.run(800, 1500, 30);
        QCOMPARE(other.count(), 1);
        /* it stays until the end of the zone */
        QCOMPARE(other.seen.back().alert.distance, 0);
        QVERIFY(other.seen.back().driven > 1280 && other.seen.back().driven < 1300);
    }

    /* the bends */

    void findsSharpBends_data() {
        QTest::addColumn<double>("radius");
        QTest::addColumn<double>("degrees");
        QTest::addColumn<bool>("isLeft");
        QTest::addColumn<bool>("expected");
        QTest::newRow("hairpin to the left") << 15. << 170. << true << true;
        QTest::newRow("corner to the right") << 25. << 90. << false << true;
        QTest::newRow("wide bend") << 120. << 90. << false << false;
        QTest::newRow("slight bend") << 25. << 25. << true << false;
    }
    void findsSharpBends() {
        QFETCH(double, radius);
        QFETCH(double, degrees);
        QFETCH(bool, isLeft);
        QFETCH(bool, expected);
        double heading = 0;
        Line line{{0, 0}, {0, 400}};
        add_bend(line, radius, degrees, isLeft, heading);
        line.push_back(
            {line.back().east + 400 * std::sin(heading * std::numbers::pi / 180),
             line.back().north + 400 * std::cos(heading * std::numbers::pi / 180)});
        const std::vector<AlertPlace> bends = find_sharp_bends(way_of(line));
        QCOMPARE(bends.size(), std::size_t(expected));
        if (!expected) return;
        QCOMPARE(bends.front().isLeft, isLeft);
        QVERIFY2(std::abs(bends.front().distance - 400) < 10, qPrintable(QString::number(bends.front().distance)));
        /* 3 m/s² to the side */
        const double speed = std::sqrt(3 * radius) * 3.6;
        QVERIFY2(
            std::abs(bends.front().speed - speed) < 0.15 * speed, qPrintable(QString::number(bends.front().speed)));
    }

    void ignoresWhatIsNoBend() {
        /* a single point, a street that turns off at a junction, a chicane and a roundabout */
        QVERIFY(find_sharp_bends(way_of({{0, 0}, {0, 300}, {300, 300}})).empty());
        double heading = 0;
        Line line{{0, 0}, {0, 300}};
        add_bend(line, 12, 90, false, heading);
        line.push_back({line.back().east + 300, line.back().north});
        AlertWay way = way_of(line);
        QCOMPARE(find_sharp_bends(way).size(), std::size_t(1));
        way.turns = {305};
        QVERIFY(find_sharp_bends(way).empty());
        QVERIFY(find_sharp_bends(way_of(line, AF_ALL | AF_ROUNDABOUT)).empty());
        /* around a tree and straight on */
        heading = 0;
        Line tree{{0, 0}, {0, 300}};
        add_bend(tree, 6, 45, false, heading);
        add_bend(tree, 6, 45, true, heading);
        tree.push_back({tree.back().east, 700});
        const std::vector<AlertPlace> kinks = find_sharp_bends(way_of(tree));
        QVERIFY(kinks.empty());
    }

    /* what is on the way, with a map */

    void findsCrossingsOnTheStreet() {
        Town town;
        town.line("street_2_land", {{0, 0}, {500, 0}, {2000, 0}});
        town.crossing(500);
        /* the other track of the same railway */
        town.line("rail", {{512, -300}, {512, 0}, {512, 300}});
        town.point("poi_level_crossing", {512, 0});
        /* of the parallel road */
        town.line("street_1_land", {{0, 25}, {2000, 25}});
        town.line("rail", {{900, 25}, {900, 300}});
        town.point("poi_level_crossing", {900, 25});
        /* below a bridge there is a railway, but no crossing */
        town.line("rail", {{1200, -300}, {1200, 300}});
        /* one that isn't used any more, and a tram */
        town.line("rail_disused", {{1400, -300}, {1400, 0}, {1400, 300}});
        town.point("poi_level_crossing", {1400, 0});
        town.line("rail_tram", {{1600, -300}, {1600, 0}, {1600, 300}});
        town.point("poi_level_crossing", {1600, 0});
        const std::vector<AlertPlace> places = placesOn(town);
        QCOMPARE(places.size(), std::size_t(1));
        QCOMPARE(places.front().kind, AlertKind::LevelCrossing);
        QVERIFY(std::abs(places.front().distance - 500) < 2);
        AlertSettings settings;
        settings.levelCrossings = false;
        QVERIFY(placesOn(town, settings).empty());
    }

    /** From above it looks like a crossing on the street, but it is the one of the road below the bridge */
    void ignoresTheCrossingBelowABridge() {
        const Line bridge{{0, 0}, {2000, 0}}, below{{480, -200}, {500, 0}, {520, 200}},
            rail{{300, -200}, {500, 0}, {700, 200}};
        Town town;
        town.line("street_4_land", bridge);
        town.line("street_1_city", below);
        town.line("rail", rail);
        town.point("poi_level_crossing", {500, 0});
        QVERIFY(placesOn(town).empty());
        /* and the other way round the road through it has one */
        const MapCollection maps = open(town);
        AlertWay way;
        way.add(points(below), type_street_1_city, AF_ALL, -1);
        QCOMPARE(find_alert_places(way, maps, car(), AlertSettings()).size(), std::size_t(1));

        /* the line of a route can be simplified, then the drawn street still has the point */
        Town simple;
        simple.line("street_4_land", {{0, 0}, {500, 0}, {2000, 0}});
        simple.line("footway", {{500, 0}, {500, 200}});
        simple.line("rail", rail);
        simple.point("poi_level_crossing", {500, 0});
        const MapCollection drawn = open(simple);
        way = {};
        way.add(points(bridge), type_street_4_land, AF_ALL, -1);
        QCOMPARE(find_alert_places(way, drawn, car(), AlertSettings()).size(), std::size_t(1));
        /* never in a tunnel or on a motorway */
        way.streets.front().flags |= AF_UNDERGROUND;
        QVERIFY(find_alert_places(way, drawn, car(), AlertSettings()).empty());
        way.streets.front() = {.type = type_highway_land, .flags = AF_ALL, .begin = 0, .end = way.length()};
        QVERIFY(find_alert_places(way, drawn, car(), AlertSettings()).empty());
    }

    void knowsTramsFromLightRails_data() {
        QTest::addColumn<double>("beside"); /**< How far the track is from the street into which it goes */
        QTest::addColumn<bool>("hasSignals");
        QTest::addColumn<bool>("expected");
        QTest::newRow("own track") << 20. << false << true;
        QTest::newRow("in a street") << 2. << false << false;
        QTest::newRow("traffic signals") << 20. << true << false;
    }
    void knowsTramsFromLightRails() {
        QFETCH(double, beside);
        QFETCH(bool, hasSignals);
        QFETCH(bool, expected);
        Town town;
        town.line("street_2_city", {{0, 0}, {500, 0}, {2000, 0}});
        town.line("street_1_city", {{500 + beside, 5}, {500 + beside, 300}});
        town.line("rail_light", {{500, -300}, {500, 0}, {500, 300}});
        town.point("poi_level_crossing", {500, 0});
        if (hasSignals) town.point("traffic_signals", {490, 0});
        QCOMPARE(placesOn(town).size(), std::size_t(expected));
    }

    /** Newer maps say it, then nobody has to find it out */
    void knowsWhatTheMapSaysAboutRailways_data() {
        QTest::addColumn<QByteArray>("type");
        QTest::addColumn<QByteArray>("attributes");
        QTest::addColumn<bool>("expected");
        QTest::newRow("tram") << QByteArray("rail_light") << QByteArray("rail_tram=1") << false;
        QTest::newRow("light rail") << QByteArray("rail_light") << QByteArray() << true;
        QTest::newRow("yard") << QByteArray("rail") << QByteArray("rail_service=yard") << false;
        QTest::newRow("siding") << QByteArray("rail") << QByteArray("rail_service=siding") << false;
        QTest::newRow("main line") << QByteArray("rail") << QByteArray() << true;
    }
    void knowsWhatTheMapSaysAboutRailways() {
        QFETCH(QByteArray, type);
        QFETCH(QByteArray, attributes);
        QFETCH(bool, expected);
        Town town;
        town.line("street_2_city", {{0, 0}, {500, 0}, {2000, 0}});
        town.line(type, {{500, -300}, {500, 0}, {500, 300}}, attributes);
        town.point("poi_level_crossing", {500, 0});
        QCOMPARE(placesOn(town).size(), std::size_t(expected));
        /* the main line beside it has a crossing of its own */
        town.line("rail", {{505, -300}, {505, 0}, {505, 300}});
        town.point("poi_level_crossing", {505, 0});
        QCOMPARE(placesOn(town).size(), std::size_t(1));
    }

    void tellsCloseCrossingsOnce() {
        Drive drive(straight(
            3000, {place(AlertKind::LevelCrossing, 1000), place(AlertKind::LevelCrossing, 1120),
                   place(AlertKind::LevelCrossing, 1500)}));
        drive.run(500, 1600);
        QCOMPARE(drive.count(), 2);
        /* but one without barriers is worth another one */
        AlertPlace open = place(AlertKind::LevelCrossing, 1120);
        open.isOpen = true;
        Drive other(straight(3000, {place(AlertKind::LevelCrossing, 1000), open}));
        other.run(500, 1600);
        QCOMPARE(other.count(), 2);
    }

    void joinsThePartsOfAZone() {
        const QByteArray hazard = "maxspeed=32 street_hazard=school_zone";
        Town town;
        town.line("street_2_city", {{0, 0}, {500, 0}});
        town.line("street_2_city", {{500, 0}, {700, 0}}, hazard);
        town.line("street_2_city", {{700, 0}, {900, 0}}, hazard);
        town.line("street_2_city", {{900, 0}, {2000, 0}});
        const std::vector<AlertPlace> places = placesOn(town);
        QCOMPARE(places.size(), std::size_t(1));
        QVERIFY(std::abs(places.front().distance - 500) <= 10);
        QVERIFY(std::abs(places.front().length - 400) <= 20);
    }

    void findsCamerasOfTheStreetAndTheDirection() {
        Town town;
        town.line("street_4_land", {{0, 0}, {3000, 0}}, {}, AF_ALL | AF_ONEWAY);
        /* the other carriageway */
        town.line("street_4_land", {{3000, 20}, {0, 20}}, {}, AF_ALL | AF_ONEWAY);
        town.point("tec_common", {500, -4}, "maxspeed=80");
        town.point("tec_common", {800, 18});
        town.point("tec_common", {1100, -4}, "direction=90");
        town.point("tec_common", {1400, -4}, "direction=270");
        town.point("tec_common", {1700, -40});
        town.point("tec_common", {2000, -4}, "camera_enforcement=traffic_signals");
        const std::vector<AlertPlace> places = placesOn(town);
        QCOMPARE(places.size(), std::size_t(2));
        QVERIFY(std::abs(places[0].distance - 500) < 2 && std::abs(places[1].distance - 1100) < 2);
        QCOMPARE(places[0].speed, 80.);
        QCOMPARE(places[1].speed, 0.);
        QVERIFY(placesOn(town, AlertSettings()).empty());
    }

    void findsSchoolsAtSlowStreets() {
        Town town;
        town.line("street_2_city", {{0, 0}, {1000, 0}}, "maxspeed=32");
        town.line("street_2_city", {{1000, 0}, {2000, 0}}, "maxspeed=48");
        town.line("street_2_land", {{2000, 0}, {2900, 0}});
        town.point("poi_school", {500, 30});
        town.point("poi_school", {550, 30});
        town.point("poi_school", {800, 90});
        town.point("poi_school", {1500, 30});
        town.point("poi_school", {2500, 30});
        const std::vector<AlertPlace> places = placesOn(town);
        QCOMPARE(places.size(), std::size_t(1));
        QVERIFY(std::abs(places.front().distance - 500) < 2);
    }

    void endsBeforeAJunction_data() {
        QTest::addColumn<QString>("side");
        QTest::addColumn<int>("flags");
        QTest::addColumn<bool>("goesOn");
        QTest::newRow("no junction") << "" << 0 << true;
        QTest::newRow("another street") << "street_1_city" << int(AF_ALL) << false;
        QTest::newRow("a driveway") << "street_service" << int(AF_ALL) << true;
        QTest::newRow("a track") << "track_ground" << int(AF_ALL) << true;
        QTest::newRow("only for bicycles") << "street_1_city" << int(AF_BIKE) << true;
        QTest::newRow("comes from there") << "street_1_city" << int(AF_ALL | AF_ONEWAYREV) << true;
    }
    void endsBeforeAJunction() {
        QFETCH(QString, side);
        QFETCH(int, flags);
        QFETCH(bool, goesOn);
        Town town;
        town.line("street_2_land", {{0, 0}, {1000, 0}}, "street_name=\"High Street\"");
        town.line("street_2_land", {{1000, 0}, {4000, 0}}, "street_name=\"High Street\"");
        if (!side.isEmpty()) town.line(side.toLatin1().constData(), {{1000, 0}, {1000, 500}}, {}, flags);
        town.crossing(1500);
        const MapCollection maps = open(town);
        const AlertWay way = ahead(maps, {0, 0});
        QVERIFY2(std::abs(way.length() - (goesOn ? 4000 : 1000)) < 3, qPrintable(QString::number(way.length())));
        QCOMPARE(find_alert_places(way, maps, car(), AlertSettings()).size(), std::size_t(goesOn));
        QCOMPARE(way.goesOn, goesOn);
    }

    /* all of it together */

    void tellsACrossingOnTheStreetWithoutARoute() {
        Town town;
        town.line("street_2_land", {{0, 0}, {2000, 0}, {6000, 0}});
        town.crossing(2000);
        town.crossing(5000);
        Car car(open(town), this->car());
        car.drive({{20, 0}, {5900, 0}}, 72);
        std::vector<int> places;
        for (const Drive::Seen &seen : car.seen) {
            const int at = static_cast<int>(std::lround((20 + seen.driven + seen.alert.distance) / 100) * 100);
            if (places.empty() || places.back() != at) places.push_back(at);
        }
        QCOMPARE(places, (std::vector<int>{2000, 5000}));
        /* and once more on the way back */
        car.seen.clear();
        car.time += 600;
        car.drive({{5900, 0}, {4000, 0}}, 72);
        QVERIFY(!car.seen.empty());
        QCOMPARE(car.seen.front().alert.kind, AlertKind::LevelCrossing);
    }

    /** The route turns off before the first crossing, and after a new route it goes over it */
    void followsTheRoute() {
#ifndef USE_ROUTING
        QSKIP("There are no routes");
#endif
        Town town;
        town.line("street_2_land", {{0, 0}, {1000, 0}});
        town.line("street_2_land", {{1000, 0}, {3000, 0}});
        town.line("street_2_land", {{1000, 0}, {1000, -3000}});
        town.crossing(1300);
        town.line("rail", {{700, -400}, {1000, -400}, {1300, -400}});
        town.point("poi_level_crossing", {1000, -400});
        const MapCollection maps = open(town);

        Car car(maps, this->car());
        car.goTo({20, 0}, {1000, -2500});
        car.drive({{20, 0}, {1000, 0}, {1000, -1000}}, 50);
        QVERIFY(car.isOnRoute);
        QVERIFY(!car.seen.empty());
        for (const Drive::Seen &seen : car.seen) QCOMPARE(seen.alert.position, on_map({1000, -400}));

        Car other(maps, this->car());
        other.goTo({20, 0}, {1000, -2500});
        other.drive({{20, 0}, {900, 0}}, 50);
        other.seen.clear();
        other.goTo({900, 0}, {2900, 0});
        other.drive({{900, 0}, {1400, 0}}, 50);
        QVERIFY(!other.seen.empty());
        for (const Drive::Seen &seen : other.seen) QCOMPARE(seen.alert.position, on_map({1300, 0}));
    }

    /** What every position costs while there is a lot on the way */
    void isFast() {
        AlertWay way;
        PointList line;
        for (int i = 0; i < 1500; i++) line.push_back(on_map({2. * i, 10 * std::sin(i / 40.)}));
        way.add(line, type_street_2_land, AF_ALL, -1);
        for (int i = 0; i < 40; i++) {
            AlertPlace p = place(static_cast<AlertKind>(i % 3), 70. * i + 50, 20);
            p.position = way.at(p.distance);
            way.places.push_back(p);
        }
        Drive drive(way);
        drive.seen.reserve(10000);
        std::vector<double> times;
        const bool isCounting = Allocations::start();
        for (double driven = 0; driven < way.length() - 20; driven += 5) {
            drive.position.point = way.at(driven);
            drive.position.direction = way.directionAt(driven);
            QElapsedTimer timer;
            timer.start();
            drive.show(driven, 80);
            times.push_back(static_cast<double>(timer.nsecsElapsed()) / 1e6);
        }
        const Allocations::Count count = isCounting ? Allocations::stop() : Allocations::Count();
        std::ranges::sort(times);
        qInfo() << "Median" << times[times.size() / 2] << "ms, longest" << times.back() << "ms," << count.calls
                << "allocations for" << times.size() << "positions";
        QVERIFY(drive.count() > 5);
        QVERIFY2(times[times.size() / 2] < 0.2 * slower, qPrintable(QString::number(times[times.size() / 2])));
        /* only the lists of this test and of what was told grow */
        QVERIFY2(count.calls < 100, qPrintable(QString::number(count.calls)));
    }
};

QTEST_GUILESS_MAIN(TestDriverAlerts)

#include "testDriverAlerts.moc"
