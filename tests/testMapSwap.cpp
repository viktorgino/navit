#include "testMapPlugin.h"

#include <QAbstractItemModelTester>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QThreadPool>

#include <atomic>
#include <memory>
#include <mutex>
#include <random>
#include <semaphore>

#include "core/core_thread.h"
#ifdef NAVIT_USE_MAP_MANAGER
#include "core/map_manager.h"
#endif
#include "core/map_swapper.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/track_file.h"
#include "core/tracking.h"
#include "graphics/graphics_qt.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/navitalternativesmodel.h"
#include "graphics/gui/navitoptionsmodel.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/navitsearchmodel.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "indexed_package.h"
#include "limited_map.h"
#include "package_folder.h"
#include "signal_counter.h"
#include "vector_map.h"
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

    /** Windows can't delete a file that is still open. Linux can, so there it has to be closed first. */
    static bool isDeleted(const MapOptions &map) {
        /* the copies of all other tests are made from these */
        const QString name = QFileInfo(map.path).fileName();
        if (name == QLatin1String("map.bin") || name == QLatin1String("roads.txt")) {
            qCritical() << "This isn't a copy:" << map.path;
            return false;
        }
#ifdef Q_OS_LINUX
        const QFileInfoList files = QDir("/proc/self/fd").entryInfoList(QDir::Files | QDir::System | QDir::Hidden);
        if (std::ranges::any_of(files, [&](const QFileInfo &file) { return file.symLinkTarget() == map.path; }))
            return false;
        QFile mapped("/proc/self/maps");
        if (!mapped.open(QFile::ReadOnly) || mapped.readAll().contains(QFile::encodeName(map.path))) return false;
#endif
        return QFile::remove(map.path) || !QFile::exists(map.path);
    }

    /** A place where a disk can be mounted. A junction on Windows, everybody can make these. */
    static bool mount(const QString &disk, const QString &place) {
#ifdef Q_OS_WIN
        QProcess process;
        process.start("cmd", {"/c", "mklink", "/J", QDir::toNativeSeparators(place), QDir::toNativeSeparators(disk)});
        return process.waitForFinished(timeout) && process.exitCode() == 0;
#else
        return QFile::link(disk, place);
#endif
    }
    static bool unmount(const QString &place) {
#ifdef Q_OS_WIN
        return QDir().rmdir(place);
#else
        return QFile::remove(place);
#endif
    }

    /** Another thread opens the maps like in the program, but this waits for it */
    void use(const std::vector<MapOptions> &options) {
        QThreadPool pool;
        pool.start([this, options] { m_navit->setMaps(MapCollection::open(options, m_navit->getMaps())); });
        pool.waitForDone();
        CoreThread::run([] {}, true);
    }

    /** Which maps are used now */
    QStringList paths() const {
        QStringList ret;
        const MapCollection maps = m_navit->getMaps(); /* the loop wouldn't keep a temporary one */
        for (const Map &map : maps.all()) ret << map.options().path;
        return ret;
    }

    QString installedMap() const { return m_gui.dir.filePath("maps/xx-installed/2026110101-car"); }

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
        QTRY_COMPARE(m_gui.destinationCount(), 0);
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
        records.front().fix.coord = {51.5, 1.9985};
        records.front().fix.speed = 30;
        m_gui.writeTrack("close.nmea", {records.front()});
        QVERIFY(PackageFolder("xx-installed").write(installedMap()));
        const QString off = m_gui.dir.filePath("maps/xx-off/2026110101-car");
        QVERIFY(PackageFolder("xx-off").write(off));
        m_gui.start([this, off](QJsonObject &config) {
            QJsonArray vehicles = config["vehicle"].toArray();
            vehicles.append(QJsonObject{
                {"name", "Driving"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("driving.nmea")}, /* again and again */
                {"interval", 50},
                {"follow", 1},
            });
            /* it is always as close to the end of West Village */
            vehicles.append(QJsonObject{
                {"name", "Close"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("close.nmea")},
                {"interval", 200},
                {"follow", 1},
            });
            config["vehicle"] = vehicles;
            m_gui.addRoads(config);
            /* a map that the user has switched off isn't used again because it is in the folder for installed ones */
            QJsonArray mapsets = config["mapsets"].toArray();
            QJsonObject mapset = mapsets[0].toObject();
            QJsonArray maps = mapset["maps"].toArray();
            maps.append(QJsonObject{{"type", "package"}, {"data", off}, {"enabled", false}});
            mapset["maps"] = maps;
            mapsets[0] = mapset;
            config["mapsets"] = mapsets;
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_controller = m_gui.engine->singletonInstance<NavitController *>("NavitGUI", "NavitController");
        QVERIFY(m_controller);
        QCOMPARE(m_navit->getMaps().all().size(), std::size_t(3));
    }

    /** What is in the folder for installed maps doesn't need an entry in the configuration */
    void opensInstalledMaps() {
        QCOMPARE(paths().last(), installedMap());
#ifdef NAVIT_USE_MAP_MANAGER
        MapManager *const manager = m_navit->getMapManager();
        QVERIFY(manager);
        QTRY_VERIFY(manager->isLoaded());
        QCOMPARE(int(manager->region("xx-installed")->state), int(MapState::Installed));
        QVERIFY(!manager->catalog());
        /* the next tests use other maps, and these ones shouldn't come back then */
        QTRY_VERIFY(manager->region("xx-installed")->is_used);
        QVERIFY(!manager->region("xx-off")->is_used);
        QVERIFY(!manager->showsInstalledMaps());
#endif
    }

#ifdef NAVIT_USE_MAP_MANAGER
    /** Without another start. The rest of the maps isn't opened again, and nobody is disturbed shortly before he has to
     * do something. */
    void usesTheNewBuild() {
        MapManager *const manager = m_navit->getMapManager();
        const MapCollection before = m_navit->getMaps();
        QVERIFY(m_navit->setVehicle("Close"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed > 20);
        struct pcoord end = place(51.5, 2.0);
        m_navit->set_destination(&end, "End", 1);
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->get_route()->state().status == RouteStatus::Done, timeout);
        QTRY_VERIFY(m_navit->get_navigation()->nextManeuver().has_value());

        SignalCounter changes(&m_navit->getSignals(), &NavitSignals::mapsChanged);
        const QString next = m_gui.dir.filePath("maps/xx-installed/2026120101-car");
        QVERIFY(PackageFolder("xx-installed", "Testland", 2026120101).write(next));
        manager->storageChanged(); /* it looks what is there */
        QTRY_COMPARE_WITH_TIMEOUT(int(manager->swap()), int(MapSwapState::Maneuver), timeout);
        QVERIFY(!manager->region("xx-installed")->is_used);
        QCOMPARE(manager->region("xx-installed")->installed_build, 2026120101);
        QVERIFY(m_navit->getMaps() == before);

        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_COMPARE_WITH_TIMEOUT(paths().last(), next, timeout);
        QTRY_VERIFY_WITH_TIMEOUT(manager->region("xx-installed")->is_used, timeout);
        QTRY_COMPARE(int(manager->swap()), int(MapSwapState::Done));
        const MapCollection now = m_navit->getMaps();
        QCOMPARE(now.all().size(), before.all().size());
        for (std::size_t i = 0; i + 1 < now.all().size(); i++) QVERIFY(now.all()[i] == before.all()[i]);
        QCOMPARE(changes.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(m_navit->get_route()->state().status == RouteStatus::Done, timeout);
        QCOMPARE(m_gui.destinationCount(), 1);
        m_navit->set_destination(nullptr, nullptr, 0);
    }

    /** Navit goes on with the other maps and tells it once, also to somebody who has no route */
    void tellsThatACardIsGone() {
        const QString disk = m_gui.dir.filePath("disk"), card = m_gui.dir.filePath("maps/xx-card");
        QVERIFY(PackageFolder("xx-card", "Cardland").write(disk + "/2026110101-car"));
        const QStringList before = paths();
        QVERIFY(mount(disk, card));
        m_navit->getMapManager()->storageChanged();
        QTRY_COMPARE_WITH_TIMEOUT(paths().size(), before.size() + 1, timeout);
        const auto *notice = m_gui.layout->findChild<QQuickItem *>("noRoute");
        QVERIFY(notice && !notice->isVisible());
        const auto *state = m_gui.layout->findChild<NavigationState *>();
        QSignalSpy notices(state, SIGNAL(noticed(QString)));
        QVERIFY(notices.isValid());

        QVERIFY(unmount(card));
        QTRY_COMPARE_WITH_TIMEOUT(paths(), before, timeout);
        QTRY_COMPARE(notices.size(), 1);
        QTRY_VERIFY(notice->isVisible());
        QCOMPARE(notices[0][0].toString(), "The map 'Cardland' isn't there any more.");
        QVERIFY(m_navit->getMaps().problems().contains("The map 'Cardland' isn't there any more."));
        QVERIFY(!m_gui.window->grabWindow().isNull());

        QVERIFY(mount(disk, card));
        QTRY_COMPARE_WITH_TIMEOUT(paths().size(), before.size() + 1, timeout);
        QVERIFY(!m_navit->getMaps().problems().contains("The map 'Cardland' isn't there any more."));
        QVERIFY(unmount(card));
        QTRY_COMPARE_WITH_TIMEOUT(paths(), before, timeout);
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), timeout);
        QCOMPARE(notices.size(), 1);
        /* The manager sees it a bit later, and asks for other maps then. These would replace the ones of the next test.
         */
        const MapManager *const manager = m_navit->getMapManager();
        QTRY_VERIFY_WITH_TIMEOUT(!manager->region("xx-card"), timeout);
        QTRY_COMPARE_WITH_TIMEOUT(int(manager->swap()), int(MapSwapState::Done), timeout);
    }
