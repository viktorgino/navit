#include <QFile>
#include <QHash>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include "benchmark/allocations.h"
#include "config_loader.h"
#include "core/coordinates.h"
#include "core/driver_alerts.h"
#include "core/navigation.h"
#include "core/route_details.h"
#include "core/route_graph.h"
#include "core/router.h"
#include "core/translations.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "road_map.h"
#include "simulated_drive.h"

#include "core/item_type.h"
#include "core/street_flags.h"

namespace {

Point2i makePoint(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

/** What a roundabout with some roads looks like, the first road is the one where the route comes from */
struct Roundabout {
    QList<int> roads;             /**< Their directions from the center, 0 is north and 90 is east */
    double radius = 20;           /**< In meters */
    double splitAngle = 0;        /**< Half of the angle between the two carriageways of a road at the roundabout */
    bool round = true;            /**< Otherwise the way from one road to the next one is a straight line */
    bool leftHandTraffic = true;  /**< Otherwise it is the mirror image, also the directions of the roads */
    std::optional<int> turn = {}; /**< The roads bend into this direction 20 m behind the roundabout */
    bool gap = false;             /**< The street with the last exit doesn't lead on to the entry */
    double join = 2;              /**< Where the two carriageways meet, in radii from the center */
    QHash<int, int> bends = {};   /**< Roads that bend half a radius behind the roundabout, and into which direction */

    /** A place in polar coordinates */
    QByteArray place(double angle, double distance) const {
        const double a = angle * std::numbers::pi / 180, meter = 1 / 111320.;
        const double x = std::sin(a) * distance * (leftHandTraffic ? 1 : -1), y = std::cos(a) * distance;
        const double lat = 48.1 + y * meter, lng = 11.5 + x * meter / std::cos(48.1 * std::numbers::pi / 180);
        return QByteArray::number(lng, 'f', 7) + ' ' + QByteArray::number(lat, 'f', 7) + '\n';
    }

    Point2i point(double angle, double distance) const {
        const QList<QByteArray> lngLat = place(angle, distance).trimmed().split(' ');
        return makePoint(lngLat[1].toDouble(), lngLat[0].toDouble());
    }

    /** For the textfile driver */
    QByteArray map() const {
        const auto street = [](int flags, const QByteArray &name) {
            return "type=street_3_city flags=" + QByteArray::number(AF_ALL | flags) + " street_name=\"" + name + "\"\n";
        };
        QByteArray ret;
        std::vector<double> nodes;
        for (const int road : roads) {
            const QByteArray name = "Road " + QByteArray::number(road);
            const double behind = join * radius;
            nodes.push_back(road - splitAngle);
            if (splitAngle > 0) {
                nodes.push_back(road + splitAngle);
                ret += street(AF_ONEWAY, name) + place(road - splitAngle, radius) + place(road, behind);
                ret += street(AF_ONEWAY, name) + place(road, behind) + place(road + splitAngle, radius);
                ret += street(0, name) + place(road, behind) + place(road, behind + 300);
            }
            else if (turn) {
                ret += street(0, name) + place(road, radius) + place(road, radius + 20);
                ret += street(0, name) + place(road, radius + 20) + place(*turn, 300);
            }
            else if (bends.contains(road)) {
                ret += street(0, name) + place(road, radius) + place(road, 1.5 * radius) + place(bends[road], 300);
            }
            else {
                ret += street(0, name) + place(road, radius) + place(road, radius + 300);
            }
        }
        std::ranges::sort(nodes);
        for (std::size_t i = 0; i < nodes.size(); i++) {
            const double from = nodes[i], to = i + 1 < nodes.size() ? nodes[i + 1] : nodes[0] + 360;
            if (gap && to == roads[0]) continue;
            ret += street(AF_ONEWAY | AF_ROUNDABOUT, {}) + place(from, radius);
            for (double angle = from + 10; round && angle < to - 5; angle += 10) ret += place(angle, radius);
            ret += place(to, radius);
        }
        return ret;
    }
};

/** The next roundabout, there may be a turn before it where the carriageways split */
std::optional<Maneuver> nextRoundabout(const Navigation &nav) {
    for (const Maneuver &maneuver : nav.maneuvers()) {
        if (maneuver.action == ManeuverAction::RoundaboutExit) return maneuver;
    }
    return std::nullopt;
}

}  // namespace

class TestNavigation : public QObject {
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

    /** All points of the road, but not of the streets beside it */
    static PointList roadOf(const std::shared_ptr<const RoadMap> &map) {
        PointList ret;
        MapCursor cursor({Map(map, {})});
        while (MapItem *item = cursor.next()) {
            if (item->text(attr_street_name) == "Side street") continue;
            for (const Point2i &p : item->coords()) {
                if (ret.empty() || ret.back() != p) ret.push_back(p);
            }
        }
        return ret;
    }

    /** A street, the positions are in meters: x to the east, y to the north */
    struct Way {
        QByteArray type, name;
        std::vector<std::pair<double, double>> points;
        int flags = 0;
        QByteArray attributes = {}; /**< More of them, as in the file */
    };

    static QByteArray textOf(const std::vector<Way> &ways) {
        QByteArray text;
        for (const Way &way : ways) {
            text += "type=" + way.type + " flags=" + QByteArray::number(AF_ALL | way.flags);
            if (!way.name.isEmpty()) text += " street_name=\"" + way.name + '"';
            if (!way.attributes.isEmpty()) text += ' ' + way.attributes;
            text += '\n';
            for (const auto &[x, y] : way.points) {
                const GeoCoord place = geo(x, y);
                text += QByteArray::number(place.lng, 'f', 7) + ' ' + QByteArray::number(place.lat, 'f', 7) + '\n';
            }
        }
        return text;
    }
    SyntheticMap openStreets(const QString &filename, const std::vector<Way> &ways) {
        return openTextMap(filename, textOf(ways));
    }
    static GeoCoord geo(double x, double y) {
        const double degree = 111195;
        return {.lat = 48 + y / degree, .lng = 11 + x / degree / std::cos(48 * std::numbers::pi / 180)};
    }
    static Point2i at(double x, double y) { return *from_geo(projection_mg, geo(x, y)); }

    /** A long street to the north and a turn to the right at its end */
    std::vector<Way> longRoad(const QByteArray &type, double length = 3000) {
        return {
            {type, "Long Road", {{0, 0}, {0, length}}},
            {type, "Turn Street", {{0, length}, {500, length}}},
            {type, "Straight On", {{0, length}, {0, length + 500}}}};
    }

    static QStringList texts(const SimulatedDrive &drive) {
        QStringList ret;
        for (const SimulatedDrive::Prompt &prompt : drive.prompts) ret << prompt.text;
        return ret;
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
        QVERIFY(profile("bike") != nullptr);
    }

    /** Maneuver sequence on search_test.bin (Ringallee -> Hauptstraße -> Hafenweg + reverse + pedestrian) */
    void maneuverSequenceOnSearchTest() {
        const Map map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(map);
        const MapCollection mapset({map});

        Router router;
        router.setMaps(mapset);
        router.setProjection(projection_mg);
        router.setProfile(profile("car"));

        Navigation nav;
        nav.setRouter(&router);

        QSignalSpy maneuversSpy(&nav, &Navigation::maneuversChanged);
        QSignalSpy nextSpy(&nav, &Navigation::nextManeuverChanged);
        QSignalSpy announceSpy(&nav, &Navigation::announceRequested);

        router.setPosition(makePoint(48.0970, 11.4993), projection_mg, false);
        router.setDestination({makePoint(48.1030, 11.5031), projection_mg, {}}, false);

        QCOMPARE(nav.status(), NavigationStatus::Routing);
        QVERIFY(maneuversSpy.count() >= 1);
        QVERIFY(nextSpy.count() >= 1);
        QVERIFY(announceSpy.count() >= 1);

        const QList<Maneuver> list = nav.maneuvers();
        QVERIFY2(list.size() >= 2, QByteArray::number(list.size()));

        // Verify left turn onto Hafenweg and final arrival
        bool foundHafenwegLeft = false;
        for (const Maneuver &m : list) {
            if (m.streetName == QStringLiteral("Hafenweg") && m.action == ManeuverAction::Left) {
                foundHafenwegLeft = true;
                QCOMPARE(m.iconId, QStringLiteral("nav_left_2"));
                QVERIFY(m.distance > 400 && m.distance < 700);
                QVERIFY(m.longText.contains(QStringLiteral("Hafenweg")));
            }
        }
        QVERIFY(foundHafenwegLeft);
        QCOMPARE(list.last().action, ManeuverAction::Arrive);
        QCOMPARE(list.last().iconId, QStringLiteral("nav_destination"));
        QVERIFY(list.last().distance > 800);
    }

    /** Roundabout merging and exit counting (1st, 2nd, and 3rd exit on a 4-arm roundabout) */
    void roundaboutExitNumbers() {
        // 4-node counter-clockwise (right-hand traffic) roundabout centered around (48.105, 11.505):
        //   South(11.505, 48.104) -> East(11.506, 48.105) -> North(11.505, 48.106) -> West(11.504, 48.105) -> South
        // 4 arms:
        //   Entry from South:  (11.505, 48.101) -> (11.505, 48.104)
        //   Exit 1 East:       (11.506, 48.105) -> (11.509, 48.105)  ("East Road")
        //   Exit 2 North:      (11.505, 48.106) -> (11.505, 48.109)  ("North Road")
        //   Exit 3 West:       (11.504, 48.105) -> (11.501, 48.105)  ("West Road")
        const QByteArray rbFlags = QByteArray::number(AF_ALL | AF_ONEWAY | AF_ROUNDABOUT);
        const QByteArray mapContent =
            "type=street_3_city street_name=\"South Approach\"\n11.5050 48.1010\n11.5050 48.1040\n"
            "type=street_3_city street_name=\"East Road\"\n11.5060 48.1050\n11.5090 48.1050\n"
            "type=street_3_city street_name=\"North Road\"\n11.5050 48.1060\n11.5050 48.1090\n"
            "type=street_3_city street_name=\"West Road\"\n11.5040 48.1050\n11.5010 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5050 48.1040\n11.5060 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5060 48.1050\n11.5050 48.1060\n"
            "type=street_3_city flags=" +
            rbFlags +
            "\n11.5050 48.1060\n11.5040 48.1050\n"
            "type=street_3_city flags=" +
            rbFlags + "\n11.5040 48.1050\n11.5050 48.1040\n";

        const SyntheticMap m = openTextMap("roundabout.txt", mapContent);
        QVERIFY(m.map);

        const auto checkExit = [&](double dstLat, double dstLng, int expectedExit, const QString &expectedStreet) {
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            nav.setRouter(&router);

            router.setPosition(makePoint(48.1015, 11.5050), projection_mg, false);
            router.setDestination({makePoint(dstLat, dstLng), projection_mg, {}}, false);

            const QList<Maneuver> list = nav.maneuvers();
            QCOMPARE(list.size(), 2);  // Collapsed into 1 RoundaboutExit + 1 Arrive
            QCOMPARE(list[0].action, ManeuverAction::RoundaboutExit);
            QCOMPARE(list[0].exitNumber, expectedExit);
            QCOMPARE(list[0].streetName, expectedStreet);
            /* right, straight on and left: the icon is for the direction, not for the number */
            QCOMPARE(list[0].iconId, QString("nav_roundabout_r%1").arg(2 * expectedExit));
            QCOMPARE(list[1].action, ManeuverAction::Arrive);
        };

        checkExit(48.1050, 11.5085, 1, QStringLiteral("East Road"));
        checkExit(48.1085, 11.5050, 2, QStringLiteral("North Road"));
        checkExit(48.1050, 11.5015, 3, QStringLiteral("West Road"));
    }

