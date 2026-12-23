#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <thread>
#include <vector>

#include "NavitTrafficPlugin.h"
#include "config_loader.h"
#include "core/router.h"
#include "core/traffic.h"
#include "core/vehicle_profile.h"
#include "limited_map.h"
#include "map_fixture.h"
#include "recording_map.h"

namespace {

using Direction = TrafficLocation::Direction;

Point2i makePoint(double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); }

QDateTime inSeconds(int seconds) { return QDateTime::currentDateTimeUtc().addSecs(seconds); }

/** A provider that is controlled by the test */
class TestProvider : public NavitTrafficProvider {
   public:
    explicit TestProvider(Deliver &deliver, bool &running, bool works = true)
        : m_deliver(deliver), m_running(running), m_works(works) {}
    QString name() const override { return "test"; }
    bool start(Deliver deliver) override {
        if (!m_works) return false;
        m_deliver = std::move(deliver);
        m_running = true;
        return true;
    }
    void stop() override { m_running = false; }

   private:
    Deliver &m_deliver;
    bool &m_running;
    bool m_works;
};

}  // namespace

/**
 * All tests use this map. The way over Direct is about 740 m long, the one over Detour is 600 m longer.
 *
 *              Detour
 *            /        \
 *     Start -- Direct -- End
 *                |
 *              Cross
 */
