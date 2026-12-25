#include <QFile>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/geometry.h"
#include "core/map_search.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/search_service.h"
#include "core/street_flags.h"
#include "core/tracking.h"
#include "core/vehicle_profile.h"
#include "limited_map.h"
#include "map_fixture.h"
#include "simulated_drive.h"
#include "street_network.h"
#include "watched_map.h"

namespace {

GeoCoord geo(double east, double north) {
    const double degree = 111195;
    return {.lat = 48 + north / degree, .lng = 11 + east / degree / std::cos(48 * std::numbers::pi / 180)};
}
/** A place in meters to the east and the north of 48 N 11 E */
Point2i at(double east, double north) { return *from_geo(projection_mg, geo(east, north)); }

/** A street of a map for the plugin textfile, its line is in meters */
struct Way {
    QByteArray name;
    std::vector<std::pair<double, double>> line;
    int flags = 0;
};

}  // namespace

/** The maps are replaced while somebody uses them */
class TestMapCollection : public QObject {
    Q_OBJECT

    using Counts = WatchedMap::Counts;

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    const VehicleProfile *car() const { return &m_profiles.front(); }

    /** @param shift Moves everything to the east in meters, like a new version of a map */
    MapOptions write(const QString &name, const std::vector<Way> &ways, double shift = 0) const {
        QByteArray text;
        for (const Way &way : ways) {
            text += "type=street_3_city street_name=\"" + way.name +
                    "\" flags=" + QByteArray::number(AF_ALL | way.flags) + '\n';
            for (const auto &[east, north] : way.line) {
                const GeoCoord place = geo(east + shift, north);
                text += QByteArray::number(place.lng, 'f', 7) + ' ' + QByteArray::number(place.lat, 'f', 7) + '\n';
            }
        }
        const QString path = m_dir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size()) return {};
        return {.type = "textfile", .path = path};
    }

    /** 1 km to the north, a turn to the right and 1 km to the east, then a roundabout and 1 km to the north again */
    static std::vector<Way> town() {
        return {
            {"Main Road", {{0, 0}, {0, 1000}}},
            {"Main Road", {{0, 1000}, {0, 1500}}},
            {"East Road", {{0, 1000}, {960, 1000}}},
            /* counterclockwise from its west */
            {"", {{960, 1000}, {970, 975}, {1000, 960}}, AF_ROUNDABOUT | AF_ONEWAY},
            {"", {{1000, 960}, {1030, 975}, {1040, 1000}}, AF_ROUNDABOUT | AF_ONEWAY},
            {"", {{1040, 1000}, {1030, 1025}, {1000, 1040}}, AF_ROUNDABOUT | AF_ONEWAY},
            {"", {{1000, 1040}, {970, 1025}, {960, 1000}}, AF_ROUNDABOUT | AF_ONEWAY},
            {"South Road", {{1000, 960}, {1000, 500}}},
            {"East Road", {{1040, 1000}, {1500, 1000}}},
            {"North Road", {{1000, 1040}, {1000, 2000}}}};
    }

    /** Streets that are far away from the other ones */
    static std::vector<Way> village() { return {{"Village Road", {{50000, 0}, {51000, 0}}}}; }
    /** The next town, so close that the closest streets there could be used by mistake */
    static std::vector<Way> neighbour() { return {{"Neighbour Road", {{3500, 0}, {3500, 1000}, {5000, 2000}}}}; }
    /** Only the south of the town is on this map, but not the destination */
    static std::vector<Way> south() { return {{"Main Road", {{0, 0}, {0, 1000}}}, {"", {{0, 1000}, {300, 1000}}}}; }

    struct Car {
        Router router;
        Tracking tracking;
        Navigation navigation;
        QStringList prompts;

        Car(const MapCollection &maps, const VehicleProfile *profile) {
            tracking.setProfile(profile);
            tracking.setRouter(&router);
            router.setProfile(profile);
            use(maps);
            navigation.setRouter(&router);
            connect(&navigation, &Navigation::announceRequested, &navigation, [this](const QString &text) {
                prompts << text;
            });
        }
        void use(const MapCollection &maps) {
            router.setMaps(maps);
            tracking.setMaps(maps);
        }
        void drive(double east, double north, double direction, double speed = 50) {
            tracking.update({.coord = geo(east, north), .speed = speed, .direction = direction, .valid = true});
            router.setPositionFromTracking(tracking.current());
        }
        void goTo(double east, double north) {
            router.setDestination({at(east, north), projection_mg, {}});
            wait();
        }
        /** Everything was calculated */
        void wait() {
            for (int i = 0; i < 4; ++i) {
                router.waitForIdle();
                QCoreApplication::processEvents();
            }
            QVERIFY(!router.isRunning());
        }
        RouteState state() const { return router.state(); }
    };

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());
        NavitVehicleProfilesConfig config;
        QVERIFY(ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config));
        m_profiles = VehicleProfile::fromConfig(config);
        QCOMPARE(car()->name, "car");
    }