    void roundaboutIconShowsTheDirection_data() {
        QTest::addColumn<Roundabout>("roundabout");
        const QList<int> eight{180, 195, 225, 270, 315, 0, 45, 90, 135, 165};
        for (const bool left : {true, false}) {
            const auto add = [&](const char *name, Roundabout roundabout) {
                roundabout.leftHandTraffic = left;
                QTest::addRow("%s, %s", name, left ? "left-hand traffic" : "right-hand traffic") << roundabout;
            };
            add("round", {.roads = eight});
            add("large", {.roads = eight, .radius = 80, .splitAngle = 5});
            add("carriageways in a Y", {.roads = eight, .radius = 40, .splitAngle = 6});
            add("carriageways in a very short Y",
                {.roads = {180, 270, 0, 90}, .radius = 30, .splitAngle = 30, .join = 1.2});
            add("straight between the roads", {.roads = eight, .radius = 40, .splitAngle = 6, .round = false});
            add("tiny", {.roads = {180, 270, 0, 90}, .radius = 6});
            add("tiny square", {.roads = {180, 270, 0, 90}, .radius = 6, .round = false});
            add("turn behind it", {.roads = {180, 270, 0, 90}, .radius = 10, .turn = 225});
            add("not closed", {.roads = {180, 270, 0, 90}, .round = false, .gap = true});
        }
    }

    /** The icon shows where the road goes, while the number of the exit depends on how many roads there are */
    void roundaboutIconShowsTheDirection() {
        QFETCH(Roundabout, roundabout);
        const SyntheticMap m = openTextMap("direction.txt", roundabout.map());
        QVERIFY(m.map);
        const auto at = [&](int road, double distance) { return roundabout.point(road, distance); };
        for (int exit = 1; exit < roundabout.roads.size(); exit++) {
            const int road = roundabout.roads[exit];
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            nav.setRouter(&router);
            const double distance = roundabout.turn ? roundabout.radius + 18 : 2 * roundabout.radius + 150;
            router.setPosition(at(roundabout.roads[0], distance), projection_mg, false);
            /* behind the turn, if there is one */
            const Point2i end = roundabout.turn ? at(road, roundabout.radius + 20) : at(road, distance);
            const Point2i far = roundabout.turn ? at(*roundabout.turn, 300) : end;
            router.setDestination({{(end.x + far.x) / 2, (end.y + far.y) / 2}, projection_mg, {}}, false);

            const std::optional<Maneuver> next = nextRoundabout(nav);
            QVERIFY(next);
            QCOMPARE(next->exitNumber, exit);
            QCOMPARE(next->roundaboutLeft, roundabout.leftHandTraffic);
            /* the place where the carriageways meet isn't a turn */
            if (!roundabout.turn) QCOMPARE(nav.maneuvers().size(), 2);
            /* 1 is sharply back at the first exit, 4 straight on, 8 back at the last one */
            const int turn = road > 180 ? road - 360 : road, icon = std::clamp(qRound(turn / 45.) + 4, 1, 8);
            QCOMPARE(
                next->iconId, QString("nav_roundabout_%1%2").arg(roundabout.leftHandTraffic ? 'l' : 'r').arg(icon));
            QVERIFY2(
                std::abs(next->roundaboutTurn - (roundabout.leftHandTraffic ? turn : -turn)) <= 10,
                qPrintable(QString("%1 for %2").arg(next->roundaboutTurn).arg(road)));

            /* the bends of the way itself say it, too */
            RouteResult route = *router.result();
            route.roundabouts.clear();
            for (const RouteManeuver &maneuver : find_maneuvers(route)) {
                if (maneuver.action == ManeuverAction::RoundaboutExit)
                    QCOMPARE(maneuver.roundaboutLeft, roundabout.leftHandTraffic);
            }
        }
    }

    void roundaboutIconFollowsTheWayAround_data() {
        QTest::addColumn<Roundabout>("roundabout");
        QTest::addColumn<QList<int>>("icons");
        for (const bool left : {true, false}) {
            const auto add = [&](const char *name, Roundabout roundabout, const QList<int> &icons) {
                roundabout.leftHandTraffic = left;
                QTest::addRow("%s, %s", name, left ? "left-hand traffic" : "right-hand traffic") << roundabout << icons;
            };
            /* the last road bends to the side of the first one: 220 degrees to the right, not 140 to the left */
            add("way back", {.roads = {180, 270, 0, 90, 150}, .radius = 40, .bends = {{150, 220}}}, {2, 4, 6, 8});
            add("bend before it", {.roads = {180, 270, 0, 90, 130}, .radius = 40, .bends = {{180, 90}}}, {4, 6, 8, 8});
            /* both roads have the same direction in the end, but the route only touches the roundabout */
            add("slanting roads", {.roads = {180, 195, 0, 90}, .bends = {{180, 135}, {195, 315}}}, {3, 5, 7});
        }
    }

    /** The roads near a roundabout bend, but the arrow doesn't jump to its other side */
    void roundaboutIconFollowsTheWayAround() {
        QFETCH(Roundabout, roundabout);
        QFETCH(QList<int>, icons);
        const SyntheticMap m = openTextMap("around.txt", roundabout.map());
        QVERIFY(m.map);
        const auto onRoad = [&](int road) {
            const Point2i bend = roundabout.point(road, 1.5 * roundabout.radius);
            const Point2i end = roundabout.point(roundabout.bends.value(road, road), 300);
            return Point2i{(bend.x + end.x) / 2, (bend.y + end.y) / 2};
        };
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);
        router.setPosition(onRoad(roundabout.roads[0]), projection_mg, false);
        for (int exit = 1; exit < roundabout.roads.size(); exit++) {
            router.setDestination({onRoad(roundabout.roads[exit]), projection_mg, {}}, false);
            const std::optional<Maneuver> next = nextRoundabout(nav);
            QVERIFY(next);
            QCOMPARE(next->exitNumber, exit);
            QCOMPARE(
                next->iconId,
                QString("nav_roundabout_%1%2").arg(roundabout.leftHandTraffic ? 'l' : 'r').arg(icons[exit - 1]));
            QVERIFY(std::abs(next->roundaboutTurn) <= 180);
        }
    }

    /** The way inside has no bend yet, and the entry is smooth. Only the rest of the roundabout tells the side. */
    void roundaboutSideIfTheRouteEndsInside() {
        for (const bool left : {true, false}) {
            const Roundabout roundabout{.roads = {180, 0}, .splitAngle = 50, .leftHandTraffic = left, .join = 1.5};
            const SyntheticMap m = openTextMap(left ? "inside-left.txt" : "inside-right.txt", roundabout.map());
            QVERIFY(m.map);
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            nav.setRouter(&router);
            router.setPosition(roundabout.point(180, 150), projection_mg, false);
            for (const int end : {238, 270, 300}) {
                router.setDestination({roundabout.point(end, roundabout.radius), projection_mg, {}}, false);
                const std::optional<Maneuver> next = nextRoundabout(nav);
                QVERIFY(next);
                QCOMPARE(next->roundaboutLeft, left);
            }
        }
    }

    /** It is only a part of a street then, and the route may end before the exit */
    void roundaboutAtTheStartAndTheEndOfTheRoute() {
        const Roundabout roundabout{.roads = {180, 270, 0, 90}, .radius = 40};
        const SyntheticMap m = openTextMap("start.txt", roundabout.map());
        QVERIFY(m.map);
        const auto at = [&](int angle, double distance) { return roundabout.point(angle, distance); };
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);

