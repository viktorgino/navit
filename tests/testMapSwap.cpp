#include "testMapPlugin.h"

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QThreadPool>

#include <memory>
#include <mutex>
#include <random>

#include "core/core_thread.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/track_file.h"
#include "core/tracking.h"
#include "graphics/gui/navitalternativesmodel.h"
#include "graphics/gui/navitoptionsmodel.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/navitsearchmodel.h"
#include "graphics/gui/placecontroller.h"
#include "gui_fixture.h"
#include "watched_map.h"

Q_IMPORT_PLUGIN(RecordingMapFactory)

/** For what needs some time on an idle PC already, others may keep the processor busy */
static constexpr int timeout = 60000;

/** Other maps for the whole program, while it shows, searches and drives. See also testMapCollection.cpp. */
class TestMapSwap : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    NavitController *m_controller = nullptr;
    int m_files = 0;

    static struct pcoord place(double lat, double lng) { return GuiFixture::place(lat, lng); }

    /** Copy a map of the program, so that there is another file */
    MapOptions copyOf(const char *name, const char *type) {
        const QString path = m_gui.dir.filePath(QString("copy%1-%2").arg(m_files++).arg(name));
        return QFile::copy(m_gui.dir.filePath(name), path) ? MapOptions{.type = type, .path = path} : MapOptions{};
    }

    /** Windows only deletes a file if nobody has opened it */
    static bool isDeleted(const MapOptions &map) { return QFile::remove(map.path) || !QFile::exists(map.path); }

    /** Like the program should do it: another thread opens the maps */
    void use(const std::vector<MapOptions> &options) {
        QThreadPool pool;
        pool.start([this, options] { m_navit->setMaps(MapCollection::open(options, m_navit->getMaps())); });
        pool.waitForDone();
        CoreThread::run([] {}, true);
    }

    QQuickItem *findView() const {
        QQuickItem *ret = m_gui.findItem("MapView2D");
        return ret ? ret : m_gui.findItem("MapViewGpu");
    }
    static void addViews() {
        QTest::addColumn<QByteArray>("view");
        QTest::newRow("CPU") << QByteArray("MapView2D");
#ifdef HAVE_GPU_RENDERER
        QTest::newRow("GPU") << QByteArray("MapViewGpu");
#endif
    }
    void showView(const QByteArray &view) {
        if (m_gui.findItem(view)) return;
        QVERIFY(findView()->parentItem()->setProperty("source", QUrl("qrc:/NavitGUI/" + view + ".qml")));
        QTRY_VERIFY(m_gui.findItem(view));
    }

    void startToDrive() {
        QVERIFY(m_navit->setVehicle("Driving"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed > 50);
        struct pcoord end = place(51.5, 2.105);
        m_navit->set_destination(&end, "End", 1);
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->get_route()->state().status == RouteStatus::Done, timeout);
    }
    void stopToDrive() {
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_navit->get_route()->destinationCount(), 0);
        QVERIFY(m_navit->setVehicle("Village"));
    }

   private slots:
    void initTestCase() {
        std::vector<PositionRecord> records;
        for (int i = 0; i <= 600; i++) {
            PositionRecord record;
            record.fix = {
                .coord = {51.5, 1.995 + 0.0001 * i},
                .speed = 60,
                .direction = 90,
                .valid = true,
                .timestampSecs = 1700000000 + i};
            records.push_back(record);
        }
        m_gui.writeTrack("driving.nmea", records);
        m_gui.start([this](QJsonObject &config) {
            QJsonArray vehicles = config["vehicle"].toArray();
            vehicles.append(QJsonObject{
                {"name", "Driving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("driving.nmea")}, /* again and again */
                {"interval", 50},
                {"follow", 1},
            });
            config["vehicle"] = vehicles;
            m_gui.addRoads(config);
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_controller = m_gui.engine->singletonInstance<NavitController *>("NavitGUI", "NavitController");
        QVERIFY(m_controller);
        QCOMPARE(m_navit->getMaps().all().size(), std::size_t(2));
    }

    /** A step that was found on the last map can't be continued on another one */
    void searchesOnTheNewMaps() {
        use({copyOf("map.bin", "binfile")});
        NavitSearchModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setNavit(m_controller);
        const auto choose = [&](NavitSearchModel::SearchType type, const char *text) {
            model.setSearchType(type);
            model.setSearchQuery(text);
            QTRY_VERIFY(model.rowCount() > 0);
            model.select(0);
        };
        choose(NavitSearchModel::SearchCountry, "Germany");
        choose(NavitSearchModel::SearchTown, "Alphav");
        QCOMPARE(model.property("town").toString(), "Alphaville");
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchStreet);
        model.setSearchQuery("Dorf");
        QTRY_COMPARE(model.rowCount(), 1);

        /* another map doesn't matter if this one stays */
        const MapOptions map = m_navit->getMaps().all()[0].options();
        use({map, copyOf("roads.txt", "textfile")});
        QTRY_COMPARE(model.rowCount(), 1);
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchStreet);
        QCOMPARE(model.property("town").toString(), "Alphaville");

        use({copyOf("map.bin", "binfile")});
        QTRY_COMPARE(model.getSearchType(), NavitSearchModel::SearchTown);
        QCOMPARE(model.getSearchQuery(), "Alphav");
        QCOMPARE(model.property("town").toString(), "");
        QCOMPARE(model.property("country").toString(), "Germany");
        QTRY_COMPARE(model.rowCount(), 1);
        choose(NavitSearchModel::SearchStreet, "Alphav"); /* it is the town again */
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchStreet);
        choose(NavitSearchModel::SearchStreet, "Dorf");
        QCOMPARE(model.property("street").toString(), "Dorfstra\u00dfe");

        use({});
        QTRY_COMPARE(model.getSearchType(), NavitSearchModel::SearchTown);
        QTest::qWait(50);
        QCOMPARE(model.rowCount(), 0);
        QTRY_VERIFY(isDeleted(map));
    }

    /** A search that is running begins again, nothing is shown twice */
    void continuesTheSearch() {
        const MapOptions map = copyOf("map.bin", "binfile");
        use({{.type = "recording", .path = map.path}});
        const struct pcoord c = place(48.1004, 11.502);
        PlaceController controller;
        controller.setNavit(m_controller);
        controller.select({c.x, c.y});
        QTRY_VERIFY(!controller.isSearching());
        const QString address = controller.address();
        QVERIFY(!address.isEmpty());

        std::unique_lock slow_map(RecordingMapFactory::log->gate);
        controller.select({c.x, c.y});
        QVERIFY(controller.isSearching());
        PlaceController unknown;
        unknown.setNavit(m_controller);
        unknown.select({c.x, c.y});
        /* the core can't wait for the thread that searches */
        m_navit->setMaps(MapCollection::open({copyOf("map.bin", "binfile")}));
        QTRY_VERIFY(m_navit->getMaps().all()[0].options().type == "binfile");
        QCoreApplication::processEvents();
        slow_map.unlock();
        QSignalSpy found(&controller, SIGNAL(addressChanged()));
        QTRY_COMPARE(controller.address(), address);
        QTRY_COMPARE(unknown.address(), address);
        QTest::qWait(50);
        QCOMPARE_LE(found.size(), 1);
        QTRY_VERIFY(isDeleted(map));
    }

    /** The settings show the new maps, and each of them can be switched off */
    void showsTheMapsInTheSettings() {
        const MapOptions a = copyOf("map.bin", "binfile"), b = copyOf("roads.txt", "textfile");
        use({a});
        NavitMapsModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setNavit(m_controller);
        QTRY_COMPARE(model.rowCount(), 1);
        const auto isActive = [&](int row) { return m_navit->getMaps().all()[row].isActive(); };
        model.select(0);
        QTRY_VERIFY(!isActive(0));

        /* the user doesn't have to do it again */
        use({b, a});
        QTRY_COMPARE(model.rowCount(), 2);
        QVERIFY(isActive(0));
        QVERIFY(!isActive(1));
        model.select(1);
        QTRY_VERIFY(isActive(1));
        model.select(0);
        QTRY_VERIFY(!isActive(0));
    }

    /** Also while the map is shown and there is a route with other ones to choose from */
    void closesTheFiles_data() { addViews(); }
    void closesTheFiles() {
        QFETCH(QByteArray, view);
        MapOptions map = copyOf("map.bin", "binfile"), roads = copyOf("roads.txt", "textfile");
        use({map, roads});
        showView(view);
        if (QTest::currentTestFailed()) return;
        startToDrive();
        if (QTest::currentTestFailed()) return;
        m_navit->setShowOtherRoutes(true);
        NavitAlternativesModel alternatives;
        alternatives.setNavit(m_controller);
        QTRY_COMPARE_WITH_TIMEOUT(m_navit->get_route()->routes().size(), std::size_t(3), timeout);
        QTRY_VERIFY(alternatives.rowCount() == 3);
        for (int i = 0; i < 3; i++) {
            const MapId last = m_navit->getMaps().all()[1].id();
            const MapOptions old = std::exchange(map, copyOf("map.bin", "binfile"));
            roads = copyOf("roads.txt", "textfile");
            QTest::qWait(i * 20);
            use({map, roads});
            /* the file is only free when there is the route on the new map */
            QTRY_VERIFY_WITH_TIMEOUT(isDeleted(old), timeout);
            const RouteState state = m_navit->get_route()->state();
            QCOMPARE(state.status, RouteStatus::Done);
            QVERIFY(!state.route->segments.empty());
            QVERIFY(state.route->segments[0].item.map != last);
            /* the vehicle may have passed the place where the roads begin */
            QTRY_VERIFY(alternatives.rowCount() >= 1);
        }
        m_navit->setShowOtherRoutes(false);
        stopToDrive();
    }

    /** The program goes on and shows an empty map, as if it had never had any */
    void worksWithoutMaps_data() { addViews(); }
    void worksWithoutMaps() {
        QFETCH(QByteArray, view);
        const MapOptions map = copyOf("map.bin", "binfile"), roads = copyOf("roads.txt", "textfile");
        use({map, roads});
        showView(view);
        if (QTest::currentTestFailed()) return;
        startToDrive();
        if (QTest::currentTestFailed()) return;
        const auto route = m_navit->get_route()->result();
        use({});
        QTRY_COMPARE(m_navit->get_route()->state().status, RouteStatus::NotFound);
        QTest::qWait(200);
        QVERIFY(!m_gui.window->grabWindow().isNull());
        bool hasStreet = true;
        CoreThread::run([&] { hasStreet = m_navit->get_tracking()->current().matchedItem.has_value(); }, true);
        QVERIFY(!hasStreet);
        use({{.type = "binfile", .path = m_gui.dir.filePath("missing.bin")}, map, roads});
        QCOMPARE(m_navit->getMaps().all().size(), std::size_t(2));
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->get_route()->state().status == RouteStatus::Done, timeout);
        QVERIFY(m_navit->get_route()->result() != route);
        stopToDrive();
    }

    /** Everybody who uses the maps is busy. A map that is used after it was closed ends the program, see WatchedMap. */
    void replacesTheMapsAtAnyTime_data() { addViews(); }
    void replacesTheMapsAtAnyTime() {
        QFETCH(QByteArray, view);
        const auto counts = std::make_shared<WatchedMap::Counts>();
        const MapOptions map{.type = "binfile", .path = m_gui.dir.filePath("map.bin")};
        const MapOptions roads{.type = "textfile", .path = m_gui.dir.filePath("roads.txt")};
        use({});
        showView(view);
        if (QTest::currentTestFailed()) return;
        m_navit->setMaps(MapCollection({WatchedMap::open(map, counts), WatchedMap::open(roads, counts)}));
        startToDrive();
        if (QTest::currentTestFailed()) return;
        m_navit->setShowOtherRoutes(true);
        NavitAlternativesModel alternatives;
        alternatives.setNavit(m_controller);
        NavitMapsModel maps;
        maps.setNavit(m_controller);
        NavitSearchModel search;
        search.setNavit(m_controller);
        NavitPOIModel pois;
        pois.setNavit(m_controller);
        PlaceController address;
        address.setNavit(m_controller);

        std::mt19937 random(1);
        const auto number = [&](int max) { return std::uniform_int_distribution<int>(0, max)(random); };
        std::atomic<int> routes = 0;
        QObject receiver;
        connect(m_navit->get_route(), &Router::routeChanged, &receiver, [&] { ++routes; }, Qt::DirectConnection);
        int swaps = 0;
        QElapsedTimer time;
        time.start();
        while (!time.hasExpired(4000) || (routes < 3 && !time.hasExpired(timeout))) {
            const Map last = m_navit->getMaps().all().empty() ? Map() : m_navit->getMaps().all()[0];
            std::vector<Map> next;
            if (last && number(2) == 0) next.push_back(last);
            if (number(9)) next.push_back(WatchedMap::open(map, counts));
            if (number(9)) next.push_back(WatchedMap::open(roads, counts));
            m_navit->setMaps(MapCollection(std::move(next)));
            swaps++;
            const struct pcoord c = place(48.1004 + number(9) * 0.001, 11.502);
            switch (number(5)) {
                case 0:
                    search.setSearchType(NavitSearchModel::SearchTown);
                    search.setSearchQuery(QString("A") + QChar('a' + number(20)));
                    break;
                case 1:
                    address.select({c.x, c.y});
                    break;
                case 2:
                    pois.search("");
                    break;
                case 3:
                    if (maps.rowCount() > 0) maps.select(number(maps.rowCount() - 1));
                    break;
                case 4:
                    m_gui.window->requestUpdate();
                    break;
                default:
                    if (alternatives.rowCount() > 1) alternatives.select(1);
            }
            QTest::qWait(number(3) ? number(20) : number(300));
        }
        qInfo() << swaps << "collections and" << routes.load() << "routes";
        QCOMPARE_GE(routes.load(), 3);
        disconnect(m_navit->get_route(), nullptr, &receiver, nullptr);

        m_navit->setMaps(MapCollection({WatchedMap::open(map, counts), WatchedMap::open(roads, counts)}));
        CoreThread::run([] {}, true);
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->get_route()->state().status == RouteStatus::Done, timeout);
        QTRY_COMPARE_WITH_TIMEOUT(counts->open(), 2, timeout);
        m_navit->setShowOtherRoutes(false);
        stopToDrive();
        use({});
        QTRY_COMPARE_WITH_TIMEOUT(counts->open(), 0, timeout);
    }

    void cleanupTestCase() {
        m_gui.stop();
        QCOMPARE(m_gui.warnings, QStringList());
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestMapSwap test;
    return QTest::qExec(&test, argc, argv);
}

#include "testMapSwap.moc"