#endif

    /** The streets of the new map have other numbers, but the driver still wants to go the same way */
    void keepsTheChosenWay() {
        use({copyOf("map.bin", "binfile"), copyOf("roads.txt", "textfile")});
        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        NavitAlternativesModel alternatives;
        alternatives.setNavit(m_controller);
        struct pcoord end = place(51.5, 2.105);
        m_navit->set_destination(&end, "End", 1);
        const Router *router = m_navit->get_route();
        const auto way = [&] {
            const std::shared_ptr<const RouteResult> route = router->result();
            std::vector<PointList> ret;
            for (const RouteSegment &segment : route->segments) ret.push_back(segment.coords);
            return ret;
        };
        QTRY_COMPARE_WITH_TIMEOUT(alternatives.rowCount(), 3, timeout);
        const std::vector<PointList> usual = way();
        alternatives.select(2);
        QTRY_VERIFY(way() != usual);
        const std::vector<PointList> chosen = way();
        /* the second one comes before all other routes on the first one are known */
        for (int i = 0; i < 3; i++) {
            const MapId last = m_navit->getMaps().all()[1].id();
            use({m_navit->getMaps().all()[0].options(), copyOf("roads.txt", "textfile")});
            if (i == 1) use({m_navit->getMaps().all()[0].options(), copyOf("roads.txt", "textfile")});
            QTRY_VERIFY_WITH_TIMEOUT(
                router->state().status == RouteStatus::Done && router->result()->segments[0].item.map != last &&
                    way() == chosen,
                timeout);
            QVERIFY(!router->result()->isUsual);
        }
        stopToDrive();
    }

    /** The user interface doesn't have to wait, and only the last maps count */
    void opensMaps() {
        const MapOptions a = copyOf("map.bin", "binfile"), b = copyOf("map.bin", "recording"),
                         c = copyOf("map.bin", "recording"), missing{.type = "binfile", .path = "missing.bin"};
        m_navit->openMaps({a, missing});
        QTRY_COMPARE(paths(), QStringList{a.path});
        const Map first = m_navit->getMaps().all()[0];
        m_navit->openMaps({b, a});
        QTRY_COMPARE(paths(), QStringList({b.path, a.path}));
        QVERIFY(m_navit->getMaps().all()[1] == first);

        std::binary_semaphore slow_disk(0);
        std::atomic<int> opened = 0;
        const auto finished = qScopeGuard([&] {
            slow_disk.release();
            use({});
            QThread::msleep(20);
            RecordingMapFactory::beforeOpen = [] {};
        });
        use({});
        RecordingMapFactory::beforeOpen = [&] {
            if (++opened == 1) slow_disk.acquire();
        };
        SignalCounter changes(&m_navit->getSignals(), &NavitSignals::mapsChanged);
        m_navit->openMaps({b, c});
        QTRY_COMPARE(opened, 1);
        QCOMPARE(paths(), QStringList());
        m_navit->openMaps({c});
        m_navit->openMaps({a});
        CoreThread::run([] {}, true);
        slow_disk.release();
        QTRY_COMPARE(paths(), QStringList{a.path});
        QTest::qWait(50);
        QCOMPARE(paths(), QStringList{a.path});
        QCOMPARE(opened, 1);
        QCOMPARE(changes.count(), 1);

        /* maps that are set in the meantime are newer, too */
        opened = 0;
        m_navit->openMaps({b});
        QTRY_COMPARE(opened, 1);
        m_navit->setMaps({});
        QTRY_COMPARE(paths(), QStringList());
        slow_disk.release();
        QTest::qWait(50);
        QCOMPARE(paths(), QStringList());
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

        std::unique_lock slow_map = RecordingMapFactory::log->stop();
        controller.select({c.x, c.y});
        QVERIFY(controller.isSearching());
        PlaceController unknown;
        unknown.setNavit(m_controller);
        unknown.select({c.x, c.y});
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

    /** If its file for the search is missing or damaged, the tiles still have the name of the street */
    void showsTheAddressOfAPackageWithoutAnIndex() {
        const struct pcoord c = place(48.1004, 11.502);
        const TileAddress tile = VectorMap::tileAt({c.x, c.y}, 14);
        PackageFolder package("xx-one", "One");
        std::vector<VectorMap::Feature> streets;
        for (int y = 0; y < 4096; y += 100)
            streets.push_back(
                {VectorMap::Kind::Lines, {{"type", "street_1_city"}, {"name", "Tile Street"}}, {{{0, y}, {4096, y}}}});
        package.archive.tile(tile) = VectorMap::layer(streets);
        package.describeFiles();
        package.search.clear();
        const MapOptions map{.type = "package", .path = m_gui.dir.filePath("without_index")};
        QVERIFY(package.write(map.path));
        use({map});
        QVERIFY(m_navit->getMaps().maps(MapUse::Search).empty());
        PlaceController controller;
        controller.setNavit(m_controller);
        controller.select({c.x, c.y});
        QTRY_COMPARE(controller.address(), "Tile Street");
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

    /** The name of a region is enough. A problem is told there, because that isn't important for who is driving. */
    void showsPackagesInTheSettings() {
        PackageFolder good("xx-one", "One"), damaged("xx-two", "Two");
        damaged.tiles.chop(1);
        const QString folder = m_gui.dir.filePath("settings");
        QVERIFY(good.write(folder + "/one") && damaged.write(folder + "/two"));
        const MapOptions one{.type = "package", .path = folder + "/one"},
            two{.type = "package", .path = folder + "/two"};
        NavitMapsModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setNavit(m_controller);
        const auto shown = [&] {
            QStringList ret;
            for (int row = 0; row < model.rowCount(); row++)
                ret << model.data(model.index(row), NavitOptionsModel::NameRole).toString();
            return ret;
        };
        use({one});
        QTRY_COMPARE(shown(), QStringList{"One"});
        const Map map = m_navit->getMaps().all()[0];
        /* also if the maps are still the same ones */
        QTest::ignoreMessage(QtCriticalMsg, QRegularExpression("Can't open the map .*two: Two, map: the file has"));
        use({one, two});
        QTRY_COMPARE(shown(), QStringList({"One", "Two, map: the file has the wrong size"}));
        QVERIFY(m_navit->getMaps().all()[0] == map);
        QCOMPARE(model.activeCount(), 1);
        model.select(1); /* there is nothing to switch on */
        model.select(0);
        QTRY_VERIFY(!map.isActive());
        /* the core thread tells it a bit later */
        QTRY_COMPARE(model.activeCount(), 0);
        use({one});
        QTRY_COMPARE(shown(), QStringList{"One"});
    }

    /** The map is loaded in steps, and the view can change before it is drawn */
    void pictureKnowsItsOwnView() {
        showView("MapView2D");
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().valid);
        findView()->setProperty("followVehicle", false);
        const auto finished = qScopeGuard([&] { findView()->setProperty("followVehicle", true); });
        CoreThread::run([] {}, true);
        struct pcoord center = place(48.1, 11.5);
        const Point2i shown = {center.x, center.y};
        m_navit->set_center(&center, 0);
        const auto &graphics = static_cast<const GraphicsQt &>(m_controller->getGraphics());
        const auto is_shown = [&] {
            const std::optional<Transform> view = graphics.frame().view;
            return view && view->center() == shown;
        };
        QTRY_VERIFY(is_shown());

        Point2i moved;
        qint64 last = 0;
        CoreThread::run(
            [&] {
                last = graphics.frame().map.cacheKey();
                m_navit->draw_async(1);
                /* it isn't loaded again for that */
                m_navit->set_center_cursor_draw();
                moved = m_navit->get_trans()->center();
            },
            true);
        QVERIFY(moved != shown);
        QTRY_VERIFY(graphics.frame().map.cacheKey() != last);
        QVERIFY(is_shown());
        QTRY_COMPARE(m_controller->mapCenter(), (MapCoord{shown, projection_mg}));
    }

    /** A new build of a region replaces the last one while it is shown, whose folder can be deleted then */
    void replacesPackages_data() { addViews(); }
    void replacesPackages() {
        QFETCH(QByteArray, view);
        use({});
        showView(view);
        if (QTest::currentTestFailed()) return;
        struct pcoord center = place(48.1, 11.5);
        m_navit->set_center(&center, 0);
        const TileAddress tile = VectorMap::tileAt({center.x, center.y}, 14);
        const auto write = [&](const char *region, const char *edge, qint64 build) {
            PackageFolder package(region, region, build, edge);
            package.archive.tiles.clear();
            for (std::uint32_t i = 0; i < 25; i++) {
                /* enough that it takes some time */
                std::vector<VectorMap::Feature> streets;
                for (int j = 0; j < 100; j++) {
                    streets.push_back(
                        {VectorMap::Kind::Lines,
                         {{"type", "street_1_city"}, {"name", region}},
                         {{{0, j * 40}, {4096, j * 40}}}});
                }
                package.archive.tile({14, tile.x + i % 5 - 2, tile.y + i / 5 - 2}) = VectorMap::layer(streets);
            }
            package.describeFiles();
            const QString path = m_gui.dir.filePath(QString("%1-%2").arg(region).arg(m_files++));
            return package.write(path) ? MapOptions{.type = "package", .path = path} : MapOptions{};
        };
        const auto isDeletedWithItsTiles = [](const MapOptions &package) {
            return isDeleted({.path = package.path + "/tiles.pmtiles"}) && QDir(package.path).removeRecursively();
        };
        const MapOptions neighbour = write("xx-two", "complete", 2026110101);
        MapOptions last = write("xx-one", "cut", 2026110101);
        m_navit->openMaps({last, neighbour});
        QTRY_COMPARE(paths(), QStringList({last.path, neighbour.path}));
        for (int i = 1; i <= 10; i++) {
            const MapOptions next = write("xx-one", i % 2 ? "complete" : "cut", 2026110101 + i);
            const std::vector<MapOptions> maps = i % 3 ? std::vector{next, neighbour} : std::vector{next};
            m_navit->openMaps(maps);
            QTRY_COMPARE(paths().first(), next.path);
            QTest::qWait(i * 7 % 50);
            QTRY_VERIFY_WITH_TIMEOUT(isDeletedWithItsTiles(last), timeout);
            last = next;
            m_gui.window->requestUpdate();
        }
        use({});
        QTRY_VERIFY(isDeletedWithItsTiles(last));
        QTRY_VERIFY(isDeletedWithItsTiles(neighbour));
    }

    /** A map that isn't drawn is in the settings, too, and can be switched off and on again */
    void switchesMapsThatAreNotDrawn() {
        const Map map = LimitedMap::of(Map::open(copyOf("roads.txt", "textfile")), {MapUse::Route});
        m_navit->setMaps(MapCollection({map}));
        NavitMapsModel model;
        model.setNavit(m_controller);
        const auto isShown = [&] {
            return model.rowCount() == 1 && model.data(model.index(0), NavitOptionsModel::ActiveRole).toBool();
        };
        QTRY_VERIFY(isShown());
        QVERIFY(map.isActive(MapUse::Route));
        model.select(0);
        QTRY_VERIFY(!isShown());
        QVERIFY(!map.isActive(MapUse::Route));
        model.select(0);
        QTRY_VERIFY(isShown());
        QVERIFY(map.isActive(MapUse::Route));
    }

    /** Maps that can only be drawn are like none for everything else, and are not in the way of the other ones */
    void usesMapsForWhatTheyHave() {
        const Map all[] = {Map::open(copyOf("map.bin", "binfile")), Map::open(copyOf("roads.txt", "textfile"))};
        std::vector<Map> maps;
        for (const Map &map : all) maps.push_back(LimitedMap::of(map, {MapUse::Display}));
        m_navit->setMaps(MapCollection(maps));
        QTRY_COMPARE(m_navit->getMaps().maps().size(), std::size_t(2));

        const struct pcoord house = place(48.1004, 11.502), end = place(51.5, 2.105);
        PlaceController controller;
        controller.setNavit(m_controller);
        const auto address = [&] {
            controller.clear();
            controller.select({house.x, house.y});
            return QTest::qWaitFor([&] { return !controller.isSearching(); }) ? controller.address() : "searching";
        };
        NavitPOIModel pois;
        pois.setNavit(m_controller);
        const auto find_pois = [&] {
            pcoord center = house;
            m_navit->set_center(&center, 0);
            CoreThread::run([] {}, true);
            /* the item of the map tells this for the picture that is shown */
            m_controller->setMapCenter({{center.x, center.y}, center.pro});
            QSignalSpy finished(pois.findChild<SearchService *>(), &SearchService::finished);
            pois.search("", "", 100000);
            return finished.wait(timeout) ? pois.rowCount() : -1;
        };
        NavitSearchModel towns;
        towns.setNavit(m_controller);
        const auto find_towns = [&] {
            towns.setSearchType(NavitSearchModel::SearchCountry);
            towns.setSearchQuery("Germany");
            if (!QTest::qWaitFor([&] { return towns.rowCount() > 0; })) return -1;
            towns.select(0);
            towns.setSearchQuery("Alphav");
            QTest::qWait(400); /* it begins a bit later than the user has typed */
            return towns.rowCount();
        };
        QCOMPARE(address(), "");
        QCOMPARE(find_pois(), 0);
        QCOMPARE(find_towns(), 0);

        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        pcoord destination = end;
        m_navit->set_destination(&destination, "End", 1);
        QTRY_COMPARE(m_navit->get_route()->state().status, RouteStatus::NotFound);
        QTRY_COMPARE(m_gui.findItem("RoutePreview")->property("message").toString(), "No route found");

        for (const Map &map : all) maps.push_back(map);
        m_navit->setMaps(MapCollection(maps));
        QTRY_COMPARE_WITH_TIMEOUT(m_navit->get_route()->state().status, RouteStatus::Done, timeout);
        const std::shared_ptr<const RouteResult> route = m_navit->get_route()->result();
        QVERIFY(!route->segments.empty());
        for (const RouteSegment &segment : route->segments) QVERIFY(segment.item.map == all[1].id());
        QVERIFY(!address().isEmpty());
        QCOMPARE_GT(find_pois(), 0);
        find_towns();
        QTRY_COMPARE(towns.rowCount(), 1);
        const int found = find_pois();
        m_navit->setMaps(MapCollection({all[0], all[1]}));
        QTRY_COMPARE(m_navit->getMaps().all().size(), std::size_t(2));
        QCOMPARE(find_pois(), found);
        stopToDrive();
    }

    /** @param count The first one has a name, the others are the ones that are further away */
    static std::shared_ptr<MemoryPlaceIndex> petrolStations(int count) {
        auto ret = std::make_shared<MemoryPlaceIndex>();
        for (int i = 0; i < count; i++) {
            ret->add(
                {.type = PlaceIndex::Type::Poi,
                 .item = ItemType::fromName("poi_fuel"),
                 .tag = "amenity=fuel",
                 .names = i ? QStringList() : QStringList{"First"},
                 .street = QString("Street %1").arg(i),
                 .town = "Alphastadt",
                 .country = "DE",
                 .postcode = "80331",
                 .position = {48.1004 + 0.0001 * i, 11.502}});
        }
        return ret;
    }
    static Map packageOf(std::shared_ptr<const PlaceIndex> index) {
        return IndexedPackage::of(std::move(index), {{{48, 11}, {49, 12}}});
    }
    void showMapAt(double lat, double lng) {
        pcoord center = place(lat, lng);
        m_navit->set_center(&center, 0);
        CoreThread::run([] {}, true);
        /* the item of the map tells this for the picture that is shown */
        m_controller->setMapCenter({{center.x, center.y}, center.pro});
    }

    /** The list for the button gets longer when somebody scrolls to its end */
    void listsPlacesOfAPackage() {
        const Map package = packageOf(petrolStations(120));
        const Map map = Map::open(copyOf("map.bin", "binfile"));
        m_navit->setMaps(MapCollection({map, package}));
        QQuickItem *drawer = m_gui.findItem("SearchDrawer");
        NavitPOIModel *pois = drawer->findChild<SearchController *>()->pois();
        const QAbstractItemModelTester tester(pois);
        m_gui.layout->setState("searchDrawerOpen");
        const auto close = qScopeGuard([&] {
            QMetaObject::invokeMethod(drawer, "close");
            m_gui.layout->setState("");
        });
        const auto search = [&](const char *type, const char *title) {
            showMapAt(48.1004, 11.502); /* the vehicle may have moved it */
            return QMetaObject::invokeMethod(drawer, "searchPOIs", QVariant(type), QVariant(title));
        };
        const auto text = [&](int row, int role) { return pois->data(pois->index(row), role).toString(); };
        QVERIFY(search("poi_fuel", "Petrol Station"));
        QTRY_VERIFY(pois->property("complete").toBool());
        QCOMPARE(pois->rowCount(), 50);
        QCOMPARE(text(0, NavitPOIModel::NameRole), "First");
        QCOMPARE(text(0, NavitPOIModel::DetailRole), "Near Street 0, Alphastadt");
        QCOMPARE(text(1, NavitPOIModel::NameRole), "Petrol Station");
        QCOMPARE(text(1, NavitPOIModel::LabelRole), "Petrol Station, Near Street 1, 80331 Alphastadt, Germany");
        QCOMPARE(text(1, NavitPOIModel::DistanceRole), "10 m");
        QCOMPARE(pois->reference(1), (PlaceRef{package.id(), 2}));
        QVERIFY(!pois->reference(50));

        QQuickItem *list = nullptr;
        for (QQuickItem *item : GuiFixture::findItems(drawer, "GlanceList")) {
            if (item->isVisible() && item->property("model").value<QObject *>() == pois) list = item;
        }
        QVERIFY(list);
        QTest::qWait(300);
        QCOMPARE(pois->rowCount(), 50); /* only if somebody needs them */
        for (const int count : {100, 120}) {
            QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
            QTRY_COMPARE(pois->rowCount(), count);
        }
        for (int i = 0; i < 120; i++) QCOMPARE(pois->reference(i).row, i + 1);
        QVERIFY(!pois->canFetchMore({}));

        /* The package has no hotels. Its border is close, so the other map was asked as well, but not that far. */
        const auto is_shown = [&](const QString &message) {
            return std::ranges::any_of(GuiFixture::findItems(drawer, "QQuickText"), [&](const QQuickItem *item) {
                return item->isVisible() && item->property("text").toString() == message;
            });
        };
        QVERIFY(search("poi_hotel", "Hotel"));
        QTRY_VERIFY(is_shown("Nothing found within 15 km"));
        QCOMPARE(pois->rowCount(), 0);
        QVERIFY(!pois->reference(0));

        /* the reason is another one if nobody has looked for them */
        m_navit->setMaps(MapCollection({packageOf(nullptr)}));
        QVERIFY(search("poi_hotel", "Hotel"));
        QTRY_VERIFY(is_shown("The map of Testland can't be searched"));
        m_navit->setMaps(MapCollection({IndexedPackage::of(petrolStations(1), {{{20, 11}, {21, 12}}})}));
        QVERIFY(search("poi_hotel", "Hotel"));
        QTRY_VERIFY(is_shown("No map of this place can be searched"));
    }

    /** The rest of the list comes as soon as the disk is fast enough */
    void listsMorePlacesLater() {
        const auto index = petrolStations(120);
        m_navit->setMaps(MapCollection({packageOf(index)}));
        NavitPOIModel pois;
        pois.setNavit(m_controller);
        showMapAt(48.1004, 11.502);
        pois.search("poi_fuel", "Petrol Station");
        QTRY_VERIFY(pois.canFetchMore({}));
        index->is_broken = true;
        pois.fetchMore({});
        QTRY_VERIFY(!pois.findChild<SearchService *>()->isRunning());
        QCOMPARE(pois.rowCount(), 50);
        QVERIFY(!pois.canFetchMore({})); /* the view would ask again and again */
        index->is_broken = false;
        QTRY_VERIFY(pois.canFetchMore({}));
        pois.fetchMore({});
        QTRY_COMPARE(pois.rowCount(), 100);
    }

    /** The maps can be replaced while the index is asked, and after that */
    void listsPlacesWhileThePackageIsRemoved() {
        const Map map = Map::open(copyOf("map.bin", "binfile"));
        auto index = petrolStations(120);
        std::counting_semaphore<2> asked(0), go_on(0);
        std::atomic<bool> waits = true;
        index->asked = [&] {
            if (!waits.exchange(false)) return;
            asked.release();
            go_on.acquire();
        };
        NavitPOIModel pois;
        pois.setNavit(m_controller);
        const auto stop = qScopeGuard([&] { go_on.release(); }); /* also if something fails */
        const QAbstractItemModelTester tester(&pois);
        const auto search = [&] {
            showMapAt(48.1004, 11.502); /* the vehicle may have moved it */
            pois.search("poi_fuel", "Petrol Station");
        };
        const std::weak_ptr<MemoryPlaceIndex> closed = index;
        m_navit->setMaps(MapCollection({packageOf(index), map}));
        search();
        asked.acquire();
        index.reset();
        m_navit->setMaps(MapCollection({map}));
        CoreThread::run([] {}, true);
        QTest::qWait(20);
        QVERIFY(!closed.expired()); /* it is still read */
        go_on.release();
        QTRY_VERIFY(pois.property("complete").toBool());
        QTRY_VERIFY(closed.expired());
        QVERIFY(pois.rowCount() > 0 && pois.rowCount() < 50);
        QVERIFY(!pois.reference(0) && !pois.canFetchMore({}));

        /* what was found stays, but there can't be more of it */
        m_navit->setMaps(MapCollection({packageOf(petrolStations(120)), map}));
        search();
        QTRY_VERIFY(pois.canFetchMore({}));
        m_navit->setMaps(MapCollection({map}));
        CoreThread::run([] {}, true);
        QTest::qWait(0);
        pois.fetchMore({});
        QTRY_VERIFY(!pois.findChild<SearchService *>()->isRunning());
        QCOMPARE(pois.rowCount(), 50);
        QVERIFY(!pois.canFetchMore({}));

        /* somebody can only be told about a package that can't be read */
        index = petrolStations(1);
        index->is_broken = true;
        m_navit->setMaps(MapCollection({packageOf(index)}));
        search();
        QTRY_VERIFY(pois.property("complete").toBool());
        QCOMPARE(pois.rowCount(), 0);
        QCOMPARE(pois.failedRegion(), "Testland");
    }

    /** Without the streets there is no other route than the current one, and the driver has to know that */
    void hasNoOtherRouteWithoutTheStreets() {
        use({copyOf("map.bin", "binfile"), copyOf("roads.txt", "textfile")});
        QVERIFY(m_navit->setVehicle("Village"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed < 1);
        NavitAlternativesModel alternatives;
        alternatives.setNavit(m_controller);
        struct pcoord end = place(51.5, 2.105);
        m_navit->set_destination(&end, "End", 1);
        QTRY_COMPARE_WITH_TIMEOUT(alternatives.rowCount(), 3, timeout);

        const auto setActive = [&](bool active) {
            m_navit->setMapActive(m_navit->getMaps().all()[1], active);
            CoreThread::run([] {}, true);
        };
        setActive(false);
        QCOMPARE(alternatives.rowCount(), 3); /* the route stays until something else is wanted */
        m_navit->setAvoided(RoadKind::Motorway, true);
        QTRY_COMPARE(m_navit->get_route()->state().status, RouteStatus::NotFound);
        QTRY_COMPARE(alternatives.rowCount(), 1);
        QQuickItem *preview = m_gui.findItem("RoutePreview");
        QTRY_COMPARE(preview->property("hint").toString(), "No route found on the new maps");
        end = place(51.5, 2.1);
        m_navit->set_destination(&end, "Other end", 1);
        QTRY_COMPARE(alternatives.rowCount(), 0);
        QTRY_COMPARE(preview->property("message").toString(), "No route found");
        for (int row = 0; row < 3; row++) alternatives.select(row);

        setActive(true);
        m_navit->setAvoided(RoadKind::Motorway, false);
        m_navit->setAvoided(RoadKind::Toll, true);
        QTRY_VERIFY_WITH_TIMEOUT(alternatives.rowCount() >= 2, timeout);
        m_navit->setAvoided(RoadKind::Toll, false);
        stopToDrive();
    }

    /** The driver goes on with the last route, but he is told about it */
    void tellsThatTheRouteIsOutdated() {
        const MapOptions map = copyOf("map.bin", "binfile"), roads = copyOf("roads.txt", "textfile");
        use({map, roads});
        startToDrive();
        if (QTest::currentTestFailed()) return;
        const auto *state = m_gui.layout->findChild<NavigationState *>();
        QVERIFY(state);
        QVERIFY(!state->isRouteOutdated());
        QQuickItem *preview = m_gui.findItem("RoutePreview"),
                   *notice = m_gui.layout->findChild<QQuickItem *>("noRoute");
        QVERIFY(preview && notice);
        QTRY_COMPARE(m_gui.layout->state(), "routeOverview");
        use({map});
        QTRY_VERIFY(state->isRouteOutdated());
        QTRY_COMPARE(preview->property("hint").toString(), "No route found on the new maps");
        /* the panel may still fade in, its buttons can be seen from the first picture of that on */
        QTRY_VERIFY(m_gui.findButton("Start") && m_gui.findButton("Start")->isEnabled());
        QVERIFY(!notice->isVisible());
        m_gui.click(m_gui.findButton("Start"));
        QTRY_VERIFY(notice->isVisible());
        /* not only until the next position */
        QTest::qWait(300);
        QVERIFY(notice->isVisible());
        /* from the next position on */
        QTRY_COMPARE(state->status(), NavigationState::Navigating);

        use({map, roads});
        QTRY_VERIFY_WITH_TIMEOUT(!state->isRouteOutdated(), timeout);
        QTRY_VERIFY(!notice->isVisible());

        /* the last route stays without its map, also if the driver wants to avoid something else */
        const QQuickItem *instructions = m_gui.findItem("Instructions");
        QTRY_VERIFY(instructions->isVisible() && !state->distance().isEmpty());
        const auto setActive = [&](bool active) {
            m_navit->setMapActive(m_navit->getMaps().all()[1], active);
            CoreThread::run([] {}, true);
        };
        setActive(false);
        QVERIFY(!state->isRouteLost());
        m_navit->setAvoided(RoadKind::Motorway, true);
        QTRY_VERIFY(state->isRouteOutdated() && notice->isVisible());
        QVERIFY(!state->isRouteLost() && instructions->isVisible());
        /* when the vehicle isn't on it any more there are no instructions, until the user switches the map on again */
        QVERIFY(m_navit->setVehicle("Village"));
        struct pcoord elsewhere = place(51.503, 1.991);
        m_navit->set_position(&elsewhere);
        QTRY_VERIFY(state->isRouteLost() && notice->isVisible());
        QVERIFY(!instructions->isVisible() && !state->isRouteOutdated());
        QVERIFY(state->distance().isEmpty() && state->timeLeft().isEmpty() && state->arrivalTime().isEmpty());
        QVERIFY(m_navit->get_route()->hasPath());
        /* and they don't come back for a moment during another calculation */
        Router *router = m_navit->get_route();
        NavigationReader reader(*m_navit);
        /* the class belongs to another library that doesn't export it, so its signal is only found by name */
        QSignalSpy snapshots(&reader, SIGNAL(snapshotRead(NavigationSnapshot)));
        QVERIFY(snapshots.isValid());
        std::atomic<int> calculations = 0, results = 0;
        const auto connection = connect(
            router, &Router::statusChanged, router,
            [&](RouteStatus status) {
                ++(status == RouteStatus::NotFound ? results : calculations);
                reader.read();
            },
            Qt::DirectConnection);
        m_navit->setAvoided(RoadKind::Toll, true);
        QTRY_VERIFY(results > 0);
        CoreThread::run([&] { disconnect(connection); }, true);
        QVERIFY(calculations > 0);
        QCOMPARE_GE(snapshots.size(), 2);
        for (const QVariantList &arguments : std::as_const(snapshots))
            QVERIFY(arguments[0].value<NavigationSnapshot>().routeLost);
        m_navit->setAvoided(RoadKind::Toll, false);
        setActive(true);
        QTRY_VERIFY(!state->isRouteLost() && instructions->isVisible());
        QTRY_VERIFY(!state->distance().isEmpty() && !notice->isVisible());
        m_navit->setAvoided(RoadKind::Motorway, false);
        stopToDrive();
        QTRY_COMPARE(m_gui.layout->state(), "");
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

    /** Vector tiles can replace the other maps and each other */
    void showsVectorTiles_data() { addViews(); }
    void showsVectorTiles() {
        QFETCH(QByteArray, view);
        const MapOptions map = copyOf("map.bin", "binfile");
        use({map});
        showView(view);
        if (QTest::currentTestFailed()) return;
        const auto everywhere = [this, &view](const char *type) {
            VectorMap::Archive archive;
            archive.min_zoom = archive.max_zoom = 0;
            archive.tile({0, 0, 0}) = VectorMap::layer(
                {{VectorMap::Kind::Areas, {{"type", type}}, {{{0, 0}, {4096, 0}, {4096, 4096}, {0, 4096}}}}});
            const QString path = m_gui.dir.filePath(QString("%1 %2.pmtiles").arg(type, view));
            return archive.write(path) ? MapOptions{.type = "pmtiles", .path = path} : MapOptions{};
        };
        const MapOptions water = everywhere("poly_water"), beach = everywhere("poly_beach");
        /* the other view needs graphics hardware for its picture, it only reads the tiles here */
        const auto shows = [this, &view](const std::function<bool(QColor)> &check) {
            const QImage image = m_gui.window->grabWindow();
            const QQuickItem *item = m_gui.findItem(view);
            const QPointF place = item->mapToScene({item->width() / 3, item->height() / 3});
            return view != "MapView2D" || check(image.pixelColor(place.toPoint()));
        };
        const auto is_blue = [](QColor color) { return color.blue() > color.red() + 50; };
        const auto is_yellow = [](QColor color) { return color.red() > color.blue() + 50; };

        m_navit->openMaps({water});
        QTRY_COMPARE(paths(), QStringList{water.path});
        QTRY_VERIFY(shows(is_blue));
        QTRY_VERIFY_WITH_TIMEOUT(isDeleted(map), timeout);
        /* there are no streets for the routes in it */
        QVERIFY(m_navit->getMaps().maps(MapUse::Route).empty());
        m_navit->openMaps({beach});
        QTRY_COMPARE(paths(), QStringList{beach.path});
        QTRY_VERIFY(shows(is_yellow));
        QTRY_VERIFY_WITH_TIMEOUT(isDeleted(water), timeout);
        m_navit->openMaps({});
        QTRY_COMPARE(paths(), QStringList());
        QTRY_VERIFY(shows([&](QColor color) { return !is_yellow(color) && !is_blue(color); }));
        QTRY_VERIFY_WITH_TIMEOUT(isDeleted(beach), timeout);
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

    /** The last test, the program ends while maps are opened */
    void endsWhileMapsAreOpened() {
        use({});
        std::atomic<int> opened = 0, done = 0;
        RecordingMapFactory::beforeOpen = [&] {
            ++opened;
            QThread::msleep(200);
            ++done;
        };
        const MapOptions first = copyOf("map.bin", "recording"), second = copyOf("map.bin", "recording");
        m_navit->openMaps({first, second});
        QTRY_COMPARE(opened, 1);
        m_navit->shutdown();
        QCOMPARE(done, 1);
        QVERIFY(m_navit->getMaps().all().empty());

        /* somebody else who doesn't know that yet */
        const MapCollection late = MapCollection::open({copyOf("map.bin", "binfile")});
        m_navit->setMaps(late);
        m_navit->openMaps({second});
        QThread::msleep(20);
        QCOMPARE(opened, 1);
        QVERIFY(m_navit->getMaps().all().empty());
    }

    void cleanupTestCase() {
        m_gui.stop();
        RecordingMapFactory::beforeOpen = [] {};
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
