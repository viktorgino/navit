#include <QDir>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

#include "NavitRoutingPlugin.h"
#include "config_loader.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/plugin_registry.h"
#include "core/region_package.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#ifdef NAVIT_ENABLE_TRAFFIC
#include "core/traffic.h"
#endif
#include "core/vehicle_profile.h"
#include "map_fixture.h"
#include "package_folder.h"
#include "tracking_ways.h"

/**
 * The streets in the data for routes of a package: what they are, and how the position and the traffic use them
 *
 * All of them are in data/routing/streets.osm, which has a drawing.
 */
class TestStreetDriver : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    VehicleProfile m_profile, m_bike;

    /** The area of the package has all streets but the ferry, and the west end of High Street isn't in it */
    static PackageFolder folder(qint64 build = 2026110101) {
        PackageFolder ret("xx-sea", "Sea", build);
        ret.set(
            "area", PackageFolder::area(
                        {{-30.025, 45.05}, {-29.95, 45.05}, {-29.95, 45.18}, {-30.025, 45.18}, {-30.025, 45.05}}));
        return ret;
    }
    MapCollection open(const PackageFolder &package, const QString &name = "sea") const {
        const QString path = m_dir.filePath(name);
        if (!QDir(path).exists() && !package.write(path)) return MapCollection();
        return MapCollection::open({{.type = "package", .path = path}});
    }
    MapCollection sea() const { return open(folder()); }

    /** A map of the same place that isn't a package. High Street goes further to the west there. */
    Map otherMap() const {
        const QString path = m_dir.filePath("other.txt");
        if (!QFile::exists(path) &&
            !VectorMap::Archive::writeFile(
                path, "type=street_4_city street_name=\"Other Street\"\n-30.0600 45.1500\n-30.0100 45.1500\n"))
            return {};
        return MapFixture::open("textfile", path);
    }

    static Point2i at(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

    struct Street {
        ItemType type;
        int flags = 0, speed_limit = 0, lanes = 0, bridge = 0, layer = 0;
        QString name, numbers;
        PointList line;
    };
    static std::vector<Street> streets(
        const std::vector<Map> &maps, const std::optional<CoordRect> &area = std::nullopt) {
        std::vector<Street> ret;
        MapCursor cursor(maps, {.area = area});
        while (MapItem *item = cursor.next()) {
            const std::span<const Point2i> line = item->coords();
            ret.push_back(
                {item->type(), item->number(attr_flags).value_or(-1), item->number(attr_maxspeed).value_or(0),
                 item->number(attr_street_lanes).value_or(0), item->number(attr_street_bridge).value_or(0),
                 item->number(attr_street_layer).value_or(0), item->text(attr_street_name),
                 item->text(attr_street_name_systematic), PointList(line.begin(), line.end())});
        }
        return ret;
    }

    /** Drives with a position each second, only as far as the test needs it */
    struct Car {
        Tracking tracking{tracking_way()};
        qint64 seconds = 1'700'000'000;

        Car(const VehicleProfile &profile, const MapCollection &maps) {
            tracking.setProfile(&profile);
            tracking.setMaps(maps);
        }
        const TrackingUpdate &drive(double lat, double lng, double direction = 90, double speed = 50) {
            seconds += 10; /* enough time to get there */
            tracking.update(
                {.coord = {lat, lng}, .speed = speed, .direction = direction, .valid = true, .timestampSecs = seconds});
            return tracking.current();
        }
        QString name() const {
            const TrackingUpdate &now = tracking.current();
            return now.matchedItem ? now.streetName + '/' + now.streetNameSystematic : QString("none");
        }
    };

    /** A backend that has one street as route, and remembers what it was asked */
    class OneStreet : public RoutingBackend {
       public:
        OneStreet(Map map, ItemRef street) : m_map(std::move(map)), m_street(street) {}
        RouteRequest request; /**< The last one */

        bool covers(std::span<const GeoCoord>) const override { return m_map.isEnabled(); }
        bool hasProfile(const VehicleProfile &) const override { return true; }
        Answer calculate(const Task &task, const std::atomic<bool> *) override {
            request = task.request;
            Answer ret;
            ret.route.status = RouteStatus::Done;
            ret.route.maps = {m_map};
            ret.route.startPos = request.start.point;
            ret.route.waypoints = request.waypoints;
            RouteSegment segment;
            segment.item = m_street;
            segment.coords = request.points();
            segment.length = static_cast<int>(map_distance(projection_mg, segment.coords[0], segment.coords[1]));
            segment.speed = 50;
            segment.duration = segment.routeCost = travel_time(segment.length, segment.speed, 0);
            ret.route.segments = {segment};
            ret.route.finalize();
            return ret;
        }

       private:
        Map m_map;
        ItemRef m_street;
    };

   private slots:
    void initTestCase_data() { add_tracking_ways(); }

    void initTestCase() {
        qputenv("LC_ALL", "C");
        QVERIFY(m_dir.isValid() && MapFixture::init());
        QVERIFY(PluginRegistry::instance().add("routing_valhalla"));
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        for (const VehicleProfile &profile : VehicleProfile::fromConfig(config)) {
            if (profile.name == "car") m_profile = profile;
            if (profile.name == "bike") m_bike = profile;
        }
        QVERIFY(!m_profile.roads.empty() && !m_bike.roads.empty());
    }

#pragma region Streets

    void hasAllKinds_data() {
        QTest::addColumn<QString>("name"); /* or its number */
        QTest::addColumn<QString>("numbers");
        QTest::addColumn<QStringList>("types"); /* of its parts */
        QTest::addColumn<int>("flags");
        QTest::addColumn<int>("speed_limit"); /* of the first part */
        constexpr int seen = AF_SPEED_LIMIT;
        QTest::newRow("motorway") << "" << "M4" << QStringList{"highway_land", "highway_land", "highway_land"}
                                  << (AF_ONEWAY | seen) << 113;
        /* its number in Europe isn't on the signs, but somewhere else it is */
        QTest::newRow("numbers of Europe") << "" << "E 6;E 20;55" << QStringList{"street_n_lanes"} << 0 << 0;
        QTest::newRow("exit") << "" << "" << QStringList{"ramp"} << AF_ONEWAY << 0;
        QTest::newRow("tunnel") << "" << "A4232" << QStringList{"street_n_lanes"} << (AF_UNDERGROUND | seen) << 50;
        QTest::newRow("only a number") << "" << "B4265" << QStringList{"street_3_land"} << 0 << 0;
        QTest::newRow("roundabout") << "" << "A48" << QStringList{"street_4_land", "street_4_land"}
                                    << (AF_ONEWAY | AF_ROUNDABOUT) << 0;
        QTest::newRow("street with a limit")
            << "High Street" << "A48" << QStringList{"street_4_city", "street_4_city"} << -1 << 48;
        QTest::newRow("bridge") << "High Street" << "A48;B4487" << QStringList{"street_4_city"} << seen << 48;
        QTest::newRow("against its line") << "Water Lane" << "" << QStringList{"street_1_city"} << AF_ONEWAYREV << 0;
        QTest::newRow("gravel") << "Old Lane" << "" << QStringList{"street_1_city"} << AF_UNPAVED << 0;
        QTest::newRow("track") << "Field Track" << "" << QStringList{"track_gravelled"} << AF_UNPAVED << 0;
        QTest::newRow("ferry") << "Sea Link" << "" << QStringList{"ferry"} << 0 << 0;
        /* no vehicle can use it */
        QTest::newRow("closed") << "Closed Road" << "" << QStringList{} << -1 << 0;
        QTest::newRow("for pedestrians") << "Pier Walk" << "" << QStringList{} << -1 << 0;
    }
    void hasAllKinds() {
        QFETCH(QString, name);
        QFETCH(QString, numbers);
        QFETCH(int, flags);
        constexpr int seen = AF_ONEWAY | AF_ONEWAYREV | AF_ROUNDABOUT | AF_SPEED_LIMIT | AF_UNDERGROUND | AF_UNPAVED;
        QStringList types;
        int speed_limit = 0;
        for (const Street &street : streets(sea().maps(MapUse::Streets))) {
            if (street.name != name || street.numbers != numbers) continue;
            types << street.type.name();
            if (flags >= 0) QCOMPARE(street.flags & seen, flags);
            QVERIFY(street.flags & AF_CAR);
            QCOMPARE(street.bridge, numbers == "A48;B4487" ? 1 : 0);
            QCOMPARE(street.layer, numbers == "A48;B4487" ? 1 : numbers == "A4232" ? -1 : 0);
            QCOMPARE(street.lanes, numbers == "M4" ? 3 : street.speed_limit == 48 && !street.bridge ? 2 : 1);
            speed_limit = std::max(speed_limit, street.speed_limit);
        }
        QTEST(types, "types");
        QTEST(speed_limit, "speed_limit");
    }

    /** The line of a one-way street tells where it leads to */
    void hasTheDirection() {
        const MapCollection maps = sea();
        int lanes_to_east = 0, lanes_to_west = 0;
        for (const Street &street : streets(maps.maps(MapUse::Streets))) {
            const bool to_east = street.line.back().x > street.line.front().x;
            if (street.numbers == "M4") (to_east ? lanes_to_east : lanes_to_west)++;
            if (street.name == "Water Lane") QVERIFY(to_east); /* and the cars go to the west */
        }
        QCOMPARE(lanes_to_east, 2);
        QCOMPARE(lanes_to_west, 1);
    }

    /** One street, no matter from which side it is seen. It is in one of the tiles, and the way back in the other. */
    void crossesTheBorderOfTiles() {
        const std::vector<Map> maps = sea().maps(MapUse::Streets);
        for (const double lng : {-30.008, -30.002, -29.997}) {
            const Point2i place = at(45.1705, lng);
            std::vector<Street> found =
                streets(maps, CoordRect{place.x - 200, place.y - 200, place.x + 200, place.y + 200});
            /* there can be others that are a bit outside */
            std::erase_if(found, [](const Street &street) { return street.name != "Old Lane"; });
            QCOMPARE(found.size(), std::size_t(1));
            QCOMPARE(found[0].line.size(), std::size_t(3));
            QVERIFY(map_distance(projection_mg, found[0].line.front(), at(45.17, -30.01)) < 1);
            QVERIFY(map_distance(projection_mg, found[0].line.back(), at(45.17, -29.995)) < 1);
        }
    }

#pragma endregion
#pragma region Package

    /** The user has one map, and one switch for it */
    void isOneMapWithTheTiles() {
        /* If the search is part of the program (NAVIT_STATIC_PLUGINS) the package can be used for it, but here nothing
         * else may be. So it is a package without the part for the search. */
        const MapCollection maps = open(folder().set("parts.1", QJsonValue::Undefined), "without_search");
        QCOMPARE(maps.all().size(), std::size_t(1));
        QCOMPARE(maps.problems(), QStringList());
        Map package = maps.all()[0];
        QVERIFY(package.routing());
        QCOMPARE(package.routing()->info().dataset, 20261101u);
        QCOMPARE(maps.maps(MapUse::Display), std::vector<Map>{package});
        const std::vector<Map> found = maps.maps(MapUse::Streets);
        QCOMPARE(found.size(), std::size_t(1));
        QVERIFY(found[0].id() != package.id());
        QCOMPARE(found[0].package(), package.package());
        QVERIFY(!found[0].driver().supports(MapUse::Display) && !found[0].driver().supports(MapUse::Search));
        /* our own router must not mix them with the streets of other maps */
        QVERIFY(maps.maps(MapUse::Route).empty() && maps.maps(MapUse::Search).empty());

        MapCursor cursor(found);
        const MapItem *item = cursor.next();
        while (item && cursor.item().text(attr_street_name) != "Old Lane") item = cursor.next();
        QVERIFY(item);
        QVERIFY(maps.contains(item->ref().map));
        QVERIFY(find_map(maps.all(), item->ref().map) == found[0]);
        SingleItem again(maps.all(), item->ref());
        QVERIFY(again);
        QCOMPARE(again->text(attr_street_name), "Old Lane");

        package.setActive(false);
        QVERIFY(maps.maps(MapUse::Streets).empty() && maps.maps(MapUse::Display).empty());
        package.setActive(true);
        QCOMPARE(maps.maps(MapUse::Streets), found);
    }

    /** The map is still drawn, and the user sees what is wrong */
    void isDrawnWithoutItsStreets_data() {
        QTest::addColumn<QByteArray>("routing");
        QTest::addColumn<int>("dataset");
        QTest::addColumn<QString>("problem");
        const QByteArray right = PackageFolder().routing;
        QTest::newRow("no data") << QByteArray("index.bin").leftJustified(257, '\0') +
                                        QByteArray("ustar").leftJustified(1000, 'r')
                                 << 20261101 << "This is not a file with routing data.";
        QTest::newRow("another build") << right << 7 << "The routing data doesn't belong to this map.";
        /* the number of junctions, in the header of the first tile */
        QByteArray damaged = right;
        for (int i = 40; i < 48; i++) damaged[1536 + i] = '\xff';
        QTest::newRow("wrong sizes in a tile") << damaged << 20261101 << "The routing data is damaged.";
    }
    void isDrawnWithoutItsStreets() {
        QFETCH(QByteArray, routing);
        QFETCH(int, dataset);
        QFETCH(QString, problem);
        PackageFolder package = folder();
        package.routing = routing;
        package.set("parts.2.dataset", dataset).describeFiles();
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't use everything of the map .*Sea, routes: "));
        const MapCollection maps = open(package, QTest::currentDataTag());
        QCOMPARE(maps.problems(), QStringList("Sea, routes: " + problem));
        QCOMPARE(maps.maps().size(), std::size_t(1));
        QVERIFY(maps.maps(MapUse::Streets).empty());
        QVERIFY(!maps.all()[0].routing() && !maps.all()[0].package()->routing);
    }

    void knowsItsArea() {
        const MapCollection maps = sea();
        const RegionPackage &package = *maps.all()[0].package();
        QVERIFY(package.contains({45.1, -30}));
        QVERIFY(package.contains({45.179, -29.951}));
        QVERIFY(!package.contains({45.1, -30.026}));
        QVERIFY(!package.contains({45.19, -30}));
        QVERIFY(!package.contains({-45.1, 30}));
    }

#pragma endregion
#pragma region Position

    /** Without any other map */
    void drivesOnThePackage() {
        Car car(m_profile, sea());
        /* over the border of the tiles */
        for (double lng = -30.0095; lng < -29.9955; lng += 0.0002) {
            car.drive(lng < -30.002 ? 45.17 + (lng + 30.01) / 8 : 45.171 - (lng + 30.002) / 7, lng);
            QCOMPARE(car.name(), "Old Lane/");
            QCOMPARE_LT(car.tracking.current().offRouteDistance, 2);
        }
        /* over the bridge up to the roundabout */
        for (double lng = -30.0295; lng < -29.991; lng += 0.0002) {
            const double lat = lng < -30.01    ? 45.15
                               : lng < -30.002 ? 45.15 + (lng + 30.01) / 4
                                               : 45.152 - (lng + 30.002) / 6;
            const double heading = lng < -30.01 ? 90 : lng < -30.002 ? 71 : 103;
            const TrackingUpdate &now = car.drive(lat, lng, heading);
            QCOMPARE(now.streetName, "High Street");
            QCOMPARE(now.streetDirection, 1);
            QCOMPARE_LT(now.offRouteDistance, 2);
            /* at a junction it can be either of them */
            if (std::min(std::abs(lng + 30.02), std::abs(lng + 30.01)) < 0.0003) continue;
            QCOMPARE(now.streetNameSystematic, lng > -30.02 && lng < -30.01 ? "A48;B4487" : "A48");
            QCOMPARE(now.speedLimit, lng < -30.01 ? 48 : -1);
        }
        car.drive(45.14975, -29.98965, 135);
        QCOMPARE(car.name(), "/A48");
        QVERIFY(car.tracking.current().streetFlags & AF_ROUNDABOUT);

        car.drive(45.16, -30.005);
        QCOMPARE(car.name(), "/A4232");
        QVERIFY(car.tracking.current().inTunnel);
        QCOMPARE(car.tracking.current().speedLimit, 50);
        /* the wrong direction of the motorway is the other side of it */
        car.drive(45.1198, -30, 90);
        const auto eastwards = car.tracking.current().matchedItem;
        car.tracking.startAgain(); /* nobody can turn around there */
        car.drive(45.1192, -30.001, 270);
        QVERIFY(eastwards && car.tracking.current().matchedItem && car.tracking.current().matchedItem != eastwards);

        car.drive(45.3, -30);
        QCOMPARE(car.name(), "none");
    }

    /** The same streets in another kind of map give the same position, name and limit */
    void drivesLikeOnOtherMaps() {
        const MapCollection package = sea();
        QByteArray text;
        for (const Street &street : streets(package.maps(MapUse::Streets))) {
            text += "type=" + QByteArray(street.type.name()) + " flags=" + QByteArray::number(street.flags);
            if (street.speed_limit) text += " maxspeed=" + QByteArray::number(street.speed_limit);
            if (!street.name.isEmpty()) text += " street_name=\"" + street.name.toUtf8() + '"';
            if (!street.numbers.isEmpty()) text += " street_name_systematic=\"" + street.numbers.toUtf8() + '"';
            text += '\n';
            for (const Point2i &p : street.line) {
                for (const int value : {p.x, p.y})
                    text += (value < 0 ? "-0x" : "0x") + QByteArray::number(std::abs(value), 16) + ' ';
                text += '\n';
            }
        }
        QVERIFY(VectorMap::Archive::writeFile(m_dir.filePath("same.txt"), text));
        const MapCollection same({MapFixture::open("textfile", m_dir.filePath("same.txt"))});

        Car a(m_profile, package), b(m_profile, same);
        int found = 0;
        /* along the streets, and a bit beside them */
        for (const Street &street : streets(package.maps(MapUse::Streets))) {
            const PointList &line = street.line;
            for (std::size_t i = 1; i < line.size(); i++) {
                const int heading = bearing(line[i - 1], line[i]);
                for (int step = 1; step < 40; step++) {
                    const Point2i p{
                        line[i - 1].x + (line[i].x - line[i - 1].x) * step / 40,
                        line[i - 1].y + (line[i].y - line[i - 1].y) * step / 40 + step % 5};
                    const GeoCoord place = to_geo(projection_mg, p);
                    const TrackingUpdate &x = a.drive(place.lat, place.lng, heading),
                                         &y = b.drive(place.lat, place.lng, heading);
                    QCOMPARE(a.name(), b.name());
                    QCOMPARE(x.speedLimit, y.speedLimit);
                    QCOMPARE(x.streetFlags, y.streetFlags);
                    QCOMPARE(x.streetDirection, y.streetDirection);
                    QCOMPARE(x.snappedMapCoord, y.snappedMapCoord);
                    QCOMPARE(x.confidence, y.confidence);
                    found += x.matchedItem.has_value();
                }
            }
        }
        QVERIFY(found > 500);
    }

    /** Never the streets of both, but the ones that are right for the place */
    void choosesTheMap() {
        Map package = sea().all()[0], other = otherMap();
        QVERIFY(other);
        for (const auto &maps : {MapCollection({package, other}), MapCollection({other, package})}) {
            Car car(m_profile, maps);
            const auto candidates = [&] { return car.tracking.candidateStreetCount(); };
            car.drive(45.15, -30.0290);
            QCOMPARE(car.name(), "Other Street/");
            QCOMPARE(candidates(), std::size_t(1));
            car.drive(45.15, -30.0190);
            QCOMPARE(car.name(), "High Street/A48;B4487");

            /* at the next position */
            package.setActive(false);
            car.drive(45.15, -30.0189);
            QCOMPARE(car.name(), "Other Street/");
            package.setActive(true);
            car.drive(45.15, -30.0188);
            QCOMPARE(car.name(), "High Street/A48;B4487");

            /* neither of them has to have everything */
            car.drive(45.2, -30);
            QCOMPARE(car.name(), "Sea Link/");
        }
    }

    /** Just behind the border the package still has other streets nearby */
    void choosesTheMapAtTheBorder() {
        Car car(m_profile, MapCollection({sea().all()[0], otherMap()}));
        const auto drive = [&](double from, double to) {
            const double step = from < to ? 0.0004 : -0.0004;
            for (double lng = from; (lng < to) == (from < to); lng += step) {
                car.drive(45.15, lng, from < to ? 90 : 270);
                /* the border is at -30.025, the package is used up to 30 m behind it */
                const double border = from < to ? -30.025 : -30.02538;
                QCOMPARE(car.name(), lng < border ? "Other Street/" : lng < -30.02 ? "High Street/A48" : car.name());
                QVERIFY(car.tracking.current().matchedItem);
            }
        };
        drive(-30.0211, -30.045);
        drive(-30.0301, -30.0201);
    }

    /** The vehicle is slow there, but the noise of the receiver is on both sides of it */
    void doesNotJumpAtTheBorder() {
        for (const bool from_package : {true, false}) {
            Car car(m_profile, MapCollection({sea().all()[0], otherMap()}));
            car.drive(45.15, from_package ? -30.0240 : -30.0260, 90);
            QStringList names = {car.name()};
            for (int i = 0; i < 100; i++) {
                car.drive(45.15, -30.025 + 0.0002 * std::sin(i * 1.7), 90, 5);
                if (names.last() != car.name()) names << car.name();
            }
            QCOMPARE(
                names,
                from_package ? QStringList{"High Street/A48"} : QStringList({"Other Street/", "High Street/A48"}));
        }
    }

    /** The data for cars has no paths. A bicycle would seem to be on the next street. */
    void choosesTheMapForTheVehicle() {
        const QString path = m_dir.filePath("paths.txt");
        QVERIFY(VectorMap::Archive::writeFile(
            path, "type=cycleway street_name=\"River Path\"\n-30.0600 45.1502\n-30.0100 45.1502\n"));
        const Map paths = MapFixture::open("textfile", path);
        QVERIFY(paths);
        const Map cars = sea().all()[0];
        PackageFolder folder = this->folder();
        const Map all = open(folder.set("parts.2.profiles", QJsonArray{"car", "bicycle"}), "all").all()[0];

        double lng = -30.019;
        const auto nameFor = [&](Car &car, const VehicleProfile &profile) {
            car.tracking.setProfile(&profile);
            car.drive(45.1502, lng += 0.0002);
            return car.name();
        };
        Car car(m_bike, MapCollection({cars, paths}));
        QCOMPARE(nameFor(car, m_bike), "River Path/");
        QCOMPARE(nameFor(car, m_profile), "High Street/A48;B4487");
        QCOMPARE(nameFor(car, m_bike), "River Path/");
        car.tracking.setMaps(MapCollection({all, paths}));
        QCOMPARE(nameFor(car, m_bike), "High Street/A48;B4487");
        /* nobody has asked for it, but it is better than nothing */
        car.tracking.setMaps(MapCollection({cars}));
        QCOMPARE(nameFor(car, m_bike), "High Street/A48;B4487");
    }

    /** The route only knows its own streets */
    void takesTheMapOfTheRoute() {
        Map package = sea().all()[0], other = otherMap();
        const MapCollection maps({package, other});
        Car car(m_profile, maps);
        Router router;
        router.setProfile(&m_profile);
        car.tracking.setRouter(&router);
        const auto go = [&](double lng) {
            router.setPosition(at(45.15, -30.0290), projection_mg, false);
            router.setDestination({at(45.15, lng), projection_mg, {}}, false);
        };

        /* our own router only has the other map */
        router.setMaps(maps);
        car.drive(45.15, -30.0190);
        QCOMPARE(car.name(), "High Street/A48;B4487");
        go(-30.011);
        QCOMPARE(router.result()->status, RouteStatus::Done);
        car.drive(45.15, -30.0189);
        QCOMPARE(car.name(), "Other Street/");
        QVERIFY(router.contains(*car.tracking.current().matchedItem));
        router.setDestinations({}, false);
        car.drive(45.15, -30.0188);
        QCOMPARE(car.name(), "High Street/A48;B4487");
        const ItemRef street = *car.tracking.current().matchedItem;

        /* a route on the package, also where the other map would be used */
        router.setMaps(maps, {std::make_shared<OneStreet>(package, street)});
        go(-30.011);
        QCOMPARE(router.result()->segments[0].item, street);
        car.drive(45.15, -30.0290);
        QCOMPARE(car.name(), "High Street/A48");
        car.drive(45.15, -30.0190);
        QVERIFY(router.contains(*car.tracking.current().matchedItem));

        /* nothing is left of a map that was switched off */
        package.setActive(false);
        car.drive(45.15, -30.0189);
        QCOMPARE(car.name(), "Other Street/");
        package.setActive(true);
    }

    /** The files of the last build can be deleted as soon as the maps are replaced, also on Windows */
    void isReplacedDuringADrive() {
        MapCollection maps = open(folder(), "old");
        Car car(m_profile, maps);
        car.drive(45.15, -30.0190);
        QCOMPARE(car.name(), "High Street/A48;B4487");
        const ItemRef last = *car.tracking.current().matchedItem;

        maps = open(folder(2026120101), "new");
        car.tracking.setMaps(maps);
        QVERIFY(QDir(m_dir.filePath("old")).removeRecursively());
        QCOMPARE(car.name(), "High Street/A48;B4487");
        car.drive(45.15, -30.0189);
        QCOMPARE(car.name(), "High Street/A48;B4487");
        const ItemRef next = *car.tracking.current().matchedItem;
        QVERIFY(next.map != last.map);
        /* it is the same file */
        QCOMPARE(next.id_hi, last.id_hi);
        QCOMPARE(next.id_lo, last.id_lo);

        car.tracking.setMaps({});
        maps = {};
        QVERIFY(QDir(m_dir.filePath("new")).removeRecursively());
        car.drive(45.15, -30.0188);
        QCOMPARE(car.name(), "none");
    }

#pragma endregion

#ifdef NAVIT_ENABLE_TRAFFIC
    /** The next route can be on any of the maps, so each of them gets the streets of an event */
    void hasTheTraffic_data() {
        QTest::addColumn<std::vector<GeoCoord>>("line");
        QTest::addColumn<int>("directions");
        QTest::newRow("line") << std::vector<GeoCoord>{{45.15, -30.0195}, {45.15, -30.0105}} << 1;
        QTest::newRow("point") << std::vector<GeoCoord>{{45.1501, -30.015}} << 2;
    }
    void hasTheTraffic() {
        QFETCH(std::vector<GeoCoord>, line);
        QFETCH(int, directions);
        const Map package = sea().all()[0], other = otherMap();
        const MapCollection maps({other, package});
        const auto backend = std::make_shared<OneStreet>(package, ItemRef{});
        Router router;
        router.setMaps(maps, {backend});
        router.setProfile(&m_profile);
        router.setPosition(at(45.15, -30.0290), projection_mg, false);
        TrafficService traffic(router);
        traffic.setMaps(maps);
        traffic.update({{TrafficEvent{.id = "1", .location = {.line = line, .street = {}}, .closed = true}}, {}});
        router.setDestination({at(45.15, -30.011), projection_mg, {}}, false);

        QStringList names;
        for (const RouteTrafficPenalty &penalty : backend->request.penalties) {
            QVERIFY(penalty.closed);
            SingleItem street(maps.all(), penalty.item);
            QVERIFY(street);
            if (penalty.direction == 1) names << street->text(attr_street_name);
        }
        names.sort();
        QCOMPARE(names, QStringList({"High Street", "Other Street"}));
        QCOMPARE(backend->request.penalties.size(), std::size_t(2 * directions));
    }
#endif
};

QTEST_GUILESS_MAIN(TestStreetDriver)
#include "testStreetDriver.moc"
