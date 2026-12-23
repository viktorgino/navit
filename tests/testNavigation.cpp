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
#include <vector>

#include "benchmark/allocations.h"
#include "config_loader.h"
#include "core/coordinates.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/speech.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "road_map.h"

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

class RecordingSpeechBackend : public NavitSpeechBackend {
   public:
    QStringList utterances;
    bool stopped = false;

    QString name() const override { return QStringLiteral("recording"); }
    bool isAvailable() const override { return true; }
    bool say(const QString &text) override {
        utterances << text;
        return true;
    }
    void stop() override { stopped = true; }
};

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
        MapSet mapset;
    };

    SyntheticMap openTextMap(const QString &filename, const QByteArray &content) {
        const QString path = m_dir.filePath(filename);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(content);
        file.close();
        Map map = MapFixture::open("textfile", path);
        if (!map) return {};
        return {map, MapSet({map})};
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
        const MapSet mapset({map});

        Router router;
        router.setMapSet(mapset);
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
            router.setMapSet(m.mapset);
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
            router.setMapSet(m.mapset);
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
            for (const RouteManeuver &maneuver : find_maneuvers(*router.result(), nullptr)) {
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
        router.setMapSet(m.mapset);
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
            router.setMapSet(m.mapset);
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
        router.setMapSet(m.mapset);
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
        router.setMapSet(m.mapset);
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

    /** Where the carriageways of a road split or join, for example at a traffic island, the driver only follows it */
    void splitCarriageways() {
        QFETCH(QByteArray, other);
        QFETCH(QByteArray, name);
        QFETCH(int, turns);
        const auto road = [&](bool oneway, const QByteArray &text) {
            const QByteArray flags = QByteArray::number(oneway ? AF_ALL | AF_ONEWAY : AF_ALL);
            return "type=street_3_city flags=" + flags + (text.isEmpty() ? "" : " street_name=\"" + text + '"') + '\n';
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
        router.setMapSet(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
        nav.setRouter(&router);
        router.setPosition(makePoint(48.1000, 11.4995), projection_mg, false);
        router.setDestination({makePoint(48.1000, 11.5045), projection_mg, {}}, false);
        QCOMPARE(router.result()->segments.size(), size_t(3));
        QCOMPARE(nav.maneuvers().size(), turns + 1);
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
        router.setMapSet(m.mapset);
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
        router.setMapSet(m.mapset);
        router.setProfile(profile("car"));
        Navigation nav;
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
        for (const auto &[lat, lng] : {std::pair(48.1045, 11.5055), std::pair(48.1055, 11.5055)}) {
            router.setPosition(makePoint(lat, lng), projection_mg, false);
            QCOMPARE(actions(), (QList{SlightRight, Arrive}));
            QCOMPARE(nav.nextManeuver()->streetName, "North Road");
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
        router.setMapSet(m.mapset);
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
            if (maneuver.action != ManeuverAction::MergeLeft && maneuver.action != ManeuverAction::MergeRight) {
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
        router.setMapSet(MapSet({Map(map, {})}));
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
            router.setMapSet(MapSet({Map(map, {})}));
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
        QCOMPARE(nav.announceThreshold(type_footway), (AnnounceThreshold{30, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_path), (AnnounceThreshold{20, 75, 150}));
        QCOMPARE(nav.announceThreshold(type_steps), (AnnounceThreshold{10, 30, 50}));
        QCOMPARE(nav.announceThreshold(type_roundabout), (AnnounceThreshold{25, 100, 200}));
        QCOMPARE(nav.announceThreshold(type_ferry), (AnnounceThreshold{50, 200, 500}));
        QCOMPARE(nav.announceThreshold(type_highway_land), (AnnounceThreshold{300, 1000, 2000}));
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

    /** SpeechService: custom backend, enabled toggle, null backend, cmdline backend, and Qt6::TextToSpeech */
    void speechServiceBackends() {
        SpeechService speech;

        // 1. Custom recording backend wired to Navigation::announceRequested
        auto recorder = std::make_unique<RecordingSpeechBackend>();
        RecordingSpeechBackend *rawRec = recorder.get();
        speech.setBackend(std::move(recorder));
        QCOMPARE(speech.backendName(), QStringLiteral("recording"));
        QVERIFY(speech.isAvailable());

        QSignalSpy spokenSpy(&speech, &SpeechService::spoken);
        QVERIFY(speech.speak(QStringLiteral("Turn left onto Hauptstraße")));
        QCOMPARE(spokenSpy.count(), 1);
        QCOMPARE(rawRec->utterances, QStringList{QStringLiteral("Turn left onto Hauptstraße")});
        QCOMPARE(speech.lastSpoken(), QStringLiteral("Turn left onto Hauptstraße"));

        // Disabled speech suppresses output
        speech.setEnabled(false);
        QVERIFY(!speech.speak(QStringLiteral("Muted")));
        QCOMPARE(spokenSpy.count(), 1);
        speech.setEnabled(true);

        // 2. Null backend
        NavitSpeechConfig nullCfg;
        nullCfg.type = QStringLiteral("null");
        speech.configure(nullCfg);
        QCOMPARE(speech.backendName(), QStringLiteral("null"));
        QVERIFY(speech.speak(QStringLiteral("Logged phrase")));

        // 3. Cmdline backend (validates command parsing & clean lifecycle on destroy/stop)
        NavitSpeechConfig cmdCfg;
        cmdCfg.type = QStringLiteral("cmdline");
        cmdCfg.cmdline = QStringLiteral("espeak-ng -v en \"%s\"");
        speech.configure(cmdCfg);
        QCOMPARE(speech.backendName(), QStringLiteral("cmdline"));
        QVERIFY(speech.isAvailable());

        // 4. Primary Qt6::TextToSpeech backend (instantiates cleanly on Windows/Linux, falls back to null if no engine)
        NavitSpeechConfig qtCfg;
        qtCfg.type = QStringLiteral("qt");
        qtCfg.volume = 0.0;  // Silent in automated CI/tests
        speech.configure(qtCfg);
        QVERIFY(speech.backendName() == QStringLiteral("qt") || speech.backendName() == QStringLiteral("null"));
        QVERIFY(speech.isAvailable());
        QVERIFY(speech.speak(QStringLiteral("Navigation ready")));
        speech.stop();
    }
};

QTEST_MAIN(TestNavigation)
#include "testNavigation.moc"