#pragma region Collections

    void keepsTheMapsThatAreInBoth_data() {
        QTest::addColumn<QString>("type");
        QTest::newRow("textfile") << "textfile";
        QTest::newRow("binfile") << "binfile";
    }
    void keepsTheMapsThatAreInBoth() {
        QFETCH(QString, type);
        std::vector<MapOptions> options;
        for (const char *name : {"a", "b", "c", "missing"}) {
            options.push_back({.type = type, .path = m_dir.filePath(name + ('.' + type))});
            if (type == "textfile")
                QVERIFY(!write(name + ('.' + type), town()).path.isEmpty());
            else if (options.size() < 4)
                QVERIFY(QFile::copy(NAVIT_TEST_DATA_DIR "/sample_test.bin", options.back().path));
        }
        const MapCollection first = MapCollection::open({options[0], options[1]});
        QCOMPARE(first.all().size(), std::size_t(2));
        Map b = first.all()[1];
        b.setActive(false);
        b.setActive(true, MapUse::Search);

        if (type == "binfile") QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("missing.binfile"));
        const MapCollection second = MapCollection::open({options[1], options[3], options[2]}, first);
        QCOMPARE(second.all().size(), std::size_t(type == "binfile" ? 2 : 3)); /* a textfile can be created later */
        QVERIFY(second.all().front() == b);
        QCOMPARE(&second.all().front().driver(), &b.driver());
        QVERIFY(!second.all().front().isActive());
        QVERIFY(second.all().front().isActive(MapUse::Search));
        QVERIFY(second.all().back().id() != first.all().front().id());

        QVERIFY(second.contains(b.id()));
        QVERIFY(!second.contains(first.all().front().id()));
        QVERIFY(first.contains(first.all().front().id()));
        QVERIFY(!second.contains(MapId::None));
        QVERIFY(first != second);
        QVERIFY(MapCollection::open({options[0], options[1]}, first) == first);
        QVERIFY(MapCollection::open({}, first) == MapCollection());
        /* a file that is opened again is another map, although nothing else has changed */
        QVERIFY(MapCollection::open({options[0], options[1]}) != first);
    }

    /** The file of a map can be replaced or deleted when nobody uses it any more, not before that on Windows */
    void closesTheFile() {
        const QString path = m_dir.filePath("close.bin");
        QVERIFY(QFile::copy(NAVIT_TEST_DATA_DIR "/sample_test.bin", path));
        MapCollection current = MapCollection::open({{.type = "binfile", .path = path}});
        QCOMPARE(current.all().size(), std::size_t(1));
        std::optional<MapCursor> job(std::in_place, current.maps());
        QVERIFY(job->next());

        current = MapCollection::open({}, current);
        QVERIFY(current.all().empty());
#ifdef Q_OS_WIN
        QVERIFY(!QFile::remove(path));
#endif
        QVERIFY(job->next());
        job.reset();
        QVERIFY(QFile::remove(path));
    }