        /* a few meters before it */
        router.setPosition(at(180, 43), projection_mg, false);
        router.setDestination({at(90, 43), projection_mg, {}}, false);
        QCOMPARE(nav.nextManeuver()->iconId, "nav_roundabout_l6");
        /* the end is on its other side, before the road there */
        router.setDestination({at(350, 40), projection_mg, {}}, false);
        QCOMPARE(nav.nextManeuver()->action, ManeuverAction::RoundaboutExit);
        QCOMPARE(nav.nextManeuver()->iconId, "nav_roundabout_l4");
        /* inside of it the exit is a turn like others */
        router.setPosition(at(200, 40), projection_mg, false);
        router.setDestination({at(270, 150), projection_mg, {}}, false);
        QCOMPARE(nav.nextManeuver()->action, ManeuverAction::Left);
    }

    /** Announcement distance thresholds (level2 -> level1 -> level0) with zero duplicate spam */
    void announcementThresholdsNoSpam() {
        // Long approach road (1 km north) then right turn east onto "Turn Street" (400 m)
        const SyntheticMap m = openTextMap(
            "announce.txt",
            "type=street_3_city street_name=\"Long Road\"\n11.5000 48.1000\n11.5000 48.1090\n"
            "type=street_3_city street_name=\"Turn Street\"\n11.5000 48.1090\n11.5050 48.1090\n"
            "type=street_3_city street_name=\"Straight On\"\n11.5000 48.1090\n11.5000 48.1120\n");
        QVERIFY(m.map);

        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));

        Navigation nav;
        // street_3_city thresholds: level0=50, level1=200, level2=500
        nav.setAnnounceThreshold(type_street_3_city, {50, 200, 500});
        nav.setRouter(&router);

        QSignalSpy announceSpy(&nav, &Navigation::announceRequested);

        // Start 800 m before turn (beyond level2=500) -> 1 initial route start announcement
        router.setPosition(makePoint(48.1018, 11.5000), projection_mg, false);
        router.setDestination({makePoint(48.1090, 11.5040), projection_mg, {}}, false);
        QCOMPARE(announceSpy.count(), 1);
        QCOMPARE(nav.nextManeuver()->action, ManeuverAction::Right);

        // Move to 650 m (still > 500 m) -> NO announcement
        router.setPosition(makePoint(48.1032, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 1);

        // Cross into level2 band (450 m) -> 1 prepare announcement
        router.setPosition(makePoint(48.1050, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 2);
        QCOMPARE(nav.nextManeuver()->announceLevel, 2);

        // Move within level2 band (350 m, 280 m) -> ZERO duplicate spam!
        router.setPosition(makePoint(48.1059, 11.5000), projection_mg, false);
        router.setPosition(makePoint(48.1065, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 2);

        // Cross into level1 band (160 m) -> 1 approaching announcement
        router.setPosition(makePoint(48.1076, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 3);
        QCOMPARE(nav.nextManeuver()->announceLevel, 1);

        // Move within level1 band (100 m) -> NO spam
        router.setPosition(makePoint(48.1081, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 3);

        // Cross into level0 band (30 m) -> 1 immediate ("now") announcement without "In X meters"
        router.setPosition(makePoint(48.10875, 11.5000), projection_mg, false);
        QCOMPARE(announceSpy.count(), 4);
        QCOMPARE(nav.nextManeuver()->announceLevel, 0);
        const QString nowPhrase = announceSpy.last().first().toString();
        QVERIFY2(!nowPhrase.startsWith(QStringLiteral("In ")), qPrintable(nowPhrase));
        QVERIFY2(nowPhrase.contains(QStringLiteral("Turn Street")), qPrintable(nowPhrase));
    }

    void splitCarriageways_data() {
        QTest::addColumn<QByteArray>("other");
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<int>("turns");
        const QByteArray street = "type=street_2_city street_name=\"Other\"\n",
                         oneway = QByteArray::number(AF_ALL | AF_ONEWAY);
        QTest::newRow("only the road") << QByteArray() << QByteArray("Road") << 0;
        QTest::newRow("no names") << QByteArray() << QByteArray() << 0;
        QTest::newRow("street beside the end") << street + "11.5030 48.1000\n11.5031 48.1010\n"
                                               << QByteArray("Road") << 0;
        QTest::newRow("closed street at the begin")
            << "type=street_2_city flags=" + oneway + " street_name=\"Other\"\n11.5015 48.1000\n11.5010 48.1000\n"
            << QByteArray("Road") << 0;
        /* the driver may take the wrong way there */
        QTest::newRow("street straight on at the begin") << street + "11.5010 48.1000\n11.5015 48.1000\n"
                                                         << QByteArray("Road") << 1;
        QTest::newRow("street straight on at the end") << street + "11.5030 48.1000\n11.5035 48.10015\n"
                                                       << QByteArray("Road") << 1;
        QTest::newRow("another road behind it") << QByteArray() << QByteArray("New Road") << 1;
    }

    /** What the maneuvers are found with is part of the route, nothing of it is read again */
    void theRouteKnowsItsJunctions() {
        const Roundabout roundabout{.roads = {180, 270, 0, 90}, .radius = 40};
        const auto at = [&](int angle, double distance) { return roundabout.point(angle, distance); };
        std::shared_ptr<const RouteResult> route;
        {
            const SyntheticMap m = openTextMap("junctions.txt", roundabout.map());
            QVERIFY(m.map);
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            router.setPosition(at(180, 300), projection_mg, false);
            router.setDestinations({{at(270, 250), projection_mg, {}}, {at(90, 300), projection_mg, {}}}, false);
            route = router.result();
            /* the graph and the map are only needed to add them */
            RouteResult again = *route;
            again.maps.clear();
            again.segments.front().names = {};
            QVERIFY(find_maneuvers(again).back() == route->maneuvers.back());
            const RouteRequest request{
                .start = {at(180, 300)}, .waypoints = route->waypoints, .profile = *profile("car")};
            const auto graph = RouteGraph::build(m.mapset.maps(), request);
            add_route_details(again, *graph);
            QCOMPARE(again.segments.front().names.name, QString());
            std::atomic<bool> canceled = true;
            again.maps = route->maps;
            add_route_details(again, *graph, &canceled);
            QCOMPARE(again.segments.front().names.name, QString());
            canceled = false;
            add_route_details(again, *graph, &canceled);
            QCOMPARE(again.segments.front().names.name, "Road 180");
        }
        /* into the first exit, around it to the second waypoint: road, one part, road, and back over two parts */
        const std::vector<RouteSegment> &segments = route->segments;
        QCOMPARE(segments.size(), std::size_t(7));
        QCOMPARE(segments[2].names.name, "Road 270");
        QCOMPARE(segments[6].names.name, "Road 90");
        QCOMPARE(segments[0].branches.size(), std::size_t(1));
        QCOMPARE(segments[0].branches[0].isRoundabout, true);
        QCOMPARE(segments[0].branches[0].isDrivable, false);
        QCOMPARE(segments[4].branches.size(), std::size_t(1));
        QCOMPARE(segments[4].branches[0].bearing, 0);
        QCOMPARE(segments[4].branches[0].isRoundabout, false);
        QCOMPARE(segments[4].branches[0].isDrivable, true);
        QVERIFY(segments.back().branches.empty());

        QCOMPARE(route->roundabouts.size(), std::size_t(2));
        QCOMPARE(route->roundabouts[0].firstSegment, std::size_t(1));
        QCOMPARE(route->roundabouts[1].firstSegment, std::size_t(4));
        for (const RouteRoundabout &round : route->roundabouts) {
            QCOMPARE(round.line.front(), segments[round.firstSegment].coords.front());
            QCOMPARE(round.line.back(), round.line.front());
        }
        QVERIFY(find_maneuvers(*route) == route->maneuvers);
        QCOMPARE(route->maneuvers[1].streetName, "Road 270");
    }

    /** These maps have the number of an exit in a point beside the streets, and the towns in the slip road */
    void theRouteKnowsItsSigns() {
        const auto point = [](const QByteArray &type, const QByteArray &attributes, double x, double y) {
            const GeoCoord place = geo(x, y);
            return "type=" + type + ' ' + attributes + '\n' + QByteArray::number(place.lng, 'f', 7) + ' ' +
                   QByteArray::number(place.lat, 'f', 7) + '\n';
        };
        const std::vector<Way> ways{
            {"highway_land", "Sea Motorway", {{0, 0}, {1000, 0}}, AF_ONEWAY},
            {"highway_land", "Sea Motorway", {{1000, 0}, {2000, 0}}, AF_ONEWAY},
            {"ramp",
             "",
             {{1000, 0}, {1300, -150}},
             AF_ONEWAY,
             "street_name_systematic=\"A7\" street_destination=\"Harbour;Old Town\""},
            {"street_4_land", "Harbour Road", {{1300, -150}, {1300, -1000}}}};
        QByteArray text = textOf(ways);
        text +=
            point("highway_exit", "ref=\"11\"", 0, 0) + point("highway_exit", "ref=\"12\" label=\"Harbour\"", 1000, 0);
        const SyntheticMap m = openTextMap("signs.txt", text);
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        router.setPosition(at(100, 0), projection_mg, false);
        router.setDestination({at(1300, -900), projection_mg, {}}, false);
        const std::vector<RouteManeuver> &maneuvers = router.result()->maneuvers;
        QCOMPARE(maneuvers.size(), std::size_t(3)); /* the first one is only for who stands in the wrong direction */
        QCOMPARE(
            maneuvers[1].sign,
            Signpost({.exit = "12", .roads = {}, .places = {"Harbour", "Old Town"}, .road = RoadClass::Motorway}));
        QVERIFY(maneuvers[0].sign.isEmpty() && maneuvers[2].sign.isEmpty());
    }

    /** Both ends of a close meet at the road that leads to it. The way from one end to the other isn't a turn. */
    void closedStreet() {
        const QByteArray close = "type=street_1_city street_name=\"Close\"\n",
                         access = "type=street_1_city street_name=\"Access\"\n11.5000 48.0980\n11.5000 48.1000\n";
        for (const bool isCrossing : {false, true}) {
            const SyntheticMap m = openTextMap(
                "close.txt", close +
                                 "11.5000 48.1000\n11.5020 48.1010\n11.5020 48.1030\n11.4980 48.1030\n"
                                 "11.4980 48.1010\n11.5000 48.1000\n" +
                                 access +
                                 (isCrossing ? "type=street_1_city street_name=\"Lane\"\n11.5000 48.1000\n"
                                               "11.5010 48.0980\n"
                                             : ""));
            QVERIFY(m.map);
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            router.setPosition(makePoint(48.1010, 11.4980), projection_mg, false);
            router.setDestination({makePoint(48.1010, 11.5020), projection_mg, {}}, false);
            const auto route = router.result();
            QVERIFY(route);
            QCOMPARE(route->segments.size(), std::size_t(2));
            QVERIFY(route->segments[0].item == route->segments[1].item);
            QCOMPARE(route->segments[0].branches.size(), std::size_t(isCrossing ? 2 : 1));
            QCOMPARE(route->maneuvers.size(), std::size_t(isCrossing ? 3 : 2)); /* with the start and the arrival */
        }
    }

    /** Where the carriageways of a road split or join, for example at a traffic island, the driver only follows it */
    void splitCarriageways() {
        QFETCH(QByteArray, other);
        QFETCH(QByteArray, name);
        QFETCH(int, turns);
        const auto road = [&](bool oneway, const QByteArray &text) {
            const QByteArray flags = QByteArray::number(oneway ? AF_ALL | AF_ONEWAY : AF_ALL);
            return "type=street_3_city flags=" + flags +
                   (text.isEmpty() ? QByteArray() : " street_name=\"" + text + '"') + '\n';
        };
        const QByteArray begin = name.isEmpty() ? QByteArray() : QByteArray("Road");
        /* left-hand traffic, both bends have about 27 degrees */
        const SyntheticMap m = openTextMap(
            "island.txt", road(false, begin) + "11.4990 48.1000\n11.5010 48.1000\n" + road(true, begin) +
                              "11.5010 48.1000\n11.5013 48.1001\n11.5027 48.1001\n11.5030 48.1000\n" +
                              road(true, begin) +
                              "11.5030 48.1000\n11.5027 48.0999\n11.5013 48.0999\n11.5010 48.1000\n" +
                              road(false, name) + "11.5030 48.1000\n11.5050 48.1000\n" + other);
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1000, 11.4995), projection_mg, false);
        router.setDestination({makePoint(48.1000, 11.5045), projection_mg, {}}, false);
        QCOMPARE(router.result()->segments.size(), size_t(3));
        QCOMPARE(nav.maneuvers().size(), turns + 1);
    }

    void choosesASideWhereTheRoadSplits_data() {
        QTest::addColumn<int>("route"); /**< Where it goes on in degrees, seen from the driver */
        QTest::addColumn<int>("other"); /**< The other street */
        QTest::addColumn<int>("turns");
        QTest::newRow("Y junction") << 60 << -60 << 1;
        QTest::newRow("T junction") << 70 << -80 << 1;
        QTest::newRow("into a street that goes to both sides") << 70 << -110 << 1;
        QTest::newRow("the other one is straighter") << 74 << -50 << 1;
        QTest::newRow("the same bend on both sides") << -46 << 50 << 1;
        /* the driver only follows the road */
        QTest::newRow("side street at a bend") << 27 << -90 << 0;
        QTest::newRow("street at a bend") << -36 << 56 << 0;
        QTest::newRow("sharply back") << 60 << 150 << 0;
    }

    /** Nobody can go straight on there, so it doesn't matter that both ways have the name of the road, or none */
    void choosesASideWhereTheRoadSplits() {
        QFETCH(int, route);
        QFETCH(int, other);
        QFETCH(int, turns);
        const auto end = [](int degrees, double length = 500) {
            const double angle = degrees * std::numbers::pi / 180;
            return std::pair(std::sin(angle) * length, 1000 + std::cos(angle) * length);
        };
        for (const char *name : {"", "Church Lane"}) {
            for (const bool isSplit : {false, true}) {
                const SyntheticMap m = openStreets(
                    QStringLiteral("fork-%1-%2.txt").arg(name).arg(isSplit),
                    {{"street_1_city", name, {{0, 0}, {0, 1000}}, isSplit ? 0 : AF_ONEWAY},
                     {"street_1_city", name, {{0, 1000}, end(route)}, isSplit ? AF_ONEWAY : 0},
                     {"street_1_city", name, {{0, 1000}, end(other)}}});
                QVERIFY(m.map);
                Router router;
                router.setMaps(m.mapset);
                router.setProfile(profile("car"));
                Navigation nav;
                nav.setRouter(&router);
                router.setPosition(at(0, 10), projection_mg, false);
                const auto [x, y] = end(route, 450);
                router.setDestination({at(x, y), projection_mg, {}}, false);
                QCOMPARE(nav.maneuvers().size(), turns + 1);
                if (turns)
                    QCOMPARE(nav.nextManeuver()->action, route < 0 ? ManeuverAction::Left : ManeuverAction::Right);
            }
        }
    }

    void announcesInTime_data() {
        QTest::addColumn<QString>("vehicle");
        QTest::addColumn<QByteArray>("road");
        QTest::addColumn<double>("speed"); /**< 0 if it isn't known */
        QTest::addColumn<QList<int>>("distances");
        QTest::addColumn<QStringList>("prompts");
        const QString turn = "turn right onto Turn Street", now = "Turn right onto Turn Street";
        const auto in = [&](const char *distance) {
            return QStringLiteral("In %1, ").arg(QLatin1String(distance)) + turn;
        };
        const auto row = [&](const char *name, const QString &vehicle, const QByteArray &road, double speed,
                             const QList<int> &distances, const QStringList &prompts) {
            QTest::newRow(name) << vehicle << road << speed << distances << QStringList{prompts[0], prompts[1], now};
        };
        /* the times are 25, 10 and about 4 seconds, the voice needs 2 seconds for the last one */
        row("fast", "car", "street_1_city", 72, {500, 200, 80}, {in("500 meters"), in("200 meters")});
        row("the distances are longer", "car", "street_1_land", 72, {1000, 400, 100},
            {in("one kilometer"), in("400 meters")});
        row("slow", "car", "street_1_city", 20, {200, 100, 25}, {in("200 meters"), in("100 meters")});
        row("without a speed", "car", "street_1_city", 0, {200, 100, 25}, {in("200 meters"), in("100 meters")});
        row("motorway", "car", "highway_land", 150, {2000, 1000, 300}, {in("2 kilometers"), in("one kilometer")});
        /* the distances of the street are for cars: 1000, 400 and 100 */
        row("bike", "bike", "street_1_land", 18, {200, 100, 30}, {in("200 meters"), in("100 meters")});
        row("fast bike", "bike", "street_1_land", 36, {250, 100, 40}, {in("250 meters"), in("90 meters")});
        row("on foot", "pedestrian", "street_1_land", 5, {100, 50, 15}, {in("100 meters"), in("50 meters")});
    }

    /** The time that is left decides, but not later than at the distances of the settings */
    void announcesInTime() {
        QFETCH(QString, vehicle);
        QFETCH(QByteArray, road);
        QFETCH(double, speed);
        QFETCH(QList<int>, distances);
        QFETCH(QStringList, prompts);
        const SyntheticMap m = openStreets("in-time.txt", longRoad(road));
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile(vehicle));
        Navigation nav;
        SimulatedDrive drive(router, nav);
        nav.setRouter(&router);
        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(400, 3000), projection_mg, {}}, false);
        drive.knowsSpeed = speed > 0;
        const double kmh = speed > 0 ? speed : 20;
        drive.speedLimit = [&](double) { return kmh; };
        drive.run(2990);

        QCOMPARE(drive.prompts.size(), size_t(4));
        QCOMPARE(drive.prompts[0].text, "In 3 kilometers, turn right onto Turn Street");
        for (std::size_t i = 0; i < 3; i++) {
            const SimulatedDrive::Prompt &prompt = drive.prompts[i + 1];
            const double left = router.result()->maneuvers[1].distanceTo - prompt.driven;
            QCOMPARE(prompt.text, prompts[i]);
            /* it is the first position after the limit */
            QVERIFY2(
                left <= distances[i] + 1 && left >= distances[i] - kmh / 3.6 - 2, qPrintable(QString::number(left)));
            QCOMPARE(prompt.waited, 0);
        }
    }

    /** The settings of a user, also if they switch the times off */
    void announcesAtTheTimesOfTheSettings() {
        const SyntheticMap m = openStreets("settings.txt", longRoad("street_1_city"));
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        const auto distances = [&](const AnnounceTimes &times) {
            Navigation nav;
            nav.setAnnounceTimes(times);
            nav.setRouter(&router);
            for (int second = 0; second < 5; second++) nav.setSpeed(72, Navigation::Time(1000 * second));
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestination({at(400, 3000), projection_mg, {}}, false);
            return nav.nextManeuver()->announceAt;
        };
        QCOMPARE(distances({.level0 = 0, .level1 = 0, .level2 = 0}), (AnnounceThreshold{25, 100, 200}));
        QCOMPARE(distances({.level0 = 10, .level1 = 30, .level2 = 60}), (AnnounceThreshold{200, 600, 1200}));
        QCOMPARE(distances({.level0 = 0, .level1 = 15, .level2 = 0}), (AnnounceThreshold{25, 300, 200}));
        /* the prompts have to be finished in any case */
        const AnnounceThreshold shortTimes = distances({.level0 = 1, .level1 = 2, .level2 = 3});
        QCOMPARE_GE(shortTimes.level0, 20 * 4);
        QCOMPARE_GE(shortTimes.level1, shortTimes.level0 + 20 * 4);
        QCOMPARE_GE(shortTimes.level2, shortTimes.level1 + 20 * 4);
    }

    void announcesAtTheDistancesOfTheSettings_data() {
        QTest::addColumn<AnnounceThreshold>("distances");
        QTest::addColumn<AnnounceTimes>("times");
        QTest::addColumn<double>("speed");
        constexpr AnnounceTimes none{.level0 = 0, .level1 = 0, .level2 = 0};
        for (const double speed : {30., 50., 100., 130.})
            QTest::addRow("no times, %.0f km/h", speed) << AnnounceThreshold{25, 100, 200} << none << speed;
        for (const double speed : {0., 10., 30., 50., 100.}) {
            QTest::addRow("close together, %.0f km/h", speed)
                << AnnounceThreshold{100, 150, 200} << AnnounceTimes() << speed;
        }
    }

    /** All three prompts are said, also if there is not much time between them */
    void announcesAtTheDistancesOfTheSettings() {
        QFETCH(AnnounceThreshold, distances);
        QFETCH(AnnounceTimes, times);
        QFETCH(double, speed);
        const bool isTimed = times.level1 > 0;
        const SyntheticMap m = openStreets("distances.txt", longRoad("street_1_city"));
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setAnnounceTimes(times);
        nav.setAnnounceThreshold(type_street_1_city, distances);
        SimulatedDrive drive(router, nav);
        nav.setRouter(&router);
        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(400, 3000), projection_mg, {}}, false);
        const int turn = router.result()->maneuvers[1].distanceTo;
        drive.knowsSpeed = speed > 0;
        const double kmh = speed > 0 ? speed : 20;
        drive.speedLimit = [&](double) { return kmh; };
        drive.slowPlaces.push_back({static_cast<double>(turn), 22});
        drive.run(turn - 1);

        QVERIFY2(drive.prompts.size() == 4, qPrintable(texts(drive).join('\n')));
        QCOMPARE(drive.prompts[3].text, "Turn right onto Turn Street");
        for (std::size_t i = 1; i < 4; i++) {
            const int limit = i == 1 ? distances.level2 : i == 2 ? distances.level1 : distances.level0;
            const double left = turn - drive.prompts[i].driven;
            /* the first position after it, or at the end of the last prompt if that is still spoken */
            QVERIFY2(left <= limit + 1 || isTimed, qPrintable(QString::number(left)));
            const bool isDirect = left >= limit - kmh / 3.6 - 2;
            QVERIFY2(isDirect || (!isTimed && kmh >= 100), qPrintable(QString::number(left)));
            QCOMPARE(drive.prompts[i].waited, 0);
        }
    }

    /** The driver hears the first prompt while he stands, and the same isn't said again after he has driven off */
    void announcesOnceAfterAStandingStart() {
        for (const QByteArray road : {"street_1_city", "street_3_city"}) {
            std::vector<Way> streets = longRoad(road, 1000);
            /* another turn right behind the first one */
            streets[1].points.back() = {50, 1000};
            streets.push_back({road, "Other", {{50, 1000}, {500, 1000}}});
            streets.push_back({road, "Last Street", {{50, 1000}, {50, 600}}});
            for (const bool isDouble : {false, true}) {
                const SyntheticMap m = openStreets("start.txt", isDouble ? streets : longRoad(road, 1000));
                QVERIFY(m.map);
                for (int distance = 60; distance < 640; distance += 7) {
                    for (const double seconds : {0., 3., 20.}) {
                        Router router;
                        router.setMaps(m.mapset);
                        router.setProfile(profile("car"));
                        Navigation nav;
                        SimulatedDrive drive(router, nav);
                        nav.setRouter(&router);
                        router.setPosition(at(0, 1000 - distance), projection_mg, false);
                        router.setDestination({isDouble ? at(50, 650) : at(400, 1000), projection_mg, {}}, false);
                        const int turn = router.result()->maneuvers[1].distanceTo;
                        if (seconds > 0) drive.slowPlaces.push_back({0, 0, seconds});
                        drive.slowPlaces.push_back({static_cast<double>(turn), 22});
                        drive.run(turn - 1);

                        const QStringList all = texts(drive);
                        const QString what =
                            QStringLiteral("%1 m, %2 s:\n").arg(distance).arg(seconds) + all.join('\n');
                        QVERIFY2(all.size() >= 2 && all.size() <= 4, qPrintable(what));
                        QCOMPARE(drive.prompts[0].time, 0);
                        QVERIFY2(all.last().startsWith("Turn right onto Turn Street"), qPrintable(what));
                        QSet<QString> begins;
                        for (const QString &text : all) begins << text.section(',', 0, 0);
                        QVERIFY2(begins.size() == all.size(), qPrintable(what));
                    }
                }
            }
        }
    }

    /** Whatever the speed does, nothing is said twice or too late, and the driver always hears "now" */
    void announcesOnceWithAnySpeed() {
        const SyntheticMap m = openStreets("any-speed.txt", longRoad("street_3_city", 1500));
        QVERIFY(m.map);
        std::mt19937 random(1);
        const auto number = [&](int from, int to) { return std::uniform_int_distribution(from, to)(random); };
        for (int i = 0; i < 60; i++) {
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            nav.setRouter(&router);
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestination({at(400, 1500), projection_mg, {}}, false);
            const int turn = router.result()->maneuvers[1].distanceTo;
            /* red lights and traffic jams */
            for (int j = number(0, 12); j > 0; j--)
                drive.slowPlaces.push_back(
                    {static_cast<double>(number(20, turn - 5)), number(0, 1) * 5., number(1, 90) * 1.});
            std::vector<int> limits(20);
            for (int &limit : limits) limit = number(10, 130);
            drive.speedLimit = [&](double driven) { return limits[static_cast<std::size_t>(driven / 100)]; };
            drive.slowPlaces.push_back({static_cast<double>(turn), 25});
            drive.run(turn - 1);

            const QStringList all = texts(drive);
            QVERIFY2(all.size() >= 2 && all.size() <= 4, qPrintable(all.join('\n')));
            QCOMPARE(QSet<QString>(all.begin(), all.end()).size(), all.size());
            QCOMPARE(all.last(), "Turn right onto Turn Street");
            QCOMPARE(all.filter(all.last()).size(), 1);
            for (const SimulatedDrive::Prompt &prompt : drive.prompts) QCOMPARE(prompt.waited, 0);
            const double left = drive.timeAt(turn) - drive.prompts.back().end;
            QVERIFY2(left >= 0.5, qPrintable(QString::number(left)));
        }
    }

    /** The positions stop, jump and have wrong speeds */
    void announcesOnceWithBadPositions() {
        const SyntheticMap m = openStreets("bad.txt", longRoad("street_3_city"));
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        QSignalSpy prompts(&nav, &Navigation::announceRequested);
        nav.setRouter(&router);
        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(400, 3000), projection_mg, {}}, false);
        prompts.clear();
        int second = 0;
        const auto drive = [&](double y, double speed) {
            nav.setSpeed(speed, Navigation::Time(1000 * ++second));
            router.setPosition(at(0, y), projection_mg, false);
            QStringList ret;
            for (const QList<QVariant> &prompt : prompts) ret << prompt[0].toString();
            prompts.clear();
            return ret;
        };
        for (int y = 1000; y < 2000; y += 10) QCOMPARE(drive(y, 36), QStringList());
        /* a single wrong speed doesn't announce the turn too early, and unknown ones don't matter */
        QCOMPARE(drive(2010, 900), QStringList());
        for (const double speed : {36., std::nan(""), 36., -1., 36., 36., 1e9, 36.})
            QCOMPARE(drive(2020, speed), QStringList());
        QCOMPARE(nav.nextManeuver()->announceAt, (AnnounceThreshold{50, 200, 500}));
        /* it jumps over the first limit, and over the second one */
        QCOMPARE(drive(2700, 36), QStringList("In 300 meters, turn right onto Turn Street"));
        QCOMPARE(drive(2700, 0), QStringList());
        second += 60;
        QCOMPARE(drive(2960, 36), QStringList("Turn right onto Turn Street"));
        for (int i = 0; i < 100; i++) QCOMPARE(drive(2960 + i / 5, i % 7), QStringList());
    }

    /** The driver knows the next maneuver already if there is only another way to the same place */
    void newRoutesDontRepeatPrompts() {
        std::vector<Way> streets = longRoad("street_3_city");
        streets.push_back({"street_3_city", "Side Street", {{0, 2500}, {0, 2000}, {-600, 2000}}});
        const SyntheticMap m = openStreets("new-route.txt", streets);
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        QSignalSpy prompts(&nav, &Navigation::announceRequested);
        nav.setRouter(&router);
        router.setPosition(at(0, 2550), projection_mg, false);
        router.setDestination({at(400, 3000), projection_mg, {}}, false);
        QCOMPARE(prompts.size(), 1);
        const uint64_t number = router.result()->number;
        for (int i = 0; i < 3; i++) router.computeSync();
        QCOMPARE_GT(router.result()->number, number);
        QCOMPARE(prompts.size(), 1);
        /* the next level isn't lost */
        router.setPosition(at(0, 2850), projection_mg, false);
        QCOMPARE(prompts.size(), 2);
        router.computeSync();
        QCOMPARE(prompts.size(), 2);
        /* somebody who has missed it and comes back wants to hear it again */
        router.setPosition(at(0, 2000), projection_mg, false);
        router.computeSync();
        QCOMPARE(prompts.size(), 3);
        QCOMPARE(prompts.last()[0].toString(), "In one kilometer, turn right onto Turn Street");
        /* another destination is something new */
        router.setDestination({at(450, 3000), projection_mg, {}}, false);
        QCOMPARE(prompts.size(), 4);
    }

    void announcesTwoManeuversTogether_data() {
        QTest::addColumn<std::vector<Way>>("streets");
        QTest::addColumn<QPointF>("end");
        QTest::addColumn<QString>("language");
        QTest::addColumn<QStringList>("prompts"); /**< The ones from the last 200 m before the first maneuver on */
        const QByteArray street = "street_3_city";
        const auto after = [&](double gap) {
            return std::vector<Way>{
                {street, "First", {{0, 0}, {0, 1000}}},
                {street, "Other", {{0, 1000}, {0, 1500}}},
                {street, "Second", {{0, 1000}, {gap, 1000}}},
                {street, "Other", {{gap, 1000}, {gap + 500, 1000}}},
                {street, "Third", {{gap, 1000}, {gap, 1500}}}};
        };
        QTest::newRow("two turns") << after(60) << QPointF(60, 1400) << "C"
                                   << QStringList{
                                          "In 200 meters, turn right onto Second. Then immediately turn left",
                                          "Turn right onto Second. Then immediately turn left",
                                          "Turn left onto Third",
                                          "In 400 meters, you will reach your destination",
                                          "In 200 meters, you will reach your destination",
                                          "You have reached your destination"};
#ifdef NAVIT_TEST_LOCALE_DIR
        QTest::newRow("German") << after(60) << QPointF(60, 1400) << "de"
                                << QStringList{
                                       "In 200 Metern rechts auf Second abbiegen. Danach sofort links abbiegen",
                                       "Rechts auf Second abbiegen. Danach sofort links abbiegen",
                                       "Links auf Third abbiegen",
                                       "In 400 Metern erreichen Sie Ihr Ziel",
                                       "In 200 Metern erreichen Sie Ihr Ziel",
                                       "Sie haben Ihr Ziel erreicht"};
        /* the old sentences have no text for it */
        QTest::newRow("Spanish") << after(60) << QPointF(60, 1400) << "es"
                                 << QStringList{"Gire a la derecha en 200 metros en Second",
                                                "Gire a la derecha ahora en Second",
                                                "Gire a la izquierda ahora en Third",
                                                "Ha llegado a su destino en 400 metros",
                                                "Ha llegado a su destino en 200 metros",
                                                "Ha llegado a su destino ahora"};
#endif
        QTest::newRow("too far") << after(150) << QPointF(150, 1400) << "C"
                                 << QStringList{
                                        "In 200 meters, turn right onto Second",
                                        "Turn right onto Second",
                                        "In 150 meters, turn left onto Third",
                                        "Turn left onto Third",
                                        "In 400 meters, you will reach your destination",
                                        "In 200 meters, you will reach your destination",
                                        "You have reached your destination"};
        QTest::newRow("destination behind the turn")
            << after(500) << QPointF(70, 1000) << "C"
            << QStringList{
                   "In 200 meters, turn right onto Second. Then you will reach your destination",
                   "Turn right onto Second. Then you will reach your destination", "You have reached your destination"};
        std::vector<Way> three = after(60);
        three[4].points.back() = {60, 1050};
        three.push_back({street, "Other", {{60, 1050}, {60, 1500}}});
        three.push_back({street, "Fourth", {{60, 1050}, {600, 1050}}});
        QTest::newRow("three turns") << three << QPointF(550, 1050) << "C"
                                     << QStringList{
                                            "In 200 meters, turn right onto Second. Then immediately turn left",
                                            "Turn right onto Second. Then immediately turn left",
                                            "Turn left onto Third. Then immediately turn right",
                                            "Turn right onto Fourth",
                                            "In 500 meters, you will reach your destination",
                                            "In 200 meters, you will reach your destination",
                                            "You have reached your destination"};
        /* left-hand traffic, the way in the roundabout doesn't count */
        const auto inside = [&](std::vector<std::pair<double, double>> points) {
            return Way{street, "", std::move(points), AF_ONEWAY | AF_ROUNDABOUT};
        };
        QTest::newRow("roundabout and turn")
            << std::vector<Way>{{street, "First", {{0, 0}, {0, 960}}},
                                inside({{0, 960}, {-30, 970}, {-40, 1000}}),
                                inside({{-40, 1000}, {-30, 1030}, {0, 1040}}),
                                inside({{0, 1040}, {30, 1030}, {40, 1000}}),
                                inside({{40, 1000}, {30, 970}, {0, 960}}),
                                {street, "Other", {{-40, 1000}, {-500, 1000}}},
                                {street, "Other", {{0, 1040}, {0, 1500}}},
                                {street, "Second", {{40, 1000}, {100, 1000}}},
                                {street, "Other", {{100, 1000}, {600, 1000}}},
                                {street, "Third", {{100, 1000}, {100, 1400}}}}
            << QPointF(100, 1350) << "C"
            << QStringList{
                   "In 150 meters, at the roundabout, take the third exit onto Second. Then immediately turn left",
                   "At the roundabout, take the third exit onto Second. Then immediately turn left",
                   "Turn left onto Third",
                   "In 300 meters, you will reach your destination",
                   "In 200 meters, you will reach your destination",
                   "You have reached your destination"};
        QTest::newRow("exit and fork")
            << std::vector<Way>{{"highway_land", "M1", {{0, -3000}, {0, 960}}, AF_ONEWAY},
                                {"highway_land", "M1", {{0, 960}, {0, 3000}}, AF_ONEWAY},
                                {"ramp", "", {{0, 960}, {-20, 1060}}, AF_ONEWAY},
                                {"ramp", "Left", {{-20, 1060}, {-100, 1260}, {-100, 1700}}, AF_ONEWAY},
                                {"ramp", "Right", {{-20, 1060}, {0, 1260}}, AF_ONEWAY}}
            << QPointF(-100, 1650) << "C"
            << QStringList{
                   "Take the exit on the left. Then immediately keep left", "Keep left onto Left",
                   "In 500 meters, you will reach your destination",
                   "In 200 meters, you will reach your destination", "You have reached your destination"};
    }

    /** What was told as the second one is only announced again when it has to be done */
    void announcesTwoManeuversTogether() {
        QFETCH(std::vector<Way>, streets);
        QFETCH(QPointF, end);
        QFETCH(QString, language);
        QFETCH(QStringList, prompts);
        const SyntheticMap m = openStreets("together.txt", streets);
        QVERIFY(m.map);
#ifdef NAVIT_TEST_LOCALE_DIR
        QVERIFY(Translations::load(language, NAVIT_TEST_LOCALE_DIR) || language == "C");
#endif
        const auto restore = qScopeGuard([] { Translations::load("C"); });
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        SimulatedDrive drive(router, nav);
        nav.setRouter(&router);
        router.setPosition(at(0, streets[0].points[0].second + 10), projection_mg, false);
        router.setDestination({at(end.x(), end.y()), projection_mg, {}}, false);
        const std::vector<RouteManeuver> &maneuvers = router.result()->maneuvers;
        drive.speedLimit = [&](double) { return 40; };
        for (const RouteManeuver &maneuver : maneuvers) {
            if (!maneuver.onlyTurnAround && maneuver.action != ManeuverAction::Arrive)
                drive.slowPlaces.push_back({static_cast<double>(maneuver.distanceTo), 25});
        }
        /* the program ends the route there */
        bool isEnd = false, had_second = false, is_ahead = true;
        drive.afterPosition = [&] {
            if (const std::optional<Maneuver> second = nav.secondManeuver()) {
                had_second = true;
                is_ahead = is_ahead && second->distance > nav.nextManeuver()->distance && !second->iconId.isEmpty();
            }
            if (isEnd || router.destinationReached() != 2) return;
            isEnd = true;
            router.setDestinations({}, false);
        };
        drive.run();
        QVERIFY(isEnd && is_ahead);
        /* what is told together is also shown together */
        QCOMPARE(had_second, prompts.first().contains("Then ") || prompts.first().contains("Danach "));
        QVERIFY(!nav.secondManeuver());

        QStringList said;
        for (const SimulatedDrive::Prompt &prompt : drive.prompts) {
            if (prompt.driven > maneuvers[1].distanceTo - (streets[0].type == "highway_land" ? 310 : 205))
                said << prompt.text;
        }
        QVERIFY2(said == prompts, qPrintable(said.join('\n')));
    }

    /** The vehicle gets faster after a turn, and slower for the next one. A third one follows immediately. */
    void announcesTurnsBetweenSlowPlaces() {
        const QByteArray street = "street_1_city";
        int count = 0, waited = 0;
        for (double gap = 30; gap <= 260; gap += 5) {
            const SyntheticMap m = openStreets(
                "gap.txt", {{street, "First", {{0, 0}, {0, 500}}},
                            {street, "Other", {{0, 500}, {0, 900}}},
                            {street, "Second Road", {{0, 500}, {gap, 500}}},
                            {street, "Other", {{gap, 500}, {gap + 800, 500}}},
                            {street, "Station Road", {{gap, 500}, {gap, 540}}},
                            {street, "Other", {{gap, 540}, {gap, 900}}},
                            {street, "Last Road", {{gap, 540}, {gap + 500, 540}}}});
            QVERIFY(m.map);
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            nav.setRouter(&router);
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestination({at(gap + 450, 540), projection_mg, {}}, false);
            const std::vector<RouteManeuver> &maneuvers = router.result()->maneuvers;
            QCOMPARE(maneuvers.size(), size_t(5));
            for (std::size_t i = 1; i < 4; i++)
                drive.slowPlaces.push_back({static_cast<double>(maneuvers[i].distanceTo), 22});
            drive.run();

            const QString what = QStringLiteral("%1 m:\n").arg(gap) + texts(drive).join('\n');
            QCOMPARE(texts(drive).filter(QRegularExpression("^Turn left onto Station Road")).size(), 1);
            QCOMPARE(texts(drive).filter(QRegularExpression("^Turn right onto Last Road")).size(), 1);
            for (std::size_t i = 1; i < drive.prompts.size(); i++) {
                const SimulatedDrive::Prompt &last = drive.prompts[i - 1], &prompt = drive.prompts[i];
                count++;
                waited += prompt.waited > 0;
                /* the driver doesn't hear both turns twice without a pause */
                const bool isRepeated =
                    last.text.section(". ", 1).size() > 0 && last.text.section(". ", 1) == prompt.text.section(". ", 1);
                QVERIFY2(!isRepeated || prompt.time - last.end >= 1, qPrintable(what));
            }
            /* the part for the turn itself is finished before it */
            for (const SimulatedDrive::Prompt &prompt : drive.prompts) {
                if (!prompt.text.startsWith("Turn left onto Station Road")) continue;
                const double end =
                    prompt.time + PromptBuilder::duration(prompt.text.section(". ", 0, 0)).count() / 1000.;
                QVERIFY2(end <= drive.timeAt(maneuvers[2].distanceTo), qPrintable(what));
            }
        }
        QVERIFY2(waited <= count / 50, qPrintable(QString::number(waited)));
    }

    /** A U-turn over the link between two carriageways, and another turn behind it. It is told as one turn, and the
     * next one isn't told between its bends. */
    void announcesATurnOverTwoCarriageways() {
        const QByteArray road = "street_4_city";
        const double width = 20;
        bool isTogether = false;
        for (double gap = 40; gap <= 260; gap += 10) {
            const SyntheticMap m = openStreets(
                "carriageways.txt", {{road, "Castle Street", {{-800, 0}, {0, 0}}, AF_ONEWAY},
                                     {road, "Castle Street", {{0, 0}, {500, 0}}, AF_ONEWAY},
                                     {road, "Castle Street", {{500, -width}, {0, -width}}, AF_ONEWAY},
                                     {road, "Castle Street", {{0, -width}, {-gap, -width}}, AF_ONEWAY},
                                     {road, "Castle Street", {{-gap, -width}, {-800, -width}}, AF_ONEWAY},
                                     {"street_1_city", "Westgate Street", {{0, 0}, {0, -width}}},
                                     {"street_1_city", "Bridge Street", {{-gap, -width}, {-gap, -400}}}});
            QVERIFY(m.map);
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            nav.setRouter(&router);
            router.setPosition(at(-790, 0), projection_mg, false);
            router.setDestination({at(-gap, -380), projection_mg, {}}, false);
            const std::shared_ptr<const RouteResult> route = router.result();
            const std::vector<const RouteManeuver *> maneuvers = route->maneuversAhead(route->start());
            QCOMPARE(maneuvers.size(), std::size_t(3));
            QCOMPARE(maneuvers[0]->action, ManeuverAction::UTurnRight);
            const double begin = maneuvers[0]->distanceTo, end = begin + maneuvers[0]->lengthInside;
            QVERIFY(std::abs(end - begin - width) <= 1);
            drive.slowPlaces = {{begin, 15}, {end, 15}, {static_cast<double>(maneuvers[1]->distanceTo), 22}};
            /* who waits on the link sees where he has to go, and hears nothing about it. The position also jumps to the
             * end of the link and around it. */
            int shown = 0;
            drive.afterPosition = [&] {
                const std::optional<Maneuver> next = nav.nextManeuver();
                if (drive.driven() <= begin + 1 || drive.driven() >= end - 1 || !next) return;
                shown += next->action == ManeuverAction::Right && next->streetName == "Castle Street";
                /* the route doesn't use the other carriageway on this side, so this is still the end of the link */
                for (const double y : {width - 1, width, width - 1, width}) {
                    for (const double x : {0., 3.}) router.setPosition(at(x, -y), projection_mg, false);
                }
            };
            drive.run();

            const QString what = QStringLiteral("%1 m:\n").arg(gap) + texts(drive).join('\n');
            QVERIFY(shown > 0);
            QCOMPARE(texts(drive).filter(QRegularExpression("^Make a U-turn")).size(), 1);
            QCOMPARE(texts(drive).filter(QRegularExpression("^Turn left onto Bridge Street")).size(), 1);
            QVERIFY2(texts(drive).filter("Westgate").isEmpty(), qPrintable(what));
            /* the second bend isn't another turn */
            QVERIFY2(texts(drive).filter(QRegularExpression("right|Castle")).isEmpty(), qPrintable(what));
            isTogether |= texts(drive).contains("Make a U-turn. Then immediately turn left");
            for (const SimulatedDrive::Prompt &prompt : drive.prompts)
                QVERIFY2(prompt.driven <= begin || prompt.driven >= end - 1, qPrintable(what));
        }
        QVERIFY(isTogether);
    }

    /** Where nothing happens for a long time, the driver hears that he is right */
    void tellsHowLongTheWayIs() {
        const SyntheticMap m = openStreets(
            "long-way.txt", {{"street_4_land", "First", {{0, 0}, {0, 500}}},
                             {"street_4_land", "Other", {{0, 500}, {0, 1000}}},
                             {"street_4_land", "Second", {{0, 500}, {8000, 500}}},
                             {"street_4_land", "Other", {{8000, 500}, {8500, 500}}},
                             {"street_4_land", "Third", {{8000, 500}, {8000, 4500}}}});
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        SimulatedDrive drive(router, nav);
        nav.setRouter(&router);
        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(8000, 4400), projection_mg, {}}, false);
        drive.speedLimit = [&](double) { return 80; };
        drive.run();
        const QStringList all = texts(drive);
        QCOMPARE(all.filter("In 8 kilometers, turn left onto Third").size(), 1);
        /* 4 km aren't enough for that */
        QCOMPARE(all.filter("destination").first(), "In one kilometer, you will reach your destination");
    }

    /** The end of the route is told even if the distance of the settings is less than the one where it ends */
    void announcesTheDestination() {
        const SyntheticMap m = openStreets("destination.txt", {{"street_1_city", "Street", {{0, 0}, {0, 500}}}});
        QVERIFY(m.map);
        for (const bool knowsSpeed : {false, true}) {
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            nav.setRouter(&router);
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestination({at(0, 450), projection_mg, {}}, false);
            drive.knowsSpeed = knowsSpeed;
            drive.speedLimit = [&](double) { return 20; };
            drive.afterPosition = [&] {
                if (router.destinationReached()) router.setDestinations({}, false);
            };
            drive.run();
            QCOMPARE(texts(drive).filter("You have reached your destination").size(), 1);
        }
    }

    /** The arrival is the last thing that happens, so it doesn't get lost if another prompt is still spoken */
    void announcesTheDestinationBehindATurn() {
        for (const QByteArray road : {"street_1_city", "street_2_city", "street_3_city"}) {
            const SyntheticMap m = openStreets(
                "behind.txt", {{road, "First", {{0, 0}, {0, 500}}},
                               {road, "Other", {{0, 500}, {0, 900}}},
                               {road, "Second Street", {{0, 500}, {800, 500}}}});
            QVERIFY(m.map);
            for (const QString vehicle : {"car", "bike"}) {
                for (const double speed : {20., 25., 40., 50., 60.}) {
                    if (vehicle == "bike" && speed > 25) continue;
                    for (double gap = 60; gap <= 200; gap += 5) {
                        Router router;
                        router.setMaps(m.mapset);
                        router.setProfile(profile(vehicle));
                        Navigation nav;
                        SimulatedDrive drive(router, nav);
                        nav.setRouter(&router);
                        router.setPosition(at(0, 10), projection_mg, false);
                        router.setDestination({at(gap, 500), projection_mg, {}}, false);
                        const std::shared_ptr<const RouteResult> route = router.result();
                        drive.speedLimit = [&](double) { return speed; };
                        drive.slowPlaces = {
                            {static_cast<double>(route->maneuvers[1].distanceTo), std::min(speed, 25.)},
                            {static_cast<double>(route->totalDistance), 5}};
                        drive.afterPosition = [&] {
                            if (router.destinationReached()) router.setDestinations({}, false);
                        };
                        drive.run();
                        const QString what = QStringLiteral("%1, %2 km/h, %3 m:\n").arg(vehicle).arg(speed).arg(gap) +
                                             texts(drive).join('\n');
                        QVERIFY2(texts(drive).last() == "You have reached your destination", qPrintable(what));
                        QVERIFY2(texts(drive).filter("You have reached").size() == 1, qPrintable(what));
                    }
                }
            }
        }
    }

    /** The route ends in a roundabout, or a part of it. That isn't its exit, which the driver knows already. */
    void announcesPlacesInARoundabout() {
        const QByteArray street = "street_3_city";
        const auto inside = [&](std::vector<std::pair<double, double>> points) {
            return Way{street, "", std::move(points), AF_ONEWAY | AF_ROUNDABOUT};
        };
        const SyntheticMap m = openStreets(
            "place-inside.txt", {{street, "South", {{0, 0}, {0, 440}}},
                                 inside({{0, 440}, {-40, 460}, {-60, 500}}),
                                 inside({{-60, 500}, {-40, 540}, {0, 560}}),
                                 inside({{0, 560}, {40, 540}, {60, 500}}),
                                 inside({{60, 500}, {40, 460}, {0, 440}}),
                                 {street, "West", {{-60, 500}, {-500, 500}}},
                                 {street, "North", {{0, 560}, {0, 1000}}},
                                 {street, "East", {{60, 500}, {600, 500}}}});
        QVERIFY(m.map);
        const RouteWaypoint place{at(45, 535), projection_mg, {}}, end{at(500, 500), projection_mg, {}};
        for (const std::vector<RouteWaypoint> &places : {std::vector{place}, std::vector{place, end}}) {
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            nav.setRouter(&router);
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestinations(places, false);
            drive.speedLimit = [](double) { return 30.; };
            drive.afterPosition = [&] {
                if (const int reached = router.destinationReached(); reached == 1)
                    router.removeWaypoint(false);
                else if (reached == 2)
                    router.setDestinations({}, false);
            };
            drive.run();
            const QStringList all = texts(drive);
            QVERIFY2(all.last() == "You have reached your destination", qPrintable(all.join('\n')));
            QVERIFY2(
                all.filter("You have reached your waypoint").size() == qsizetype(places.size()) - 1,
                qPrintable(all.join('\n')));
        }
    }

    /** No position was near enough to the first place, the prompt for the second one doesn't come too early */
    void waypointThatWasPassedIsAnnouncedOnce() {
        const SyntheticMap m = openStreets(
            "passed.txt", {{"street_3_city", "Main", {{0, 0}, {0, 992}}},
                           {"street_3_city", "Main", {{0, 992}, {0, 1000}}},
                           {"street_3_city", "Main", {{0, 1000}, {0, 3000}}},
                           {"street_3_city", "Side", {{0, 992}, {50, 992}}},
                           {"street_3_city", "Side", {{0, 1000}, {50, 1000}}}});
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        QStringList prompts;
        connect(&nav, &Navigation::announceRequested, &nav, [&](const QString &text) { prompts << text; });
        nav.setRouter(&router);
        /* the street of the position is known, the last one before the place never is */
        const auto drive = [&](double y) {
            TrackingUpdate update;
            update.validity = TrackingValidity::Valid;
            update.snappedMapCoord = at(0, y);
            update.streetDirection = 1;
            MapCursor cursor(m.mapset.maps());
            while (MapItem *item = cursor.next()) {
                const std::span<const Point2i> coords = item->coords();
                if (item->text(attr_street_name) == "Main" && coords.front().y <= update.snappedMapCoord.y &&
                    coords.back().y >= update.snappedMapCoord.y)
                    update.matchedItem = item->ref();
            }
            router.setPositionFromTracking(update, false);
        };
        drive(20);
        router.setDestinations(
            {{at(0, 1000), projection_mg, {}}, {at(0, 1700), projection_mg, {}}, {at(0, 2500), projection_mg, {}}},
            false);
        int second = 0;
        for (double y = 860; y < 1100; y += 14) {
            nav.setSpeed(50, Navigation::Time(1000 * second++));
            drive(y);
        }
        QCOMPARE(router.destinationReached(), 1); /* the program would remove it now */
        QCOMPARE(prompts.filter("You have reached your waypoint").size(), 1);
    }

    /** Who speaks has to know which prompts are still of use */
    void promptsBelongToTheirManeuver() {
        std::vector<Way> ways = longRoad("street_3_city", 1500);
        ways.push_back({"street_3_city", "Last Street", {{500, 1500}, {500, 2500}}});
        ways.push_back({"street_3_city", "Other", {{500, 1500}, {900, 1500}}});
        const SyntheticMap m = openStreets("belong.txt", ways);
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        SimulatedDrive drive(router, nav);
        nav.setRouter(&router);
        struct Request {
            QString text;
            PromptInfo info;
        };
        std::vector<Request> requests;
        QList<quint64> places, outdated;
        QList<bool> sameTrips;
        connect(&nav, &Navigation::announceRequested, &nav, [&](const QString &text, const PromptInfo &info) {
            requests.push_back({text, info});
        });
        connect(&nav, &Navigation::placeAhead, &nav, [&](quint64 place) {
            if (places.isEmpty() || places.last() != place) places << place;
        });
        connect(&nav, &Navigation::promptsOutdated, &nav, [&](quint64 except, bool isSameTrip) {
            outdated << except;
            sameTrips << isSameTrip;
        });

        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(500, 2400), projection_mg, {}}, false);
        outdated.clear();
        drive.run(1200);
        QCOMPARE(places.size(), 1);
        QVERIFY(!requests.empty());

        /* another calculation finds the same way: the driver isn't told again, so the prompt has to stay */
        router.setOptions({RoadKind::Toll}, false);
        QVERIFY(!outdated.isEmpty());
        QCOMPARE(outdated.last(), places.first());
        QVERIFY(sameTrips.last());
        drive.run();
        /* two turns and the arrival */
        QCOMPARE(places.size(), 3);
        QCOMPARE(QSet<quint64>(places.begin(), places.end()).size(), 3);
        PromptUrgency last = PromptUrgency::Notice;
        quint64 place = 0;
        for (const Request &request : requests) {
            const PromptInfo &info = request.info;
            QVERIFY2(places.contains(info.place), qPrintable(request.text));
            if (std::exchange(place, info.place) == info.place) QVERIFY(info.urgency >= last);
            last = info.urgency;
            const bool isArrival = request.text == "You have reached your destination";
            QCOMPARE(info.isArrival, isArrival);
            QCOMPARE(info.urgency == PromptUrgency::Now, !request.text.startsWith("In "));
            if (isArrival)
                QVERIFY(info.timeLeft == PromptInfo::unlimited);
            else if (info.timeLeft != PromptInfo::unlimited)
                QVERIFY(info.timeLeft > PromptBuilder::duration(request.text));
        }
        QVERIFY(requests.back().info.isArrival);

        outdated.clear();
        router.setDestinations({}, false);
        QVERIFY(!outdated.isEmpty());
        QCOMPARE(outdated.count(0), outdated.size());
        QVERIFY(!sameTrips.last());

        /* how far away the route begins stays true if there is another one to the same place */
        requests.clear();
        router.setPosition(at(400, 100), projection_mg, false);
        router.setDestination({at(500, 2400), projection_mg, {}}, false);
        QVERIFY(!sameTrips.last());
        router.setOptions({}, false);
        QVERIFY(sameTrips.last());
        router.setPosition(at(400, 101), projection_mg, false);
        QCOMPARE(requests.size(), std::size_t(1));
        QCOMPARE(requests.front().text, "The route begins 400 meters from here");
        QVERIFY(requests.front().info.isAboutTrip);
    }

    /** A voice that needs time to make the sound has it already when a prompt is due, without making much for nothing
     */
    /** A place on the way is only told if there is time for it between the turns, see DriverAlerts */
    void alertsWaitForTheTurns() {
        const SyntheticMap m = openStreets("alerts.txt", longRoad("street_3_city"));
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        QSignalSpy prompts(&nav, &Navigation::announceRequested);
        nav.setRouter(&router);
        router.setPosition(at(0, 10), projection_mg, false);
        router.setDestination({at(400, 3000), projection_mg, {}}, false);
        int second = 0;
        const auto drive = [&](double y, double speed, int seconds = 1) {
            second += seconds;
            nav.setSpeed(speed, Navigation::Time(1000 * second));
            router.setPosition(at(0, y), projection_mg, false);
        };
        const auto alert = [](int distance) {
            return DriverAlert{.kind = AlertKind::LevelCrossing, .number = 1, .distance = distance};
        };
        const auto told = [&] { return prompts.isEmpty() ? QString() : prompts.last()[0].toString(); };
        for (int y = 1000; y < 1100; y += 10) drive(y, 36);
        prompts.clear();

        /* nothing else is due for a long time */
        QVERIFY(nav.announceAlert(alert(150)));
        QCOMPARE(prompts.size(), 1);
        QCOMPARE(told(), "Level crossing in 150 meters");
        QCOMPARE(prompts.last()[1].value<PromptInfo>().urgency, PromptUrgency::Notice);
        /* somebody is speaking */
        QVERIFY(!nav.announceAlert(alert(140)));
        QCOMPARE(prompts.size(), 1);
        drive(1200, 36, 10);
        QVERIFY(nav.announceAlert(alert(140)));
        QCOMPARE(prompts.size(), 2);

        /* the turn is told 200 m before it, so there is no time for something else just before */
        drive(2300, 36, 60);
        drive(2550, 36, 20);
        prompts.clear();
        const std::optional<Maneuver> next = nav.nextManeuver();
        QVERIFY(next);
        const double soon = 3000 - next->announceAt.level1 - 20;
        drive(soon, 36, 20);
        prompts.clear();
        QVERIFY(!nav.announceAlert(alert(150)));
        QVERIFY(prompts.isEmpty());
        /* the turn itself comes first, also if both are due */
        drive(soon + 40, 36, 4);
        QCOMPARE(prompts.size(), 1);
        QVERIFY2(told().contains("turn right"), qPrintable(told()));
        QVERIFY(!nav.announceAlert(alert(110)));
        QCOMPARE(prompts.size(), 1);

        /* it isn't told if the vehicle would be there before the end of the sentence, and nobody asks for it again */
        drive(soon + 100, 36, 10);
        prompts.clear();
        QVERIFY(nav.announceAlert(alert(20)));
        QVERIFY(prompts.isEmpty());
        /* a school only has a sign, and who stands needs nothing */
        QVERIFY(nav.announceAlert({.kind = AlertKind::School, .number = 2, .distance = 150}));
        QVERIFY(prompts.isEmpty());
        drive(soon + 100, 0, 60);
        QVERIFY(!nav.announceAlert(alert(150)));
        QVERIFY(prompts.isEmpty());

        /* without a route there is nothing to wait for */
        router.setDestinations({}, false);
        drive(soon + 110, 36, 10);
        prompts.clear();
        QVERIFY(nav.announceAlert(alert(150)));
        QCOMPARE(prompts.size(), 1);
    }

    void promptsAreExpected() {
        const auto way = [](const char *type, const char *name, std::vector<std::pair<double, double>> points) {
            return Way{type, name, points};
        };
        const SyntheticMap m = openStreets(
            "expected.txt", {way("street_4_land", "Long Road", {{0, 0}, {0, 4000}}),
                             way("street_4_land", "Other", {{0, 4000}, {0, 4500}}),
                             way("street_3_city", "Turn Street", {{0, 4000}, {1500, 4000}}),
                             way("street_3_city", "Other", {{1500, 4000}, {1900, 4000}}),
                             way("street_2_city", "Short Street", {{1500, 4000}, {1500, 4080}}),
                             way("street_2_city", "Other", {{1500, 4080}, {1500, 4500}}),
                             way("street_2_city", "Last Street", {{1500, 4080}, {3000, 4080}})});
        QVERIFY(m.map);
        for (const double speed : {40., 80.}) {
            Router router;
            router.setMaps(m.mapset);
            router.setProfile(profile("car"));
            Navigation nav;
            SimulatedDrive drive(router, nav);
            drive.speedLimit = [&](double) { return speed; };
            drive.slowPlaces = {{4000, 25}, {5500, 20}, {5580, 20}};
            nav.setRouter(&router);
            QHash<QString, double> expected; /* since when, in seconds */
            connect(&nav, &Navigation::promptsExpected, &nav, [&](const QStringList &texts) {
                for (const QString &text : texts)
                    if (!expected.contains(text)) expected[text] = drive.time();
            });
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestination({at(2900, 4080), projection_mg, {}}, false);
            drive.run();
            QCOMPARE_GE(drive.prompts.size(), std::size_t(9));
            /* nobody knows it before the vehicle drives */
            for (std::size_t i = 1; i < drive.prompts.size(); i++) {
                const SimulatedDrive::Prompt &prompt = drive.prompts[i];
                QVERIFY2(expected.contains(prompt.text), qPrintable(prompt.text));
                QVERIFY2(prompt.time - expected[prompt.text] >= 2, qPrintable(prompt.text));
            }
            QCOMPARE_LE(expected.size(), 2 * static_cast<qsizetype>(drive.prompts.size()));
        }
    }

    /** The maneuvers are the same everywhere on a street, also at its very end */
    void noManeuverAtTheEndOfAStreet() {
        const SyntheticMap m = openTextMap(
            "straight.txt",
            "type=street_3_city street_name=\"West Road\"\n11.5000 48.1000\n11.5050 48.1000\n"
            "type=street_3_city street_name=\"East Road\"\n11.5050 48.1000\n11.5100 48.1000\n"
            "type=street_3_city street_name=\"Side Street\"\n11.5050 48.1000\n11.5050 48.1050\n");
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1000, 11.5010), projection_mg, false);
        router.setDestination({makePoint(48.1000, 11.5090), projection_mg, {}}, false);
        const int length = nav.maneuvers().last().distance;
        QCOMPARE(length, router.result()->totalDistance);

        for (const double lng : {11.5010, 11.5030, 11.5050, 11.5070}) {
            router.setPosition(makePoint(48.1000, lng), projection_mg, false);
            const QList<Maneuver> list = nav.maneuvers();
            QCOMPARE(list.size(), 1);
            QCOMPARE(list[0].action, ManeuverAction::Arrive);
            QCOMPARE(list[0].distance, router.state().progress.remainingDistance);
            QCOMPARE(list[0].duration, router.state().progress.remainingTime);
        }
        QVERIFY(nav.maneuvers().last().distance < length / 2);
    }

    /** The way out of a roundabout is a part of the maneuver at its entry, except for those who are already inside */
    void showsTheExitInsideOfARoundabout() {
        const QByteArray roundabout =
            "type=street_3_city flags=" + QByteArray::number(AF_ALL | AF_ONEWAY | AF_ROUNDABOUT);
        const SyntheticMap m = openTextMap(
            "inside.txt",
            "type=street_3_city street_name=\"South Road\"\n11.5050 48.1010\n11.5050 48.1040\n"
            "type=street_3_city street_name=\"East Road\"\n11.5060 48.1050\n11.5090 48.1050\n"
            "type=street_3_city street_name=\"North Road\"\n11.5050 48.1060\n11.5050 48.1090\n" +
                roundabout + "\n11.5050 48.1040\n11.5060 48.1050\n" + roundabout +
                "\n11.5060 48.1050\n11.5050 48.1060\n" + roundabout + "\n11.5050 48.1060\n11.5050 48.1040\n");
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        QSignalSpy prompts(&nav, &Navigation::announceRequested);
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1015, 11.5050), projection_mg, false);
        router.setDestination({makePoint(48.1085, 11.5050), projection_mg, {}}, false);

        const auto actions = [&] {
            QList<ManeuverAction> ret;
            for (const Maneuver &maneuver : nav.maneuvers()) ret << maneuver.action;
            return ret;
        };
        using enum ManeuverAction;
        QCOMPARE(actions(), (QList{RoundaboutExit, Arrive}));
        const int distance = nav.nextManeuver()->distance;
        router.setPosition(makePoint(48.1030, 11.5050), projection_mg, false);
        QCOMPARE(actions(), (QList{RoundaboutExit, Arrive}));
        QCOMPARE_LT(nav.nextManeuver()->distance, distance);
        /* the map shows it as early as other maneuvers on the road before it */
        nav.setAnnounceThreshold(type_street_3_city, {100, 400, 1000});
        QCOMPARE(nav.nextManeuver()->announceAt.level1, 100);
        QCOMPARE(nav.placesAhead(*router.result(), router.state().progress).front().announceDistance, 400);
        nav.setAnnounceThreshold(type_street_3_city, {10, 50, 100});
        QCOMPARE(nav.placesAhead(*router.result(), router.state().progress).front().announceDistance, 100);
        /* that one isn't shown before, either */
        QCOMPARE(nav.placesAhead(*router.result(), router.state().progress).size(), size_t(2));
        router.setPosition(makePoint(48.1039, 11.5050), projection_mg, false);
        /* the driver knows the exit already, so the voice doesn't tell it as another turn */
        const qsizetype told = prompts.size();
        QVERIFY(prompts.last()[0].toString().startsWith("At the roundabout, take the second exit"));
        for (const auto &[lat, lng] : {std::pair(48.1045, 11.5055), std::pair(48.1055, 11.5055)}) {
            router.setPosition(makePoint(lat, lng), projection_mg, false);
            QCOMPARE(actions(), (QList{SlightRight, Arrive}));
            QCOMPARE(nav.nextManeuver()->streetName, "North Road");
            QCOMPARE(prompts.size(), told);
            QCOMPARE_GE(nav.placesAhead(*router.result(), router.state().progress).size(), size_t(2));
        }
        router.setPosition(makePoint(48.1070, 11.5050), projection_mg, false);
        QCOMPARE(actions(), QList{Arrive});
    }

    /** The view of the map comes closer there */
    void knowsThePlacesOfTheNextManeuvers() {
        const SyntheticMap m = openTextMap(
            "places.txt",
            "type=street_1_city street_name=\"First Street\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=street_1_city street_name=\"Other Street\"\n11.5100 48.1000\n11.5150 48.1000\n"
            "type=ramp\n11.5100 48.1000\n11.5100 48.1050\n11.5101 48.1100\n"
            "type=highway_land street_name_systematic=\"A 1\"\n11.5100 48.0900\n11.5101 48.1100\n"
            "type=highway_land street_name_systematic=\"A 1\"\n11.5101 48.1100\n11.5101 48.1300\n"
            "type=highway_land street_name_systematic=\"A 1\"\n11.5101 48.1300\n11.5101 48.1500\n"
            "type=ramp\n11.5101 48.1300\n11.5130 48.1320\n"
            "type=street_3_city street_name=\"Last Street\"\n11.5130 48.1320\n11.5100 48.1330\n"
            "type=street_3_city street_name=\"Last Street\"\n11.5130 48.1320\n11.5160 48.1310\n");
        QVERIFY(m.map);
        Router router;
        router.setMaps(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setAnnounceThreshold(type_highway_land, {300, 1500, 2000});
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1000, 11.5010), projection_mg, false);
        router.setDestination({makePoint(48.1311, 11.5157), projection_mg, {}}, false);

        std::vector<ManeuverPlace> expected;
        QList<ManeuverAction> actions;
        for (const Maneuver &maneuver : nav.maneuvers()) {
            actions << maneuver.action;
            /* there is nothing to decide where the ramp becomes the motorway */
            if (maneuver.action != ManeuverAction::Straight) {
                expected.push_back(
                    {maneuver.position, router.result()->totalDistance - maneuver.distanceTo,
                     maneuver.announceAt.level1});
            }
        }
        QCOMPARE(actions.size(), 5);
        QCOMPARE(expected.size(), size_t(4));
        const auto places = [&] {
            const RouteState state = router.state();
            return nav.placesAhead(*state.route, state.progress);
        };
        QCOMPARE(places(), expected);
        QCOMPARE(expected[0].position, makePoint(48.1000, 11.5100));
        QCOMPARE(expected[0].announceDistance, 100);
        QCOMPARE(expected[1].announceDistance, 1500);
        QCOMPARE(expected[3].remainingDistance, 0);
        /* the distance to a place is the difference to the one of the vehicle */
        QCOMPARE(
            router.state().progress.remainingDistance - expected[0].remainingDistance, nav.nextManeuver()->distance);

        /* the shown vehicle may still be before a maneuver that was passed by the last position */
        router.setPosition(makePoint(48.1005, 11.5100), projection_mg, false);
        QCOMPARE(nav.maneuvers().size(), 4);
        QCOMPARE(places(), expected);
        router.setPosition(makePoint(48.1015, 11.5100), projection_mg, false);
        expected.erase(expected.begin());
        QCOMPARE(places(), expected);
    }

    /** The maneuvers belong to the route. A position only changes the distances, and leaves the ones behind it out. */
    void countsDownTheDistances() {
        const auto map = std::make_shared<const RoadMap>(50);
        Router router;
        router.setMaps(MapCollection({Map(map, {})}));
        router.setProfile(profile("car"));
        const PointList road = roadOf(map);
        router.setPosition(road.front(), projection_mg, false);
        router.setDestination({road.back(), projection_mg, {}}, false);

        /* also if the route is older than the navigation */
        Navigation nav;
        nav.setRouter(&router);
        QCOMPARE(nav.status(), NavigationStatus::Routing);
        QSignalSpy changed(&nav, &Navigation::maneuversChanged);
        QSignalSpy next(&nav, &Navigation::nextManeuverChanged);
        const QList<Maneuver> all = nav.maneuvers();
        QCOMPARE(all.size(), 5); /* four crossings and the arrival */
        QCOMPARE(all.last().distance, router.result()->totalDistance);

        int positions = 0;
        for (std::size_t i = 1; i < road.size(); i += 3) {
            router.setPosition(road[i], projection_mg, false);
            positions++;
            const RouteProgress progress = router.state().progress;
            const int driven = router.result()->totalDistance - progress.remainingDistance;
            const int time = router.result()->totalTime - progress.remainingTime;
            const QList<Maneuver> ahead = nav.maneuvers();
            QVERIFY(!ahead.isEmpty());
            for (qsizetype j = 0; j < ahead.size(); j++) {
                const Maneuver &old = all[all.size() - ahead.size() + j];
                QCOMPARE(ahead[j].position, old.position);
                QCOMPARE(ahead[j].distance, old.distance - driven);
                QCOMPARE(ahead[j].duration, old.duration - time);
                QCOMPARE(ahead[j].announceAt, nav.announceThreshold(type_street_3_city));
            }
            /* everything that was left out is behind the vehicle */
            for (qsizetype j = 0; j < all.size() - ahead.size(); j++) QCOMPARE_LE(all[j].distance, driven);
            QCOMPARE_GE(ahead.first().distance, 0);
            QCOMPARE(nav.nextManeuver(), ahead.first());
            QCOMPARE(next.last().first().value<Maneuver>(), ahead.first());
            QCOMPARE(nav.maneuvers(2), ahead.first(std::min(ahead.size(), qsizetype{2})));
        }
        QCOMPARE(nav.maneuvers().size(), 1);
        QCOMPARE(next.size(), positions);
        QCOMPARE(changed.size(), 0);

        router.setDestinations({}, false);
        QCOMPARE(nav.maneuvers(), QList<Maneuver>());
        QCOMPARE_GT(changed.size(), 0);
    }

    /** What a position costs doesn't depend on the length of the route, and the map isn't read for it */
    void costsTheSameOnLongRoutes() {
        const auto cost = [&](int segments) -> std::optional<Allocations::Count> {
            const auto map = std::make_shared<const RoadMap>(segments);
            Router router;
            router.setMaps(MapCollection({Map(map, {})}));
            router.setProfile(profile("car"));
            Navigation nav;
            nav.setRouter(&router);
            const PointList road = roadOf(map);
            router.setPosition(road.front(), projection_mg, false);
            router.setDestination({road.back(), projection_mg, {}}, false);
            if (router.result()->segments.size() != static_cast<std::size_t>(segments)) return std::nullopt;
            if (map->found() != segments) return std::nullopt; /* once for the names of the route */

            const bool counted = Allocations::start();
            for (std::size_t i = 1; i < 45; i++) router.setPosition(road[i], projection_mg, false);
            const Allocations::Count count = counted ? Allocations::stop() : Allocations::Count();
            /* two crossings were passed */
            if (map->found() != segments || nav.maneuvers().size() != segments / 10 - 2) return std::nullopt;
            return count;
        };
        const std::optional<Allocations::Count> shortRoute = cost(50), longRoute = cost(5000);
        QVERIFY(shortRoute);
        QVERIFY(longRoute);
        QCOMPARE(longRoute->calls, shortRoute->calls);
        QCOMPARE(longRoute->bytes, shortRoute->bytes);
    }

    /** Load navit.json announce config and verify upstream bicycle/pedestrian thresholds */
    void loadsNavitJsonAnnounceThresholds() {
        NavitConfig cfg;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", cfg, &error), qPrintable(error));

        Navigation nav;
        nav.loadConfig(cfg.navigation);
        QCOMPARE(nav.announceThreshold(type_cycleway), (AnnounceThreshold{30, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_footway), (AnnounceThreshold{15, 50, 100}));
        QCOMPARE(nav.announceThreshold(type_path), (AnnounceThreshold{20, 75, 150}));
        QCOMPARE(nav.announceThreshold(type_steps), (AnnounceThreshold{10, 30, 50}));
        QCOMPARE(nav.announceThreshold(type_roundabout), (AnnounceThreshold{25, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_ferry), (AnnounceThreshold{50, 200, 500}));
        QCOMPARE(nav.announceThreshold(type_highway_land), (AnnounceThreshold{300, 1000, 2000}));
        QCOMPARE(nav.announceThreshold(type_street_n_lanes), (AnnounceThreshold{100, 500, 1000}));
        /* the same as without a configuration */
        const Navigation defaults;
        for (const NavitAnnounceConfig &announce : cfg.navigation.announce) {
            for (const QString &name : announce.type.split(',')) {
                const ItemType type = ItemType::fromName(name.toLatin1().constData());
                QVERIFY2(nav.announceThreshold(type) == defaults.announceThreshold(type), qPrintable(name));
            }
        }
        QCOMPARE(nav.announceTimes(), AnnounceTimes());
    }

    /** Distance formatting for metric and imperial units */
    void distanceFormatting() {
        QCOMPARE(Navigation::formatDistance(35, false), QStringLiteral("35 m"));
        QCOMPARE(Navigation::formatDistance(154, false), QStringLiteral("150 m"));
        QCOMPARE(Navigation::formatDistance(420, false), QStringLiteral("400 m"));
        QCOMPARE(Navigation::formatDistance(1500, false), QStringLiteral("1.5 km"));
        QCOMPARE(Navigation::formatDistance(12400, false), QStringLiteral("12 km"));
        QVERIFY(Navigation::formatDistance(100, true).contains(QStringLiteral("ft")));
        QVERIFY(Navigation::formatDistance(3219, true).contains(QStringLiteral("2.0 mi")));
    }
};

QTEST_MAIN(TestNavigation)
#include "testNavigation.moc"