class TestTraffic : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;
    Map m_map;
    MapCollection m_mapset;
    std::unique_ptr<Router> m_router;
    std::unique_ptr<TrafficService> m_traffic;
    std::shared_ptr<const RouteResult> m_base;

    const std::vector<GeoCoord> m_directLine{{48.1, 11.5}, {48.1, 11.51}};

    const VehicleProfile *profile(const QString &name) const {
        for (const VehicleProfile &p : m_profiles) {
            if (p.name == name) return &p;
        }
        return nullptr;
    }

    QString writeFile(const QString &name, const QByteArray &content) const {
        QFile file(m_dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) return {};
        return file.fileName();
    }

    TrafficEvent event(const std::vector<GeoCoord> &line, Direction direction = Direction::Forward) const {
        return {.id = "1", .location = {.line = line, .street = {}, .direction = direction}};
    }

    /** Wait for the router, and get the additional time of the route in 0.1 s */
    int additionalTime() {
        m_router->waitForIdle();
        if (!QTest::qWaitFor([this] { return !m_router->isRunning(); })) return -1;
        return m_router->result()->totalTime - m_base->totalTime;
    }
    bool usesDetour() {
        additionalTime();
        return m_router->result()->totalDistance > m_base->totalDistance + 300;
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

        const QString path = writeFile(
            "traffic.txt",
            "type=street_3_city label=\"Start\"\n11.4950 48.1000\n11.5000 48.1000\n"
            "type=street_3_city label=\"Direct\"\n11.5000 48.1000\n11.5100 48.1000\n"
            "type=street_3_city label=\"Detour\"\n11.5000 48.1000\n11.5050 48.1050\n11.5100 48.1000\n"
            "type=street_3_city label=\"End\"\n11.5100 48.1000\n11.5150 48.1000\n"
            "type=street_3_city label=\"Cross\"\n11.5050 48.0950\n11.5050 48.0999\n"
            "type=footway label=\"Footway\"\n11.5000 48.1001\n11.5100 48.1001\n");
        QVERIFY(!path.isEmpty());
        m_map = MapFixture::open("textfile", path);
        QVERIFY(m_map);
        m_mapset = MapCollection({m_map});
    }

    void init() {
        m_router = std::make_unique<Router>();
        m_router->setMaps(m_mapset);
        m_router->setProfile(profile("car"));
        m_router->setPosition(makePoint(48.1, 11.4975), projection_mg, false);
        m_router->setDestination({makePoint(48.1, 11.5125), projection_mg, {}}, false);
        m_base = m_router->result();
        QCOMPARE(m_base->status, RouteStatus::Done);
        QCOMPARE(m_base->segments.size(), std::size_t(3));

        m_traffic = std::make_unique<TrafficService>(*m_router);
        m_traffic->setMaps(m_mapset);
    }

    void cleanup() {
        m_traffic.reset();
        m_router.reset();
    }

    void delayForcesReroute() {
        QSignalSpy changed(m_traffic.get(), &TrafficService::eventsChanged);
        TrafficEvent jam = event(m_directLine);
        jam.delaySeconds = 600;
        m_traffic->update({{jam}, {}});
        QVERIFY(usesDetour());
        QCOMPARE(m_traffic->events().size(), std::size_t(1));

        /* the traffic jam gets shorter */
        jam.delaySeconds = 10;
        m_traffic->update({{jam}, {}});
        QCOMPARE(additionalTime(), 100);
        QCOMPARE(m_router->result()->totalDistance, m_base->totalDistance);
        QCOMPARE(m_traffic->events().size(), std::size_t(1));

        m_traffic->update({{}, {"1"}});
        QCOMPARE(additionalTime(), 0);
        QVERIFY(m_traffic->events().empty());
        QCOMPARE(changed.count(), 3);

        /* not known any more */
        m_traffic->update({{}, {"1"}});
        QCOMPARE(changed.count(), 3);
    }

    void appliesToLaterRoutes() {
        m_router->setDestinations({}, false);
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        m_traffic->update({{closed}, {}});
        m_router->setDestination({makePoint(48.1, 11.5125), projection_mg, {}}, true);
        QVERIFY(usesDetour());
    }

    void matchesLocations_data() {
        using Line = std::vector<GeoCoord>;
        QTest::addColumn<std::vector<GeoCoord>>("line");
        QTest::addColumn<Direction>("direction");
        QTest::addColumn<bool>("affected");

        QTest::newRow("whole street") << m_directLine << Direction::Forward << true;
        QTest::newRow("not exactly on the street")
            << Line{{48.10015, 11.5001}, {48.09985, 11.5099}} << Direction::Forward << true;
        QTest::newRow("part of the street") << Line{{48.1, 11.504}, {48.1, 11.505}} << Direction::Forward << true;
        QTest::newRow("both directions") << m_directLine << Direction::Both << true;
        QTest::newRow("other direction") << m_directLine << Direction::Backward << false;
        QTest::newRow("reversed line") << Line{{48.1, 11.51}, {48.1, 11.5}} << Direction::Forward << false;
        QTest::newRow("reversed line and direction")
            << Line{{48.1, 11.51}, {48.1, 11.5}} << Direction::Backward << true;
        QTest::newRow("point") << Line{{48.1002, 11.505}} << Direction::Forward << true;
        QTest::newRow("equal points") << Line{{48.1, 11.505}, {48.1, 11.505}} << Direction::Backward << true;
        QTest::newRow("crossing street") << Line{{48.0955, 11.505}, {48.1003, 11.505}} << Direction::Both << false;
        QTest::newRow("parallel, too far away") << Line{{48.099, 11.5}, {48.099, 11.51}} << Direction::Both << false;
        QTest::newRow("somewhere else") << Line{{47.0, 10.0}, {47.0, 10.1}} << Direction::Both << false;
        QTest::newRow("no location") << Line{} << Direction::Both << false;
    }

    void matchesLocations() {
        QFETCH(std::vector<GeoCoord>, line);
        QFETCH(Direction, direction);
        QFETCH(bool, affected);
        TrafficEvent closed = event(line, direction);
        closed.closed = true;
        m_traffic->update({{closed}, {}});
        QCOMPARE(usesDetour(), affected);
        QCOMPARE(m_router->result()->status, RouteStatus::Done);
    }

    void matchesKnownStreet() {
        TrafficEvent closed{.id = "1", .location = {.line = {}, .street = m_base->segments[1].item}, .closed = true};
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
        closed.location.direction = Direction::Backward;
        m_traffic->update({{closed}, {}});
        QVERIFY(!usesDetour());
        closed.location.direction = Direction::Both;
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
    }

    /** A line that ends slightly after a junction doesn't affect the next street */
    void ignoresShortOverlap() {
        TrafficEvent closed = event({{48.1, 11.5}, {48.1, 11.5103}});
        closed.closed = true;
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour()); /* End isn't closed, otherwise there would be no route */
        QCOMPARE(m_router->result()->segments.back().item, m_base->segments.back().item);
    }

    /** The delay is only counted once if several streets are affected */
    void dividesDelay() {
        TrafficEvent jam = event({{48.1, 11.495}, {48.1, 11.515}});
        jam.delaySeconds = 20;
        m_traffic->update({{jam}, {}});
        const int additional = additionalTime();
        QCOMPARE(m_router->result()->totalDistance, m_base->totalDistance);
        QVERIFY2(qAbs(additional - 200) <= 2, QByteArray::number(additional));
    }

    void estimatesSpeedFromSeverity_data() {
        QTest::addColumn<TrafficSeverity>("severity");
        QTest::addColumn<int>("maxspeed");
        QTest::addColumn<int>("expected"); /* km/h, 0 for no change */
        QTest::newRow("unknown") << TrafficSeverity::Unknown << 0 << 0;
        QTest::newRow("minor") << TrafficSeverity::Minor << 0 << 0;
        QTest::newRow("moderate") << TrafficSeverity::Moderate << 0 << -1;
        QTest::newRow("major") << TrafficSeverity::Major << 0 << 20;
        QTest::newRow("severe") << TrafficSeverity::Severe << 0 << 5;
        QTest::newRow("known speed") << TrafficSeverity::Severe << 15 << 15;
    }

    void estimatesSpeedFromSeverity() {
        QFETCH(TrafficSeverity, severity);
        QFETCH(int, maxspeed);
        QFETCH(int, expected);
        const RoadProfile *road = profile("car")->road(type_street_3_city);
        QVERIFY(road && road->speed > 20);
        if (expected < 0) expected = road->speed / 2;

        /* End can't be avoided */
        TrafficEvent slow = event({{48.1, 11.51}, {48.1, 11.515}});
        slow.severity = severity;
        slow.maxspeed = maxspeed;
        m_traffic->update({{slow}, {}});
        additionalTime();
        const RouteSegment &before = m_base->segments.back(), after = m_router->result()->segments.back();
        QCOMPARE(after.item, before.item);
        QCOMPARE(after.duration, expected ? after.length * 36 / expected : before.duration);
    }

    /** Messages about the same traffic jam don't add up */
    void combinesEvents() {
        TrafficEvent first = event(m_directLine), second = first;
        first.delaySeconds = 10;
        second.id = "2";
        second.delaySeconds = 15;
        m_traffic->update({{first, second}, {}});
        QCOMPARE(additionalTime(), 150);

        /* other providers can use the same id */
        TrafficEvent other = first;
        other.delaySeconds = 20;
        m_traffic->update({{other}, {}}, 1);
        QCOMPARE(additionalTime(), 200);
        QCOMPARE(m_traffic->events().size(), std::size_t(3));
        m_traffic->update({{}, {"1"}}, 1);
        QCOMPARE(additionalTime(), 150);
    }

    void removesExpiredEvents() {
        TrafficEvent closed = event(m_directLine), later = closed;
        closed.closed = later.closed = true;
        closed.expiry = inSeconds(60);
        later.id = "2";
        later.expiry = inSeconds(120);
        m_traffic->update({{closed, later}, {}});
        QVERIFY(usesDetour());
        m_traffic->removeExpired(inSeconds(90));
        QCOMPARE(m_traffic->events().size(), std::size_t(1));
        QVERIFY(usesDetour());
        m_traffic->removeExpired(inSeconds(150));
        QVERIFY(m_traffic->events().empty());
        QVERIFY(!usesDetour());

        /* an update that is over already removes the event */
        closed.expiry = {};
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
        closed.expiry = inSeconds(-1);
        m_traffic->update({{closed}, {}});
        QVERIFY(m_traffic->events().empty());
        QVERIFY(!usesDetour());
    }

    void expiresAutomatically() {
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        closed.expiry = QDateTime::currentDateTimeUtc().addMSecs(400);
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
        QTRY_VERIFY(m_traffic->events().empty());
        QVERIFY(QDateTime::currentDateTimeUtc() >= closed.expiry);
        QVERIFY(!usesDetour());
    }

    void followsVehicleProfile() {
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());

        /* the closest street for pedestrians may be another one, only the matching is checked here */
        m_router->setProfile(profile("pedestrian"));
        m_traffic->refresh();
        additionalTime();
        QCOMPARE(m_router->result()->status, RouteStatus::Done);
        m_router->setProfile(profile("car"));
        m_traffic->refresh();
        QVERIFY(usesDetour());
    }

    void usesProviders() {
        NavitTrafficProvider::Deliver deliver;
        bool running = false;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't start the provider"));
        QVERIFY(!m_traffic->addProvider(std::make_unique<TestProvider>(deliver, running, false)));
        QVERIFY(!m_traffic->addProvider(nullptr));
        QVERIFY(m_traffic->addProvider(std::make_unique<TestProvider>(deliver, running)));
        QVERIFY(running);

        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        std::thread([&] { deliver({{closed}, {}}); }).join();
        QVERIFY(m_traffic->events().empty()); /* it is handled by the thread of the service */
        QTRY_COMPARE(m_traffic->events().size(), std::size_t(1));
        QVERIFY(usesDetour());

        m_traffic.reset();
        QVERIFY(!running);
    }

    /** The router doesn't know the streets of a map that is only drawn, although they are in the same place */
    void ignoresMapsWithoutRoutes() {
        const Map drawn = LimitedMap::of(m_map, {MapUse::Display});
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        for (const std::vector<Map> &maps : {std::vector<Map>{drawn, m_map}, {m_map, drawn}}) {
            m_router->setMaps(MapCollection(maps));
            m_traffic->setMaps(MapCollection(maps));
            m_traffic->update({{closed}, {}});
            QVERIFY(usesDetour());
            m_traffic->update({{}, {closed.id}});
            QVERIFY(!usesDetour());
        }
    }

    /** The items have the same ids there, but they belong to another map */
    void findsTheStreetsOfOtherMaps() {
        const auto other = [this] { return MapCollection::open({m_map.options()}); };
        const auto use = [this](const MapCollection &maps) {
            m_router->setMaps(maps);
            m_traffic->setMaps(maps);
        };
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
        use(other());
        QVERIFY(usesDetour());

        /* nothing is known about a street of the last maps, but there may be a line */
        closed.location.street = m_base->segments[1].item;
        m_traffic->update({{closed}, {}});
        QVERIFY(usesDetour());
        closed.location.line.clear();
        m_traffic->update({{closed}, {}});
        QVERIFY(!usesDetour());
        use(m_mapset);
        QVERIFY(usesDetour());

        use({});
        additionalTime();
        QCOMPARE(m_router->state().status, RouteStatus::NotFound);
        QCOMPARE(m_traffic->events().size(), std::size_t(1));
        use(m_mapset);
        QVERIFY(usesDetour());
    }

    /** The core is only busy for a moment, the last streets are used until all of them are known */
    void findsTheStreetsOfManyEvents() {
        TrafficUpdate update;
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        for (int i = 0; i < 100; i++) {
            closed.id = QString::number(i);
            update.events.push_back(closed);
        }
        m_traffic->update(update);
        QVERIFY(usesDetour());

        const auto log = std::make_shared<RecordingMap::Log>();
        log->beforeItem = [] { QThread::msleep(1); };
        const MapCollection slow({Map(std::make_shared<RecordingMap>(m_map, log), {})});
        m_traffic->setMaps(slow);
        const int items = log->count();
        QVERIFY(items > 0);
        m_traffic->setMaps(slow);
        /* events can come and go in the meantime */
        m_traffic->update({{}, {"0", "1", "99"}});
        closed.id = "new";
        m_traffic->update({{closed}, {}});
        QCOMPARE(m_traffic->events().size(), std::size_t(98));
        QTRY_VERIFY(log->count() > 10 * items);
        m_router->setMaps(slow);
        QTRY_VERIFY(usesDetour());
    }

    /** The first route on other maps already avoids what is close to it, however many events there are elsewhere */
    void knowsTheTrafficOnTheWayFirst() {
        TrafficUpdate update;
        TrafficEvent closed = event(m_directLine);
        closed.closed = true;
        closed.id = "last";
        update.events.push_back(closed);
        for (int i = 0; i < 200; i++) {
            closed.id = QString::number(i);
            closed.location.line = {{49. + i * 0.01, 11.5}, {49. + i * 0.01, 11.51}};
            update.events.push_back(closed);
        }
        m_traffic->update(update);
        QVERIFY(usesDetour());
        const int detour = m_router->result()->totalDistance;

        const auto log = std::make_shared<RecordingMap::Log>();
        log->beforeItem = [] { QThread::msleep(1); };
        const MapCollection slow({Map(std::make_shared<RecordingMap>(m_map, log), {})});
        QSignalSpy routes(m_router.get(), &Router::routeChanged);
        m_router->setMaps(slow);
        m_traffic->setMaps(slow);
        const int items = log->count();
        QTRY_VERIFY(!routes.isEmpty());
        QCOMPARE(m_router->result()->totalDistance, detour);
        QTRY_VERIFY(log->count() > items + 150);
        QTest::qWait(100);
        for (const QList<QVariant> &route : routes)
            QCOMPARE(route[0].value<std::shared_ptr<const RouteResult>>()->totalDistance, detour);
    }

    /** The plugin reports a delay after a while, which goes away again */
    void mockPluginForcesReroute() {
        QVERIFY(PluginRegistry::instance().add("traffic_mock"));
        auto *factory = PluginRegistry::instance().find<NavitTrafficFactory>("mock");
        QVERIFY(factory);
        const QString file = writeFile("events.json", R"({"events": [
            {"id": "jam", "line": ["48.1000,11.5000", "48.1000,11.5100"], "delay": 900,
             "start_after": 0.1, "expires_in": 1.0, "description": "Traffic jam"},
            {"id": "elsewhere", "line": ["47.0,10.0"], "closed": true, "severity": "severe", "direction": "both"},
            {"line": ["47.0,10.0"]},
            {"id": "no line"},
            {"id": "wrong direction", "line": ["47.0,10.0"], "direction": "up"},
            {"id": "wrong severity", "line": ["47.0,10.0"], "severity": "bad"},
            {"id": "wrong line", "line": ["abc"]}
        ]})");
        for (int i = 0; i < 5; i++) QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Skipping an event"));
        QVERIFY(m_traffic->addProvider(factory->create(file)));
        QTRY_COMPARE(m_traffic->events().size(), std::size_t(2));
        QVERIFY(usesDetour());
        QTRY_COMPARE(m_traffic->events().size(), std::size_t(1));
        QVERIFY(!usesDetour());

        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't open the file"));
        QVERIFY(!factory->create(m_dir.filePath("none.json")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read"));
        QVERIFY(!factory->create(writeFile("broken.json", "[")));
    }
};

QTEST_GUILESS_MAIN(TestTraffic)
#include "testTraffic.moc"