#pragma endregion
#pragma region Route

    void followsTheLastRouteUntilThereIsAnotherOne() {
        const auto counts = std::make_shared<Counts>();
        const MapOptions options = write("follow.txt", town());
        Car car(MapCollection({WatchedMap::open(options, counts)}), this->car());
        car.drive(0, 100, 0);
        car.goTo(1000, 1900);
        RouteState before = car.state();
        QCOMPARE(before.status, RouteStatus::Done);
        const ItemRef street = before.route->segments[0].item;
        QVERIFY(car.router.contains(street));

        QSignalSpy routes(&car.router, &Router::routeChanged), progress(&car.router, &Router::progressChanged);
        car.use(MapCollection({WatchedMap::open(options, counts)}));
        QCOMPARE(car.state().status, RouteStatus::BuildingGraph);
        QCOMPARE(car.state().route, before.route);
        /* the calculation is finished, but the core hasn't got it yet. The vehicle is on a street of the new map. */
        car.router.waitForIdle();
        for (int north = 110; north <= 150; north += 10) car.drive(0, north, 0);
        QVERIFY(car.tracking.current().matchedItem.has_value());
        QVERIFY(car.tracking.current().matchedItem->map != street.map);
        QCOMPARE(progress.size(), 5);
        QCOMPARE(routes.size(), 0);
        QCOMPARE(car.state().route, before.route);
        QVERIFY(car.state().progress.onRoute);
        QVERIFY(std::abs(before.progress.remainingDistance - car.state().progress.remainingDistance - 50) <= 3);
        QCOMPARE(car.navigation.nextManeuver()->action, ManeuverAction::Right);

        car.wait();
        QCOMPARE(routes.size(), 1);
        const RouteState after = car.state();
        QCOMPARE(after.status, RouteStatus::Done);
        QVERIFY(after.route->segments[0].item != street);
        QCOMPARE(after.route->segments[0].item.id_lo, street.id_lo);
        QVERIFY(!car.router.contains(street));
        QVERIFY(car.router.contains(*car.tracking.current().matchedItem));
        QVERIFY(after.progress.onRoute);
        /* only this test and the list of the signals keep the last map open */
        QCOMPARE(counts->open(), 2);
        routes.clear();
        const std::weak_ptr<const RouteResult> old = before.route;
        before.route.reset();
        QVERIFY(old.expired());
        QCOMPARE(counts->open(), 1);
    }

    void staysOnTheLastRouteIfThereIsNone_data() {
        QTest::addColumn<std::vector<Way>>("streets");
        QTest::newRow("no map") << std::vector<Way>();
        QTest::newRow("a map of another region") << village();
        QTest::newRow("a map of the next town") << neighbour();
        QTest::newRow("a map without the destination") << south();
    }
    void staysOnTheLastRouteIfThereIsNone() {
        QFETCH(std::vector<Way>, streets);
        const bool hasMap = !streets.empty();
        const auto counts = std::make_shared<Counts>();
        const MapOptions options = write("stay.txt", town());
        Car car(MapCollection({WatchedMap::open(options, counts)}), this->car());
        car.drive(0, 100, 0);
        car.goTo(1000, 1900);
        const auto route = car.state().route;
        const QStringList before = car.prompts;
        QVERIFY(!before.isEmpty());

        QSignalSpy routes(&car.router, &Router::routeChanged), told(&car.navigation, &Navigation::statusChanged);
        const MapCollection empty(
            hasMap ? std::vector{WatchedMap::open(write("other.txt", streets), counts)} : std::vector<Map>());
        car.use(empty);
        car.wait();
        /* like for a destination that can't be reached */
        QCOMPARE(car.state().status, RouteStatus::NotFound);
        QCOMPARE(told.back()[0].value<NavigationStatus>(), NavigationStatus::NoRoute);
        QCOMPARE(car.state().route, route);
        QVERIFY(car.state().outdated);
        QCOMPARE(routes.size(), 0);
        QCOMPARE(car.navigation.nextManeuver()->action, ManeuverAction::Right);
        QCOMPARE(car.prompts, before);

        /* the driver still gets there */
        const auto drive = [&](double east, double north, double direction) {
            car.drive(east, north, direction);
            QCOMPARE(car.state().route, route);
        };
        for (int north = 110; north <= 1000; north += 14) drive(0, north, 0);
        for (int east = 10; east <= 950; east += 14) drive(east, 1000, 90);
        for (const auto &[east, north] : {std::pair{970, 975}, {1000, 960}, {1030, 975}, {1040, 1000}, {1030, 1025}})
            drive(east, north, 45);
        QCOMPARE(car.navigation.status(), NavigationStatus::Routing);
        QCOMPARE(car.router.destinationReached(), 0);
        for (int north = 1050; north <= 1890; north += 14) drive(1000, north, 0);
        QCOMPARE(car.router.destinationReached(), 2);
        QCOMPARE(car.prompts.last(), "You have reached your destination");

        /* an old map stays open as long as its route is used */
        QCOMPARE(counts->open(), hasMap ? 2 : 1);
        car.use(MapCollection({WatchedMap::open(options, counts)}));
        car.wait();
        QCOMPARE(car.state().status, RouteStatus::Done);
        QVERIFY(car.state().route != route);
        QVERIFY(!car.state().outdated);
    }

    /** The rest of the way is still known */
    void goesOnAfterAWaypoint_data() {
        QTest::addColumn<bool>("isWaiting");
        QTest::newRow("there is no route") << false;
        QTest::newRow("the route is being calculated") << true;
    }
    void goesOnAfterAWaypoint() {
        QFETCH(bool, isWaiting);
        const MapOptions options = write("stop.txt", town());
        Car car(MapCollection::open({options}), this->car());
        car.drive(0, 100, 0);
        /* the vehicle turns around at the second one */
        car.router.setDestinations(
            {{at(0, 500), projection_mg, {}}, {at(0, 1400), projection_mg, {}}, {at(500, 1000), projection_mg, {}}});
        car.wait();
        const auto route = car.state().route;
        car.prompts.clear();
        car.use({});
        if (!isWaiting) car.wait();

        int reached = 0;
        const auto drive = [&](double east, double north, double direction) {
            car.drive(east, north, direction);
            if (car.router.destinationReached() == 1) {
                ++reached;
                car.router.removeWaypoint();
                QCOMPARE(car.router.destinationReached(), 0);
            }
            if (!isWaiting || reached) car.wait();
            QVERIFY(car.router.hasPath());
        };
        const auto hasFailed = [] { return QTest::currentTestFailed(); };
        for (int north = 110; north <= 700 && !hasFailed(); north += 14) drive(0, north, 0);
        if (hasFailed()) return;
        QCOMPARE(reached, 1);
        QCOMPARE(car.router.destinationCount(), 2);
        QCOMPARE(car.state().status, RouteStatus::NotFound);
        QVERIFY(car.state().outdated);
        QVERIFY(car.state().progress.onRoute);
        QCOMPARE(car.state().route->waypoints, car.router.destinations());
        QCOMPARE(car.state().route->segments.back().coords.back(), route->segments.back().coords.back());
        QVERIFY(std::abs(car.state().progress.remainingDistance - (700 + 400 + 500)) < 20);
        QCOMPARE(car.navigation.nextManeuver()->action, ManeuverAction::Waypoint);
        QCOMPARE(car.navigation.maneuvers().size(), 3);

        for (int north = 714; north <= 1390; north += 14) drive(0, north, 0);
        QCOMPARE(reached, 2);
        const std::optional<Maneuver> next = car.navigation.nextManeuver();
        QVERIFY(next->action == ManeuverAction::UTurnLeft || next->action == ManeuverAction::UTurnRight);
        QCOMPARE(next->streetName, "Main Road");
        for (int north = 1390; north >= 1000; north -= 14) drive(0, north, 180);
        for (int east = 10; east <= 480; east += 14) {
            drive(east, 1000, 90);
            if (car.router.destinationReached() == 2) break;
        }
        QCOMPARE(car.router.destinationReached(), 2);
        QCOMPARE(car.prompts.count("You have reached your waypoint"), 2);
        QCOMPARE(car.prompts.last(), "You have reached your destination");
    }

    /** It is reached while the route on the new maps is calculated, or there is none */
    void saysTheSameAtAWaypoint() {
        const MapOptions options = write("same.txt", town());
        const auto drive = [&](const std::function<MapCollection()> &swap) {
            Car car(MapCollection::open({options}), this->car());
            car.drive(0, 100, 0);
            car.router.setDestinations({{at(0, 500), projection_mg, {}}, {at(1000, 1900), projection_mg, {}}});
            car.wait();
            int reached = 0;
            for (int north = 110; north <= 990; north += 14) {
                if (swap && north >= 432 && north < 446) car.use(swap());
                car.drive(0, north, 0);
                if (car.router.destinationReached() == 1) {
                    ++reached;
                    car.router.removeWaypoint();
                }
                if (north > 480) car.wait();
            }
            car.prompts << QString("%1 waypoints").arg(reached);
            return car.prompts;
        };
        const QStringList expected = drive({});
        QCOMPARE(expected.last(), "1 waypoints");
        QCOMPARE_GE(expected.size(), 4);
        QCOMPARE(drive([] { return MapCollection(); }), expected);
        QCOMPARE(drive([&] { return MapCollection::open({options}); }), expected);
    }

    /** The driver was told to turn around, and it has to stay like that */
    void knowsWhereTheVehicleDrives_data() {
        QTest::addColumn<int>("swaps");
        QTest::addColumn<bool>("hasMap");
        QTest::newRow("same maps") << 0 << true;
        QTest::newRow("once") << 1 << true;
        QTest::newRow("twice") << 2 << true;
        QTest::newRow("many times") << 6 << true;
        QTest::newRow("no map") << 1 << false;
    }
    void knowsWhereTheVehicleDrives() {
        QFETCH(int, swaps);
        QFETCH(bool, hasMap);
        const MapOptions options = write(
            "turn.txt", {{"Main Road", {{0, -1000}, {0, 0}}},
                         {"Main Road", {{0, 0}, {0, 600}}},
                         {"West Road", {{0, 0}, {-1000, 0}}}});
        Car car(MapCollection::open({options}), this->car());
        car.drive(0, 150, 0);
        car.goTo(-900, 0);
        QVERIFY(car.state().route->startReverse);
        for (int i = 0; i < 8; ++i) {
            if (i > 0 && i <= swaps) car.use(hasMap ? MapCollection::open({options}) : MapCollection());
            /* it still drives into the wrong direction */
            car.drive(0, 154 + i * 2, 0);
            car.wait();
            QVERIFY(car.state().route->startReverse);
            QCOMPARE(car.navigation.nextManeuver()->action, ManeuverAction::UTurnLeft);
        }
        QCOMPARE(car.prompts, QStringList{"Make a U-turn"});
    }

    /** The driver can only go back then, and has to know that */
    void keepsTheLastRouteIfItIsLeft() {
        const MapOptions options = write("leave.txt", town());
        Car car(MapCollection::open({options}), this->car());
        car.drive(0, 100, 0);
        car.goTo(1000, 1900);
        car.use({});
        car.wait();
        const std::shared_ptr<const RouteResult> route = car.router.result();
        QVERIFY(!route->segments.empty());
        for (int north = 110; north <= 1300; north += 14) {
            QVERIFY(car.state().outdated && !(car.state().lost && north < 1000));
            car.drive(0, north, 0);
            car.wait();
        }
        QVERIFY(car.state().lost);
        QCOMPARE(car.router.result(), route);
        QCOMPARE(car.state().status, RouteStatus::NotFound);
        QCOMPARE(car.navigation.status(), NavigationStatus::NoRoute);
        const int prompts = static_cast<int>(car.prompts.size());

        for (int north = 1290; north > 1000; north -= 14) car.drive(0, north, 180);
        QCOMPARE(car.prompts.size(), prompts);
        for (int east = 5; east <= 100; east += 14) car.drive(east, 1000, 90);
        QCOMPARE(car.router.result(), route);
        QVERIFY(car.state().outdated && !car.state().lost && car.state().progress.onRoute);

        /* Another map is switched on or off, it has nothing to do with the route. A map with a worse one doesn't
         * either, and nobody loses his way because of that. */
        const Map other = MapCollection::open({write("leave south.txt", south())}).all()[0];
        for (const MapCollection &maps : {MapCollection(), MapCollection({other})}) {
            car.use(maps);
            car.wait();
            car.router.mapSwitched();
            car.wait();
            QCOMPARE(car.router.result(), route);
            QCOMPARE(car.state().status, RouteStatus::NotFound);
            QVERIFY(car.state().outdated && !car.state().lost && car.state().progress.onRoute);
            QVERIFY(car.navigation.nextManeuver());
            car.drive(100, 1000, 90);
        }
        QCOMPARE(car.navigation.status(), NavigationStatus::Routing);
    }

    void usesTheLastOfSeveralCollections() {
        const auto counts = std::make_shared<Counts>();
        const MapOptions options = write("several.txt", town());
        Car car(MapCollection({WatchedMap::open(options, counts)}), this->car());
        car.drive(0, 100, 0);
        car.goTo(1000, 1900);
        QSignalSpy routes(&car.router, &Router::routeChanged);
        Map last;
        for (int i = 0; i < 20; ++i) {
            last = WatchedMap::open(options, counts);
            car.use(MapCollection({last}));
            if (i % 5 == 0) car.use({});
            if (i % 3 == 0) QCoreApplication::processEvents();
            car.drive(0, 110 + i, 0);
        }
        car.wait();
        QCOMPARE(car.state().status, RouteStatus::Done);
        QCOMPARE(car.state().route->segments[0].item.map, last.id());
        QCOMPARE_GE(routes.size(), 1);
        QCOMPARE_LE(routes.size(), 20);
        routes.clear();
        QCOMPARE(counts->open(), 1);
    }

    /** Several drives, the second one has another map after each position */
    void repeatsNoPrompt_data() {
        QTest::addColumn<double>("shift");
        QTest::newRow("same version") << 0.;
        QTest::newRow("new version") << 8.;
    }
    void repeatsNoPrompt() {
        QFETCH(double, shift);
        const MapOptions versions[] = {write("prompts0.txt", town()), write("prompts1.txt", town(), shift)};
        const auto drive = [&](bool swap) {
            Router router;
            router.setMaps(MapCollection::open({versions[0]}));
            router.setProfile(car());
            Navigation navigation;
            SimulatedDrive ret(router, navigation);
            navigation.setRouter(&router);
            router.setPosition(at(0, 10), projection_mg, false);
            router.setDestinations({{at(500, 1000), projection_mg, {}}, {at(1000, 1900), projection_mg, {}}}, false);
            int count = 0, reached = 0;
            ret.afterPosition = [&] {
                if (router.destinationReached() == 1) {
                    router.removeWaypoint(false);
                    ++reached;
                }
                if (!swap) return;
                router.setMaps(MapCollection::open({versions[++count % 2]}));
                router.waitForIdle();
                QCoreApplication::processEvents();
            };
            ret.run();
            QStringList prompts;
            for (const SimulatedDrive::Prompt &prompt : ret.prompts) prompts << prompt.text;
            if (reached != 1) prompts << QString("%1 waypoints were reached").arg(reached);
            if (swap && count < 100) prompts << "not enough maps";
            return prompts;
        };
        const QStringList expected = drive(false), prompts = drive(true);
        QCOMPARE_GE(expected.size(), 6);
        if (shift <= 0)
            QCOMPARE(prompts, expected);
        else /* the distances can be a bit different */
            QVERIFY2(prompts.size() == expected.size(), qPrintable(prompts.join('\n') + "\n\n" + expected.join('\n')));
    }

    /** They would be on the last maps, and are calculated again */
    void findsTheOtherRoutesAgain() {
        const auto network = StreetNetwork::random(3, 30);
        Router router;
        router.setAlternatives(2);
        const MapCollection first({Map(network, {})}), second({Map(StreetNetwork::random(3, 30), {})});
        router.setMaps(first);
        router.setProfile(car());
        router.setPosition(network->middle(3), projection_mg);
        router.setDestination({network->middle(static_cast<int>(network->streets().size()) / 3), projection_mg, {}});
        const auto wait = [&] {
            for (int i = 0; i < 4; ++i) {
                router.waitForIdle();
                QCoreApplication::processEvents();
            }
        };
        wait();
        const auto before = router.routes();
        QCOMPARE_GE(before.size(), std::size_t(2));
        QVERIFY(router.chooseRoute(before[1]->number));

        router.setMaps(second);
        /* only the current one is left, and the driver can't choose another one */
        QCOMPARE(router.routes().size(), std::size_t(1));
        QCOMPARE(router.routes()[0], before[1]);
        QVERIFY(!router.chooseRoute(before[0]->number));
        QVERIFY(router.chooseRoute(before[1]->number));
        wait();
        const auto after = router.routes();
        QCOMPARE(after.size(), before.size());
        for (const auto &route : after) QVERIFY(route->maps.front() == second.all()[0]);

        /* the map with the route stays, so the choice does, too */
        QVERIFY(router.chooseRoute(after[1]->number));
        const int cost = router.result()->cost;
        router.setMaps(MapCollection({second.all()[0], first.all()[0]}));
        router.setMaps(second);
        wait();
        QCOMPARE(router.result()->cost, cost);
        QCOMPARE(router.routes().size(), before.size());
    }

    /** Another map of the route was switched off in the settings, that doesn't matter for the choice */
    void keepsTheChoiceIfAMapIsSwitchedOff() {
        const auto network = StreetNetwork::random(3, 30);
        const Map map(network, {}), empty(std::make_shared<StreetNetwork>(), {});
        Router router;
        router.setAlternatives(2);
        router.setMaps(MapCollection({map, empty}));
        router.setProfile(car());
        router.setPosition(network->middle(3), projection_mg);
        router.setDestination({network->middle(static_cast<int>(network->streets().size()) / 3), projection_mg, {}});
        const auto wait = [&] {
            for (int i = 0; i < 4; ++i) {
                router.waitForIdle();
                QCoreApplication::processEvents();
            }
        };
        wait();
        const auto routes = router.routes();
        QCOMPARE_GE(routes.size(), std::size_t(2));
        Map(empty).setActive(false);
        router.setOptions({.avoid = RoadKind::Unpaved});
        QVERIFY(router.isRunning());
        QVERIFY(router.chooseRoute(routes[1]->number));
        wait();
        const auto streets = [](const RouteResult &route) {
            std::vector<ItemRef> ret;
            for (const RouteSegment &segment : route.segments) ret.push_back(segment.item);
            return ret;
        };
        QCOMPARE(streets(*router.result()), streets(*routes[1]));

        /* without the streets there is only the current one */
        Map(map).setActive(false);
        const auto last = router.routes();
        QCOMPARE_GE(last.size(), std::size_t(2));
        router.setOptions({.avoid = RoadKind::Motorway}); /* needs a new graph */
        wait();
        QCOMPARE(router.state().status, RouteStatus::NotFound);
        QVERIFY(router.state().outdated);
        QCOMPARE(router.routes(), std::vector{router.result()});
        for (const auto &route : last) QCOMPARE(router.chooseRoute(route->number), route == router.result());
    }

    /** The driver may want to go on with it. No other one is left then. */
    void hasOnlyTheLastRouteIfThereIsNone() {
        const auto network = StreetNetwork::random(3, 30);
        Router router;
        router.setAlternatives(2);
        router.setMaps(MapCollection({Map(network, {})}));
        router.setProfile(car());
        router.setPosition(network->middle(3), projection_mg, false);
        router.setDestination(
            {network->middle(static_cast<int>(network->streets().size()) / 3), projection_mg, {}}, false);
        const auto routes = router.routes();
        QCOMPARE_GE(routes.size(), std::size_t(2));
        router.setMaps({});
        router.setTrafficPenalties({{.item = routes[0]->segments[2].item, .delay = 10}});
        router.waitForIdle();
        QCoreApplication::processEvents();
        QCOMPARE(router.state().status, RouteStatus::NotFound);
        QCOMPARE(router.result(), routes[0]);
        QCOMPARE(router.routes(), std::vector{routes[0]});
        QVERIFY(!router.chooseRoute(routes[1]->number));
        QVERIFY(router.chooseRoute(routes[0]->number));
    }

#pragma endregion
#pragma region Position

    /** The items have the same id on both maps */
    void showsTheStreetOfTheNewMap() {
        const auto counts = std::make_shared<Counts>();
        Tracking tracking;
        tracking.setProfile(car());
        const auto update = [&](double north) {
            tracking.update({.coord = geo(0, north), .speed = 50, .direction = 0, .valid = true});
            return tracking.current().streetName;
        };
        for (int i = 0; i < 10; ++i) {
            const QByteArray name = "Road " + QByteArray::number(i);
            const MapOptions options = write("tracking.txt", {{name, {{0, 0}, {0, 1000}}}});
            tracking.setMaps(MapCollection({WatchedMap::open(options, counts)}));
            QCOMPARE(counts->open(), 1);
            /* the view of the map still needs the line */
            if (i > 0) QCOMPARE(tracking.currentStreetCoords().size(), std::size_t(2));
            QCOMPARE(update(100 + 10 * i), name);
        }
        tracking.setMaps({});
        QCOMPARE(counts->open(), 0);
        QCOMPARE(update(200), "");
        QVERIFY(!tracking.current().matchedItem);
    }

    /** A map that can only be drawn has a street that is closer, but isn't connected with anything */
    void usesOnlyMapsWithConnectedStreets_data() {
        QTest::addColumn<bool>("first");
        QTest::newRow("before the other map") << true;
        QTest::newRow("after the other map") << false;
    }
    void usesOnlyMapsWithConnectedStreets() {
        QFETCH(bool, first);
        const Map all = Map::open(write("connected.txt", town())),
                  tiles = Map::open(write("tiles.txt", {{"Tile Road", {{5, 90}, {5, 150}}}}));
        const auto together = [&](const Map &other) {
            return MapCollection(first ? std::vector<Map>{other, all} : std::vector<Map>{all, other});
        };
        Car car(together(tiles), this->car());
        car.drive(5, 100, 0);
        QCOMPARE(car.tracking.current().streetName, "Tile Road");

        const Map drawn = LimitedMap::of(tiles, {MapUse::Display});
        car.use(together(drawn));
        car.drive(5, 101, 0);
        QCOMPARE(car.tracking.current().streetName, "Main Road");
        car.goTo(1000, 1900);
        QCOMPARE(car.state().status, RouteStatus::Done);
        for (const RouteSegment &segment : car.state().route->segments) QVERIFY(segment.item.map == all.id());

        /* the same as without any map */
        for (const MapCollection &maps :
             {MapCollection({drawn, LimitedMap::of(all, {MapUse::Display, MapUse::Search})}), MapCollection()}) {
            Car lost(maps, this->car());
            lost.drive(0, 100, 0);
            QVERIFY(!lost.tracking.current().matchedItem);
            QCOMPARE(lost.tracking.current().streetName, "");
            lost.goTo(1000, 1900);
            QCOMPARE(lost.state().status, RouteStatus::NotFound);
            QVERIFY(lost.router.routes().empty());
            lost.drive(0, 200, 0);
            lost.wait();
            QCOMPARE(lost.state().status, RouteStatus::NotFound);
        }
    }

#pragma endregion

    /**
     * Everything at the same time, as in the program: a thread for the tiles, one for the route and one for the search.
     * WatchedMap ends the program if one of them uses a map that is closed. A race is found by the sanitizers.
     */
    void survivesOtherMapsAtAnyTime() {
        using namespace std::chrono_literals;
        const auto counts = std::make_shared<Counts>();
        const MapOptions first = write("stress0.txt", town()), second = write("stress1.txt", town(), 5);
        const MapOptions binfile{.type = "binfile", .path = NAVIT_TEST_DATA_DIR "/search_test.bin"};
        std::mt19937 random(1);
        const auto number = [&](int max) { return std::uniform_int_distribution<int>(0, max)(random); };
        MapCollection current;
        const auto next = [&] {
            std::vector<Map> maps;
            /* some of them stay */
            for (const Map &map : current.all()) {
                if (number(1)) maps.push_back(map);
            }
            if (number(9) == 0) maps.clear();
            for (const MapOptions *options : {&first, &second, &binfile}) {
                if (number(2) == 0) maps.push_back(WatchedMap::open(*options, counts));
            }
            return MapCollection(maps);
        };

        {
            current = MapCollection({WatchedMap::open(first, counts), WatchedMap::open(binfile, counts)});
            Car car(current, this->car());
            car.router.setAlternatives(2);
            car.drive(0, 100, 0);
            car.router.setDestination({at(1000, 1900), projection_mg, {}});
            SearchService search;
            int found = 0;
            connect(&search, &SearchService::resultsFound, this, [&] { ++found; });
            connect(&search, &SearchService::addressFound, this, [&] { ++found; });
            std::atomic<int> read = 0; /* the threads write to it until stopTiles has waited for them */
            QThreadPool tiles;
            tiles.setMaxThreadCount(3);
            const auto stopTiles = qScopeGuard([&] { tiles.waitForDone(); });
            auto canceled = std::make_shared<std::atomic<bool>>(false);

            int swaps = 0, positions = 0, routes = 0;
            connect(&car.router, &Router::routeChanged, this, [&] { ++routes; });
            QElapsedTimer time;
            time.start();
            /* on a slow computer only a few things happen in this time */
            for (; !time.hasExpired(5000) || routes < 5 || swaps <= 20; ++positions) {
                QVERIFY(!time.hasExpired(60000));
                const int driven = positions * 7 % 1900;
                driven < 1000 ? car.drive(0, driven, 0) : car.drive(driven - 1000, 1000, 90);
                if (number(3) == 0) {
                    current = next();
                    car.use(current);
                    *canceled = true;
                    canceled = std::make_shared<std::atomic<bool>>(false);
                    ++swaps;
                }
                if (tiles.activeThreadCount() < 3) {
                    tiles.start([&read, canceled, maps = current.maps()] {
                        const Point2i center = at(500, 1000);
                        const CoordRect area{center.x - 3000, center.y - 3000, center.x + 3000, center.y + 3000};
                        MapCursor cursor(maps, {.area = area, .merge_sea = true}, canceled.get());
                        while (MapItem *item = cursor.next()) read += static_cast<int>(item->coords().size());
                    });
                }
                if (!search.isRunning()) {
                    if (number(1)) {
                        search.findAddress(current.maps(), {at(0, 500), projection_mg});
                    }
                    else {
                        const Country *country = find_country("DE");
                        QVERIFY(country);
                        search.search(
                            current.maps(MapUse::Search),
                            {.level = SearchLevel::Town, .text = "M", .parent = SearchResult::fromCountry(*country)});
                    }
                }
                QTest::qWait(number(5));
            }
            qInfo() << positions << "positions," << swaps << "collections," << routes << "routes," << found
                    << "results of the search and" << read.load() << "points," << counts->opened.load() << "maps";
            QCOMPARE_GT(swaps, 20);
            QCOMPARE_GT(found, 0);
            QCOMPARE_GT(read.load(), 0);
            car.use({});
            current = {};
        }
        QCOMPARE(counts->open(), 0);
    }
};

QTEST_GUILESS_MAIN(TestMapCollection)
#include "testMapCollection.moc"
