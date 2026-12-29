#include "testMapPlugin.h"

#include <QClipboard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <mutex>

#include "core/cached_file.h"
#include "core/core_thread.h"
#include "core/router.h"
#include "core/track_file.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/navitalternativesmodel.h"
#include "graphics/gui/navitoptionsmodel.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/returntimer.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"
#include "signal_counter.h"
#include "test_parts.h"

Q_IMPORT_PLUGIN(RecordingMapFactory)

/** For what needs some time on an idle PC already, others may keep the processor busy */
static constexpr int timeout = 60000;

/** The whole program, see GuiFixture */
class TestGui : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickWindow *m_window = nullptr;
    QQuickItem *m_layout = nullptr;              /**< MainLayout.qml */
    std::chrono::steady_clock::time_point m_now; /**< For the way back to the vehicle */

    QQuickItem *findItem(const QByteArray &type) const { return m_gui.findItem(type); }

    static bool hasContent(const QImage &image) {
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                if (image.pixel(x, y) != image.pixel(0, 0)) return true;
            }
        }
        return false;
    }

    /** Nothing can be clicked while a drawer is moving */
    void waitForTheDrawers() const {
        const auto *overlay = m_layout->findChild<QQuickItem *>("overlay");
        QVERIFY(overlay);
        QTRY_VERIFY(!overlay->isVisible() && findItem("SearchDrawer")->x() <= -findItem("SearchDrawer")->width());
    }

    /** Wait for the end of an animation */
    static void waitUntilItRests(const std::function<QPointF()> &position) {
        const QDeadlineTimer deadline(timeout);
        QPointF last = position();
        for (int i = 0; i < 5; i++) {
            QVERIFY(!deadline.hasExpired());
            QTest::qWait(40);
            const QPointF next = position();
            if (QLineF(last, next).length() > 0.1) i = -1;
            last = next;
        }
    }

    static struct pcoord place(double lat, double lng) { return GuiFixture::place(lat, lng); }

    static QPointingDevice *touchScreen() {
        static QPointingDevice *const screen = QTest::createTouchDevice();
        return screen;
    }

    static QPointF middle(const QQuickItem *item) { return item->mapToScene(item->boundingRect().center()); }

    /** Press, move and release a finger or the left button of the mouse */
    void drag(QPointF from, QPointF by, bool finger) {
        m_window->grabWindow(); /* what has changed gets its place with the next picture */
        const auto at = [&](int step) { return (from + by * step / 10).toPoint(); };
        if (finger)
            QTest::touchEvent(m_window, touchScreen()).press(0, at(0));
        else
            QTest::mousePress(m_window, Qt::LeftButton, {}, at(0));
        for (int i = 1; i <= 10; i++) {
            QTest::qWait(10); /* a list needs it for its speed */
            if (finger)
                QTest::touchEvent(m_window, touchScreen()).move(0, at(i));
            else
                QTest::mouseMove(m_window, at(i));
        }
        if (finger)
            QTest::touchEvent(m_window, touchScreen()).release(0, at(10));
        else
            QTest::mouseRelease(m_window, Qt::LeftButton, {}, at(10));
    }

    /** The search with the recent places, the last one is at the top */
    QQuickItem *showRecents(const QStringList &names) {
        BookmarksStore &store = m_navit->getBookmarks();
        store.clearRecents();
        for (const QString &name : names) store.addRecent({name, {48.1004, 11.502}});
        m_layout->setState("searchDrawerOpen");
        QQuickItem *list = findItem("SearchPlacesList");
        [&] {
            QTRY_COMPARE(findItem("SearchDrawer")->x(), 0);
            QTRY_COMPARE(list->property("count").toInt(), names.size());
            QTRY_VERIFY(!GuiFixture::findItems(list, "PlaceRow").isEmpty());
        }();
        return list;
    }
    void closeRecents() {
        m_navit->getBookmarks().clearRecents();
        QVERIFY(QMetaObject::invokeMethod(findItem("SearchDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
    }

    /** Open the second page of the buttons */
    void clickMore() {
        m_gui.click(m_gui.findButton("More"));
        QTRY_VERIFY(!m_gui.isSettling());
    }

    static QObject *findMenu(const QObject *parent) {
        for (QObject *object : parent->findChildren<QObject *>()) {
            if (object->inherits("QQuickMenu")) return object;
        }
        return nullptr;
    }
    const QQuickItem *findMenuEntry(const QString &text) const {
        for (QQuickItem *overlay : GuiFixture::findItems(m_window->contentItem(), "QQuickOverlay")) {
            for (const QQuickItem *item : GuiFixture::findItems(overlay, "QQuickMenuItem")) {
                if (item->isVisible() && item->property("text").toString() == text) return item;
            }
        }
        return nullptr;
    }

    /** The types of the map in QML that everything has to work with */
    static void addViews() {
        QTest::addColumn<QByteArray>("view");
        QTest::newRow("CPU") << QByteArray("MapView2D");
#ifdef HAVE_GPU_RENDERER
        QTest::newRow("GPU") << QByteArray("MapViewGpu"); /* it stays empty here */
#endif
    }

    void showView(const QByteArray &view) {
        if (findItem(view)) return;
        QQuickItem *current = findItem("MapView2D") ? findItem("MapView2D") : findItem("MapViewGpu");
        QVERIFY(current);
        QVERIFY(current->parentItem()->setProperty("source", QUrl("qrc:/NavitGUI/" + view + ".qml")));
        QTRY_VERIFY(!findItem(current->metaObject()->className())); /* it is deleted later */
        QVERIFY(findItem(view));
    }

    /** Where there are three routes, see GuiFixture::addRoads() */
    void parkInTheVillage() {
        /* a vehicle that stands at the same place as the last one has no position, see ReturnFixture::start() */
        QVERIFY(m_gui.setVehicle("Too fast"));
        QTRY_VERIFY(m_navit->getVehicleState().valid && m_navit->getVehicleState().speed > 50);
        QVERIFY(m_gui.setVehicle("Village"));
        QTRY_VERIFY(
            m_navit->getVehicleState().valid && std::abs(m_navit->getVehicleState().position.lat - 51.5) < 0.01);
    }

    /** Drive along Hauptstraße, once per second */
    static std::vector<GeoCoord> track() {
        std::vector<GeoCoord> ret;
        for (int i = 0; i <= 20; i++) ret.push_back({48.1002 + 0.00004 * i, 11.501 + 0.0002 * i});
        return ret;
    }

    /** Along Hafenweg, the only street of the map with a limit: 30 km/h */
    static std::vector<GeoCoord> limitedTrack() {
        std::vector<GeoCoord> ret;
        for (int i = 0; i <= 10; i++) ret.push_back({48.1022 + 0.0001 * i, 11.503175 - 0.0000125 * i});
        return ret;
    }

    void writeTrack(const QString &name, const std::vector<GeoCoord> &track, double direction, double speed = 55) {
        std::vector<PositionRecord> records;
        PositionRecord record;
        record.fix = {.speed = speed, .direction = direction, .valid = true, .timestampSecs = 1700000000};
        for (const GeoCoord &coord : track) {
            record.fix.coord = coord;
            record.fix.timestampSecs++;
            records.push_back(record);
        }
        m_gui.writeTrack(name, records);
    }

    /** What the functions about the way back to the vehicle have in common */
    struct ReturnFixture {
        TestGui &test;
        QQuickItem *map = nullptr;
        ReturnTimer *timer = nullptr;
        static constexpr double delay = 2; /**< In seconds */

        bool isAway() const { return map->property("away").toBool(); }
        bool isFollowed() const { return map->property("followVehicle").toBool(); }
        bool usesAutoZoom() const { return map->property("autoZoom").toBool(); }

        /** Drive or stand with a short delay, the map is at the vehicle */
        void start(const char *view, bool drives = true) {
            const auto moves = [this] {
                return test.m_navit->getVehicleState().valid && test.m_navit->getVehicleState().speed > 50;
            };
            QVERIFY(test.m_gui.setVehicle("Too fast"));
            QTRY_VERIFY(moves());
            if (!drives) {
                QVERIFY(test.m_gui.setVehicle("Parked"));
                QTRY_VERIFY(test.m_navit->getVehicleState().valid && !moves());
            }
            /* a new one doesn't have to slow down first */
            test.showView(view);
            if (QTest::currentTestFailed()) return;
            map = test.findItem(view);
            timer = test.m_layout->findChild<ReturnTimer *>();
            QVERIFY(map && timer);
            timer->setDelay(delay);
            test.m_layout->setState("");
            test.waitForTheDrawers();
            map->setProperty("autoZoom", true);
            map->setProperty("orientation", -1);
            map->setProperty("followVehicle", true);
            QTRY_VERIFY(!isAway() && isFollowed());
        }
        void stop() {
            timer->setDelay(test.m_navit->getCenterTimeout());
            test.m_layout->setState("");
            QVERIFY(test.m_gui.setVehicle("Demo"));
            CoreThread::run([] {}, true);
        }

        void waitForPositions(int count) {
            QObject receiver; /* in this thread, it is told after the timer */
            connect(&test.m_navit->getSignals(), &NavitSignals::vehicleMoved, &receiver, [&count] { count--; });
            QTRY_VERIFY_WITH_TIMEOUT(count <= 0, timeout);
        }

        /** Let the time go on that decides about the way back, no real time has to pass for it */
        void pass(double seconds) {
            /* nobody knows whether the vehicle still drives if the last position is old */
            if (test.m_navit->getVehicleState().speed > 0) waitForPositions(1);
            for (int i = 0; i < qRound(seconds * 10); i++) {
                test.m_now += std::chrono::milliseconds(100);
                timer->update();
            }
        }
        bool stays() {
            pass(delay * 2);
            return isAway() && timer->remaining() == 1;
        }

        void drag(bool releases = true) {
            /* the core still tells that the vehicle is followed, that must not come while the map is moved */
            CoreThread::run([] {}, true);
            QCoreApplication::processEvents();
            QTest::mousePress(test.m_window, Qt::LeftButton, {}, {500, 250});
            for (int x = 500; x <= 560; x += 5) QTest::mouseMove(test.m_window, {x, 250});
            if (releases) QTest::mouseRelease(test.m_window, Qt::LeftButton, {}, {560, 250});
            QVERIFY(isAway() && !isFollowed());
        }
        void zoom() {
            QWheelEvent event(
                {500, 250}, test.m_window->mapToGlobal(QPointF(500, 250)), {}, {0, 120}, Qt::NoButton, {},
                Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(test.m_window, &event);
        }
        /** Buttons on the map, they move into view */
        QQuickItem *button(const char *name) {
            QQuickItem *ret = nullptr;
            [&] {
                QTRY_VERIFY(
                    (ret = test.m_gui.findButton(name)) && ret->mapToScene({}).x() < test.m_window->width() - 20);
            }();
            return ret;
        }
    };

   private slots:
    void initTestCase() {
        writeTrack("track.nmea", track(), 73);
        writeTrack("limited.nmea", limitedTrack(), 355);
        writeTrack("parked.nmea", std::vector<GeoCoord>(10, track()[10]), 73, 0);
        m_gui.start([this](QJsonObject &config) {
            QJsonArray vehicles = config["vehicle"].toArray();
            vehicles.append(QJsonObject{
                {"name", "Track"},
                {"enabled", true},
                {"profilename", "bike"},
                {"source", "file:" + m_gui.dir.filePath("track.nmea")},
                {"interval", 50},
                {"on_eof", "stop"},
                {"log", QJsonObject{{"enabled", true}, {"type", "gpx"}, {"data", "log.gpx"}, {"flush_size", 100000}}},
            });
            vehicles.append(QJsonObject{
                {"name", "Too fast"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("limited.nmea")}, /* again and again */
                {"interval", 50},
                {"follow", 1},
            });
            vehicles.append(QJsonObject{
                {"name", "Parked"},
                {"enabled", true},
                {"profilename", "car"},
                {"source", "file:" + m_gui.dir.filePath("parked.nmea")},
                {"interval", 50},
                {"follow", 1},
            });
            vehicles.append(QJsonObject{
                {"name", "Old"},
                {"enabled", true},
                {"profilename", "car_avoid_tolls"},
                {"source", "demo://"},
            });
            config["vehicle"] = vehicles;
            config["developer"] = true;
            config["performance"] = QJsonObject{{"preset", "high"}, {"map_cache_mb", 12}};
            config["mapsets"] = QJsonArray{
                QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "recording"}, {"data", "map.bin"}}}}},
            };
            m_gui.addRoads(config);
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_window = m_gui.window;
        m_layout = m_gui.layout;

        /* the names of the places are checked, so the sheet has to wait for them on slow machines too */
        auto *timer = m_layout->findChild<PlaceController *>()->findChild<QTimer *>();
        QVERIFY(timer);
        timer->setInterval(60000);

        /* the map only goes back to the vehicle in the tests for it */
        auto *return_timer = m_layout->findChild<ReturnTimer *>();
        QVERIFY(return_timer);
        return_timer->setClock([this] { return m_now; });
    }

    void init() {
        m_window->resize(800, 480);
        QTRY_COMPARE(m_layout->size().toSize(), QSize(800, 480));
        showView("MapView2D");
    }

    void showsTheMap() {
        /* the default one needs graphics hardware, this is used instead */
        QCOMPARE(m_navit->getRenderer(), "gpu");
        QVERIFY(findItem("MapView2D"));
        QTRY_VERIFY(m_navit->get_width() > 0);
        QCOMPARE(QSize(m_navit->get_width(), m_navit->get_height()), m_window->size());
        QTRY_VERIFY(hasContent(m_window->grabWindow()));
    }

    void setsTheSizeOfTheCache() { QCOMPARE(FileCache::instance()->capacity(), std::size_t(12) << 20); }

#ifdef HAVE_GPU_RENDERER
    /** A page of the menu, the map changes at once. Without a choice, the buildings depend on it as well. */
    void detailsOfTheMapCanBeChosen() {
        const auto click = [this](const char *action) {
            QVERIFY(QMetaObject::invokeMethod(
                findItem("MenuDrawer"), "menuItemClicked", QVariant("Title"), QVariant(action), QVariant(),
                QVariant(0)));
        };
        const auto status = [this](const QString &name) {
            QString ret = "nothing";
            for (const QQuickItem *item : GuiFixture::findItems(findItem("MenuDrawer"), "QQuickText")) {
                if (item->property("text") != name || !item->isVisible()) continue;
                if (const auto *text = item->parentItem()->findChild<QQuickItem *>("itemStatus"))
                    ret = text->property("text").toString();
            }
            return ret;
        };
        const auto map = [this](const char *name) { return findItem("MapViewGpu")->property(name).toInt(); };
        showView("MapViewGpu");
        QCOMPARE(map("samples"), 4);
        QCOMPARE(map("pictureLimit"), 0);
        m_layout->setState("menuDrawerOpen");
        click("display");
        QTRY_COMPARE(status("Map Details"), "Automatic");
        click("mapDetails");
        QTRY_VERIFY(status("Automatic").contains("all of them"));
        click("lessDetails");
        QCOMPARE(map("samples"), 1);
        QCOMPARE(map("pictureLimit"), 30);
        const Performance &performance = m_navit->getPerformance();
        QCOMPARE(performance.preset(), PerformancePreset::Low);
        /* this one is in the configuration of the test, it always wins */
        QCOMPARE(FileCache::instance()->capacity(), std::size_t(12) << 20);
        QTRY_COMPARE(m_navit->getBookmarks().mapDetails(), "less");
        click("moreDetails");
        QCOMPARE(map("samples"), 4);
        QTRY_COMPARE(m_navit->getBookmarks().mapDetails(), "more");
        click("automaticDetails");
        QCOMPARE(performance.details(), Performance::Details::Automatic);
        QTRY_COMPARE(m_navit->getBookmarks().mapDetails(), "");
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
        QTRY_VERIFY(!m_gui.isSettling());
    }

    /** The map stands still behind it, and goes on as soon as a part of it can be seen */
    void searchCoversTheMap() {
        showView("MapViewGpu");
        const auto covered = [this] { return findItem("MapViewGpu")->property("covered").toBool(); };
        QVERIFY(!covered());
        m_layout->setState("searchDrawerOpen");
        QTRY_COMPARE(findItem("SearchDrawer")->x(), 0.);
        QVERIFY(!covered());
        m_layout->setState("searchDrawerSearchActive");
        QTRY_VERIFY(covered());
        QVERIFY(!findItem("MapViewGpu")->property("watched").toBool());
        m_layout->setState("searchDrawerOpen");
        /* not only when the drawer has moved */
        QVERIFY(!covered());
        QVERIFY(findItem("MapViewGpu")->property("watched").toBool());
        QVERIFY(QMetaObject::invokeMethod(findItem("SearchDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
        QTRY_VERIFY(!m_gui.isSettling());
    }

    /** There is an entry in the menu if the map can show them */
    void buildingsCanBeSwitchedOff() {
        const auto shown = [this] { return findItem("MapViewGpu")->property("enable3DBuildings").toBool(); };
        const auto text = [this](const QString &name) {
            for (const QQuickItem *item : GuiFixture::findItems(findItem("MenuDrawer"), "QQuickText")) {
                if (item->property("text") == name)
                    return item->parentItem()->findChild<QQuickItem *>("itemStatus")->property("text").toString();
            }
            return QString("nothing");
        };
        const auto open = [this] {
            m_layout->setState("menuDrawerOpen");
            QVERIFY(QMetaObject::invokeMethod(
                findItem("MenuDrawer"), "menuItemClicked", QVariant("Title"), QVariant("display"), QVariant(),
                QVariant(0)));
        };
        showView("MapViewGpu");
        QVERIFY(shown());
        open();
        QTRY_COMPARE(text("3D Buildings"), "On");
        QCOMPARE(text("Map Details"), "Automatic");
        QVERIFY(QMetaObject::invokeMethod(
            findItem("MenuDrawer"), "menuItemClicked", QVariant("3D Buildings"), QVariant("buildings"), QVariant(),
            QVariant(0)));
        QTRY_VERIFY(!shown());
        QCOMPARE(text("3D Buildings"), "Off");
        QVERIFY(!m_navit->isShowingBuildings());
        QTRY_VERIFY(m_navit->getBookmarks().showBuildings() == false);
        /* another map, and one that never has them */
        showView("MapView2D");
        QTRY_COMPARE(text("3D Buildings"), "nothing");
        QCOMPARE(text("Map Details"), "nothing");
        QCOMPARE(text("Layout"), "");
        showView("MapViewGpu");
        QVERIFY(!shown());
        QTRY_COMPARE(text("3D Buildings"), "Off");
        QCOMPARE(text("Map Details"), "Automatic");
        /* by the program */
        m_navit->setShowBuildings(true);
        QTRY_VERIFY(shown());
        QCOMPARE(text("3D Buildings"), "On");
        QTRY_VERIFY(m_navit->getBookmarks().showBuildings() == true);
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
        QTRY_VERIFY(!m_gui.isSettling());
    }
#endif

    /** All lists of the menu, which are only created when they are opened */
    void opensTheMenus_data() { addViews(); }
    void opensTheMenus() {
        QFETCH(QByteArray, view);
        showView(view);
        QQuickItem *menu = findItem("MenuDrawer");
        QVERIFY(menu);
        m_layout->setState("menuDrawerOpen");
        for (const char *action :
             {"display", "layouts", "layers", "settings", "vehicleProfiles", "vehicles", "maps", "mapRules"}) {
            QVERIFY(QMetaObject::invokeMethod(
                menu, "menuItemClicked", QVariant("Title"), QVariant(action), QVariant(), QVariant(0)));
            QTest::qWait(10);
        }
        m_window->grabWindow();
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        m_layout->setState("");

        QQuickItem *search = findItem("SearchDrawer");
        QVERIFY(search);
        m_layout->setState("searchDrawerSearchActive");
        QVERIFY(QMetaObject::invokeMethod(search, "searchPOIs", QVariant(""), QVariant("Title")));
        QTest::qWait(300);
        m_window->grabWindow();
        QVERIFY(QMetaObject::invokeMethod(search, "close"));
        m_layout->setState("");
    }

    /** The state of the map can be changed there */
    void showsTheDebugTexts() {
        const QQuickItem *texts = findItem("DebugTexts");
        QVERIFY(texts && texts->isVisible());
        QQuickItem *tracking = nullptr;
        for (QQuickItem *text : texts->childItems()) {
            if (text->property("text").toString() == "Tracking : true") tracking = text;
        }
        QVERIFY(tracking);
        waitForTheDrawers();
        for (const bool active : {false, true}) {
            QTest::mouseClick(m_window, Qt::LeftButton, {}, tracking->mapToScene(QPointF(5, 5)).toPoint());
            QTRY_COMPARE(m_navit->isTracking(), active);
            QTRY_COMPARE(tracking->property("text").toString(), active ? "Tracking : true" : "Tracking : false");
        }
    }

    /** The sheet of a place is open at once, its address is searched by another thread */
    void showsAPlace() {
        const QQuickItem *sheet = findItem("PlaceSheet");
        QVERIFY(sheet);
        auto *controller = m_layout->findChild<PlaceController *>();
        QVERIFY(controller);
        QSignalSpy changed(controller, SIGNAL(addressChanged()));
        const auto open = [&](const struct pcoord &c, const char *name = "") {
            QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
        };
        const auto text = [&](const char *name) { return controller->property(name).toString(); };

        /* nobody has to wait if the core is busy, for example because it draws the map */
        const RecordingMap::Log &log = *RecordingMapFactory::log;
        const Qt::HANDLE thread = QThread::currentThreadId();
        QSemaphore started, finish;
        CoreThread::run([&] {
            started.release();
            finish.acquire();
        });
        started.acquire();
        const int before = log.count(thread);
        open(place(48.1004, 11.502));
        const bool opened = sheet->isVisible();
        const QString position = text("position"), label = text("label");
        finish.release();
        QVERIFY(opened);
        QCOMPARE(position, "48.10040, 11.50200");
        QCOMPARE(label, position);
        QTRY_VERIFY(text("label").startsWith("Hauptstra\u00dfe"));
        QCOMPARE(text("position"), position);
        QCOMPARE(log.count(thread), before);

        /* only the address of the last place is shown */
        open(place(48.097, 11.4993));
        open(place(48.1004, 11.502));
        open(place(48.1504, 11.602));
        QCOMPARE(text("label"), text("position"));
        changed.clear();
        QTRY_VERIFY(text("label").startsWith("Dorfstra\u00dfe"));
        QCOMPARE(changed.size(), 1);

        /* a place with a name needs no address */
        open(place(48.097, 11.4993));
        open(place(48.1, 11.5), "Home");
        QCOMPARE(text("label"), "Home");
        QVERIFY(!controller->isSearching());

        /* closing it ends the search */
        open(place(48.097, 11.4993));
        QVERIFY(controller->isSearching());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        QVERIFY(!controller->isSearching());
        QVERIFY(!sheet->isVisible());
        QCOMPARE(text("label"), "");
        changed.clear();
        CoreThread::run([] {}, true);
        QTest::qWait(50);
        QCOMPARE(changed.size(), 0);
    }

    /** Tap on the map, and start the navigation from the sheet that opens. Both renderers have to do the same. */
    void navigatesFromTheMap_data() { addViews(); }
    void navigatesFromTheMap() {
        QFETCH(QByteArray, view);
        showView(view);
        QQuickItem *sheet = findItem("PlaceSheet"), *pin = findItem("MapPin");
        auto *controller = m_layout->findChild<PlaceController *>();
        QVERIFY(sheet && pin && controller);
        const bool gpu = view == "MapViewGpu";
        QQuickItem *map = findItem(view);
        QSignalSpy tapped(map, SIGNAL(leftButtonClicked(QPointF)));
        QVERIFY(tapped.isValid());

        const auto position_of = [&](QPoint coordinate) {
            QVariant ret;
            const bool called =
                gpu ? QMetaObject::invokeMethod(
                          map, "positionOf", Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, coordinate))
                    : QMetaObject::invokeMethod(map, "positionOf", Q_RETURN_ARG(QVariant, ret), coordinate);
            return called && ret.isValid() ? ret.toPointF() : QPointF(-1, -1);
        };
        const auto show_at = [&](QPoint coordinate, QPointF position) {
            const bool called = gpu ? QMetaObject::invokeMethod(map, "showAt", QVariant(coordinate), QVariant(position))
                                    : QMetaObject::invokeMethod(map, "showAt", coordinate, position);
            return called && QTest::qWaitFor([&] { return QLineF(position_of(coordinate), position).length() < 2; });
        };
        /* the tip of the pin is there */
        const auto pin_position = [&] { return pin->mapToScene({pin->width() / 2, pin->height()}); };
        const auto coordinate = [](double lat, double lng) {
            const struct pcoord c = place(lat, lng);
            return QPoint(c.x, c.y);
        };
        RecordingMap::Log &log = *RecordingMapFactory::log;
        const int before = log.count(QThread::currentThreadId());
        const QPointF center(m_window->width() * 0.6, m_window->height() * 0.4); /* next to the sheet */
        m_window->grabWindow();

        /* The vehicle of the demo plugin drives as soon as there is a route. On a slow computer it would reach a place
         * nearby, which ends the navigation, before the test looks. */
        const auto start_far_away = [&] {
            QTRY_COMPARE(m_navit->getVehicleState().speed, 0); /* it reports its own position until it stands */
            struct pcoord start = place(48.0970, 11.4993);
            m_navit->set_position(&start);
        };
        std::unique_lock<std::shared_mutex> slow_map;
        const auto navigate = [&](bool is_slow) {
            const QPoint selected = controller->coordinate();
            const QQuickItem *button = m_gui.findButton("Navigate");
            QVERIFY(button);
            QTRY_VERIFY(!m_gui.isSettling());
            m_gui.click(button);
            if (is_slow) {
                QVERIFY(controller->isSearching());
                slow_map.unlock();
            }
            QTRY_COMPARE(m_gui.destinationCount(), 1);
            QVERIFY(!sheet->isVisible());
            QCOMPARE(tapped.size(), 0); /* the map behind the button got nothing */
            RouteWaypoint destination;
            CoreThread::run([&] { destination = m_navit->get_route()->destinations()[0]; }, true);
            QCOMPARE(QPoint(destination.point.x, destination.point.y), selected);
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            m_navit->set_destination(nullptr, nullptr, 0);
            QTRY_COMPARE(m_gui.destinationCount(), 0);
            m_layout->setState("");
            waitForTheDrawers();
        };

        /* A place without a name. The address wasn't there yet when the button was pressed, but it is saved. */
        waitForTheDrawers();
        const QPoint empty = coordinate(48.0990, 11.5020);
        QVERIFY(show_at(empty, center));
        QVERIFY(!pin->isVisible());
        start_far_away();
        if (QTest::currentTestFailed()) return;
        slow_map = log.stop();
        QTest::mouseClick(m_window, Qt::RightButton, {}, center.toPoint());
        QVERIFY(sheet->isVisible());
        QVERIFY(pin->isVisible());
        QVERIFY(QLineF(pin_position(), center).length() < 2);
        QVERIFY(QLineF(controller->coordinate(), empty).length() < 20);
        navigate(true);
        if (QTest::currentTestFailed()) return;
        const SavedPlace recent = m_navit->getBookmarks().recents().first();
        QVERIFY2(recent.label.startsWith("Near "), qPrintable(recent.label));

        /* a point of interest, only this renderer knows where they are on the screen */
        if (gpu) {
            const QPoint restaurant = coordinate(48.1010, 11.5020);
            start_far_away();
            if (QTest::currentTestFailed()) return;
            map->property("controller").value<QObject *>()->setProperty("zoomLevel", 17);
            QVERIFY(show_at(restaurant, center));
            auto *labels = map->property("labelController").value<QObject *>();
            QTRY_VERIFY_WITH_TIMEOUT(
                [&] {
                    QVariantMap poi;
                    QMetaObject::invokeMethod(labels, "poiAt", Q_RETURN_ARG(QVariantMap, poi), center.x(), center.y());
                    return poi["symbol"].value<MapSymbol>().name == "Zum Löwen";
                }(),
                30000);
            QTest::mouseClick(m_window, Qt::LeftButton, {}, center.toPoint());
            QVERIFY(sheet->isVisible());
            QCOMPARE(controller->title(), "Zum Löwen");
            QVERIFY(QLineF(pin_position(), center).length() < 10); /* 8 pixels are one unit of the map */
            navigate(false);
            if (QTest::currentTestFailed()) return;
            /* with its address, like a place from the search */
            const QString label = m_navit->getBookmarks().recents().first().label;
            QVERIFY2(label.startsWith("Zum Löwen, "), qPrintable(label));
        }
        QCOMPARE(log.count(QThread::currentThreadId()), before);
    }

    /** The map doesn't move while a place is selected, and follows the vehicle again afterwards */
    void keepsThePlaceInView() {
        QQuickItem *sheet = findItem("PlaceSheet"), *pin = findItem("MapPin"), *map = findItem("MapView2D");
        waitForTheDrawers();
        const auto follow = [&] {
            map->setProperty("followVehicle", true);
            QTRY_VERIFY(map->property("followVehicle").toBool());
        };
        const QPoint empty(m_window->width() * 0.6, m_window->height() * 0.4); /* next to the sheet */
        follow();
        QTest::mouseClick(m_window, Qt::RightButton, {}, empty);
        QVERIFY(sheet->isVisible());
        QTRY_VERIFY(!m_navit->isFollowingVehicle());
        /* a tap on the map closes it */
        QTest::mouseClick(m_window, Qt::LeftButton, {}, empty);
        QVERIFY(!sheet->isVisible());
        QVERIFY(!pin->isVisible());
        QTRY_VERIFY(m_navit->isFollowingVehicle());
        QCOMPARE(m_layout->state(), "");

        /* the button does the same, and a click between the buttons does nothing */
        QTRY_VERIFY(map->property("followVehicle").toBool());
        QTest::mouseClick(m_window, Qt::RightButton, {}, empty);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, sheet->mapToScene({3, sheet->height() / 2}).toPoint());
        QTest::mouseClick(m_window, Qt::RightButton, {}, sheet->mapToScene({3, sheet->height() / 2}).toPoint());
        QVERIFY(sheet->isVisible());
        m_gui.click(m_gui.findButton("md-close.svg"));
        QVERIFY(!sheet->isVisible());
        QTRY_VERIFY(m_navit->isFollowingVehicle());

        /* another place while the first one is still selected */
        QTRY_VERIFY(map->property("followVehicle").toBool());
        QTest::mouseClick(m_window, Qt::RightButton, {}, empty);
        QTest::mouseClick(m_window, Qt::RightButton, {}, empty + QPoint(20, 0));
        m_layout->setState("menuDrawerOpen"); /* there is no space for both */
        QVERIFY(!sheet->isVisible());
        QTRY_VERIFY(m_navit->isFollowingVehicle());
        m_layout->setState("");
        waitForTheDrawers();

        /* the user looks at something else, the pin moves together with the map */
        QTRY_VERIFY(map->property("followVehicle").toBool());
        QTest::mouseClick(m_window, Qt::RightButton, {}, empty);
        const QPointF before = pin->position();
        QTest::mousePress(m_window, Qt::LeftButton, {}, {500, 150});
        for (int x = 500; x <= 560; x += 5) QTest::mouseMove(m_window, {x, 150});
        QVERIFY(pin->x() > before.x() + 20);
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, {560, 150});
        CoreThread::run([] {}, true);
        QTest::qWait(0);
        QVERIFY(std::abs(pin->x() - before.x() - 60) < 15);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        CoreThread::run([] {}, true);
        QVERIFY(!m_navit->isFollowingVehicle());
        follow();

        /* the user is faster than the core, for example because it draws the map */
        const auto open = [&] {
            QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(0, 0)), QVariant("Zero")));
        };
        open();
        QTRY_VERIFY(!map->property("followVehicle").toBool());
        CoreThread::run([] {}, true);
        QTest::qWait(0);
        QSemaphore finish;
        CoreThread::run([&] { finish.acquire(); });
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        open();
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        finish.release();
        CoreThread::run([] {}, true);
        QVERIFY(m_navit->isFollowingVehicle());
        QTRY_VERIFY(map->property("followVehicle").toBool());
    }

    /** Buttons of the sheet that don't start the navigation */
    void savesAPlace() {
        const QQuickItem *sheet = findItem("PlaceSheet");
        BookmarksStore &store = m_navit->getBookmarks();
        const struct pcoord c = place(48.1004, 11.502);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("")));
        clickMore();
        m_gui.click(m_gui.findButton("Copy coordinates"));
        QCOMPARE(QGuiApplication::clipboard()->text(), "48.10040, 11.50200");
        QVERIFY(m_gui.findButton("Copied"));
        QTRY_VERIFY(!m_gui.isSettling());
        m_gui.click(m_gui.findButton("Back"));
        QTRY_VERIFY(!m_gui.isSettling());

        /* it is saved with its address, and only once */
        QVERIFY(store.favourites().isEmpty());
        m_gui.click(m_gui.findButton("Save"));
        QTRY_COMPARE(store.favourites().size(), 1);
        QVERIFY(store.favourites()[0].label.startsWith("Hauptstra\u00dfe"));
        QVERIFY(sheet->isVisible());
        const QQuickItem *saved = m_gui.findButton("Saved");
        QVERIFY(saved && !saved->isEnabled());

        /* the next place isn't saved */
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y + 50)), QVariant("")));
        QVERIFY(m_gui.findButton("Save"));
        clickMore();
        QVERIFY(m_gui.findButton("Copy coordinates"));

        /* this is only there because "developer" is set */
        QVERIFY(m_gui.findButton("Set as position"));
        m_gui.click(m_gui.findButton("Set as position"));
        QVERIFY(!sheet->isVisible());
    }

    /** A name is never HTML, whoever has made the map. Nothing is loaded from the network. */
    void showsNamesAsTheyAre() {
        /* Qt opens several connections, some of them late: the one that shows that this works has its own server */
        QTcpServer server, other_server;
        QVERIFY(server.listen(QHostAddress::LocalHost) && other_server.listen(QHostAddress::LocalHost));
        const QString html_text = "<b>Zoo</b> <img src='http://127.0.0.1:%1/zoo.png'>";
        const QString name = html_text.arg(server.serverPort());
        /* this is what the server would notice */
        QQmlComponent component(m_gui.engine.get());
        component.setData("import QtQuick; Text {}", {});
        std::unique_ptr<QObject> html(component.create());
        QVERIFY(html);
        html->setProperty("text", html_text.arg(other_server.serverPort()));
        QTRY_VERIFY(other_server.hasPendingConnections());
        html.reset();

        const auto shows_name = [&](const QByteArray &type) {
            return std::ranges::any_of(
                GuiFixture::findItems(findItem(type), "QQuickText"), [&](const QQuickItem *text) {
                    return text->isVisible() && text->property("text").toString().contains(name);
                });
        };
        BookmarksStore &store = m_navit->getBookmarks();
        store.addRecent({name, {48.1004, 11.502}});
        m_layout->setState("searchDrawerOpen");
        QTRY_VERIFY(shows_name("SearchDrawer"));
        m_window->grabWindow();
        QVERIFY(QMetaObject::invokeMethod(findItem("SearchDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();

        const struct pcoord c = place(48.1004, 11.502);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
        QVERIFY(shows_name("PlaceSheet"));
        m_gui.click(m_gui.findButton("Navigate"));
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_VERIFY(shows_name("RoutePreview"));
        m_window->grabWindow();

        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QTest::qWait(300);
        QVERIFY(!server.hasPendingConnections());
        m_layout->setState("");
        store.clearRecents();
        waitForTheDrawers();
    }

    /** What else can be done with a recent place, also for somebody who has neither a mouse nor a keyboard */
    void opensTheMenuOfAPlace_data() {
        QTest::addColumn<QString>("way");
        for (const char *way : {"button", "button, finger", "long press", "long press, finger", "right button"})
            QTest::newRow(way) << way;
    }
    void opensTheMenuOfAPlace() {
        QFETCH(QString, way);
        const bool finger = way.endsWith("finger"), holds = way.startsWith("long press");
        const QObject *menu = nullptr;
        const auto is_open = [&menu] { return menu->property("opened").toBool(); };
        const auto touch = [&](QPointF position, bool hold) {
            m_window->grabWindow(); /* what has changed gets its place with the next picture */
            const QPoint p = position.toPoint();
            if (finger)
                QTest::touchEvent(m_window, touchScreen()).press(0, p);
            else
                QTest::mousePress(m_window, way == "right button" ? Qt::RightButton : Qt::LeftButton, {}, p);
            /* not a fixed time, on a busy computer it would be a tap that opens the place */
            if (hold) (void)QTest::qWaitFor(is_open, 10000);
            if (finger)
                QTest::touchEvent(m_window, touchScreen()).release(0, p);
            else
                QTest::mouseRelease(m_window, way == "right button" ? Qt::RightButton : Qt::LeftButton, {}, p);
        };

        const BookmarksStore &store = m_navit->getBookmarks();
        QQuickItem *list = showRecents({"Zoo, Park Street 7, Alphastadt", "Museum", "Library, Alphastadt"});
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(GuiFixture::findItems(list, "PlaceRow").size(), 3);
        menu = findMenu(list);
        QVERIFY(menu);
        const auto row = [&](const QString &name) -> QQuickItem * {
            for (QQuickItem *item : GuiFixture::findItems(list, "PlaceRow")) {
                if (item->property("name").toString() == name) return item;
            }
            return nullptr;
        };
        const auto open = [&] {
            QVERIFY(row("Museum"));
            const QQuickItem *button = GuiFixture::findItems(row("Museum"), "QQuickMouseArea").last();
            QVERIFY(button->width() >= 48 && button->height() >= 48);
            QTRY_VERIFY(!m_gui.isSettling()); /* the menu may have closed just now */
            touch(middle(way.startsWith("button") ? button : row("Museum")), holds);
            QTRY_VERIFY(is_open());
        };

        open();
        if (QTest::currentTestFailed()) return;
        QVERIFY(row("Museum")->property("selected").toBool());
        /* what is beside it can't be touched, but this closes it */
        /* the menu is on the right of the finger, and also above it if there is no space below */
        const QPointF other = row("Library")->mapToScene(QPointF(20, row("Library")->height() / 2));
        if (way == "right button") {
            QTest::mouseClick(m_window, Qt::LeftButton, {}, other.toPoint());
        }
        else {
            touch(other, false);
        }
        QTRY_VERIFY(!is_open());
        QCOMPARE(m_gui.destinationCount(), 0);
        QCOMPARE(store.recents().size(), 3);

        open();
        if (QTest::currentTestFailed()) return;
        m_window->grabWindow(); /* the entries are at their places */
        const QQuickItem *entry = findMenuEntry("Delete");
        QVERIFY(entry);
        if (way == "right button")
            QTest::mouseClick(m_window, Qt::LeftButton, {}, middle(entry).toPoint());
        else
            touch(middle(entry), false);
        QTRY_COMPARE(store.recents().size(), 2);
        QCOMPARE(store.recents()[0].label, "Library, Alphastadt");
        QCOMPARE(store.recents()[1].label, "Zoo, Park Street 7, Alphastadt");
        QTRY_VERIFY(!is_open());

        /* a tap is still the way to the place, which moves up with the next picture */
        m_window->grabWindow();
        QTRY_VERIFY(row("Zoo"));
        QCOMPARE(row("Zoo")->property("detail").toString(), "Park Street 7, Alphastadt");
        QTRY_VERIFY(!m_gui.isSettling());
        if (way != "right button") {
            touch(middle(row("Zoo")), false);
            QTRY_COMPARE(m_gui.destinationCount(), 1);
            QCOMPARE(m_navit->get_route()->destinationDescription(0), "Zoo, Park Street 7, Alphastadt");
            QTRY_COMPARE(m_layout->state(), "routeOverview");
            m_navit->set_destination(nullptr, nullptr, 0);
            QTRY_COMPARE(m_gui.destinationCount(), 0);
        }
        closeRecents();
    }

    /** Somebody who deletes several places doesn't have to look for the next one each time */
    void staysWhereSomethingWasDeleted() {
        QStringList names;
        for (int i = 10; i >= 1; i--) names << QString("Place %1").arg(i);
        QQuickItem *list = showRecents(names);
        if (QTest::currentTestFailed()) return;
        const double row_height = GuiFixture::findItems(list, "PlaceRow")[0]->height();
        const auto position = [&] {
            return list->property("contentY").toDouble() - list->property("originY").toDouble();
        };
        list->setProperty("contentY", 2 * row_height);
        for (const char *name : {"Place 4", "Place 5"}) {
            QTRY_VERIFY(!m_gui.isSettling()); /* the menu may have closed just now */
            m_window->grabWindow();
            const QQuickItem *button = nullptr;
            for (QQuickItem *row : GuiFixture::findItems(list, "PlaceRow")) {
                if (row->property("name").toString() == name)
                    button = GuiFixture::findItems(row, "QQuickMouseArea").last();
            }
            m_gui.click(button);
            QTRY_VERIFY(findMenu(list)->property("opened").toBool());
            m_gui.click(findMenuEntry("Delete"));
            names.removeOne(name);
            QTRY_COMPARE(m_navit->getBookmarks().recents().size(), names.size());
            QTRY_VERIFY(!findMenu(list)->property("visible").toBool());
            QCOMPARE(list->property("count").toInt(), names.size());
            QTRY_COMPARE(position(), 2 * row_height);
        }
        /* the last one, so that the list has to move */
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        const double end = position();
        m_navit->getBookmarks().removeRecent(names.size() - 1);
        QTRY_COMPARE(position(), end - row_height);
        closeRecents();
    }

    /** All rows look the same, whatever is in a name */
    void showsOneLineForEachName() {
        const QString hebrew =
            QString::fromUtf8("\u05de\u05d5\u05d6\u05d9\u05d0\u05d5\u05df, \u05d7\u05d9\u05e4\u05d4");
        for (const QSize size : {QSize(800, 480), QSize(480, 800)}) {
            m_window->resize(size);
            QTRY_COMPARE(m_layout->size().toSize(), size);
            QQuickItem *list = showRecents({"Zoo\nSecond line\nThird line, Town\nmore", hebrew, "Museum, Town"});
            if (QTest::currentTestFailed()) return;
            m_window->grabWindow();
            const QList<QQuickItem *> rows = GuiFixture::findItems(list, "PlaceRow");
            QCOMPARE(rows.size(), 3);
            for (QQuickItem *row : rows) {
                const QList<QQuickItem *> texts = GuiFixture::findItems(row, "PlainText");
                QVERIFY(texts.size() >= 2);
                for (const QQuickItem *text : texts.mid(0, 2)) {
                    const QByteArray name = text->property("text").toByteArray();
                    QVERIFY2(text->property("lineCount").toInt() == 1, name);
                    QVERIFY2(text->property("effectiveHorizontalAlignment").toInt() == Qt::AlignLeft, name);
                    const QRectF place = text->mapRectToItem(row, text->boundingRect());
                    QVERIFY2(row->boundingRect().contains(place), name);
                }
            }
            closeRecents();
        }
        m_window->resize(800, 480);
        QTRY_COMPARE(m_layout->size().toSize(), QSize(800, 480));
    }

    /** What is in front of the map gets the gestures that begin there, and the map gets all others */
    void scrollsTheLists_data() {
        QTest::addColumn<QByteArray>("view");
        QTest::addColumn<bool>("finger");
        QTest::newRow("CPU, mouse") << QByteArray("MapView2D") << false;
        QTest::newRow("CPU, finger") << QByteArray("MapView2D") << true;
#ifdef HAVE_GPU_RENDERER
        QTest::newRow("GPU, mouse") << QByteArray("MapViewGpu") << false;
        QTest::newRow("GPU, finger") << QByteArray("MapViewGpu") << true;
#endif
    }
    void scrollsTheLists() {
        QFETCH(QByteArray, view);
        QFETCH(bool, finger);
        showView(view);
        if (QTest::currentTestFailed()) return;
        QSignalSpy moved(findItem(view), SIGNAL(positionChanged()));
        QStringList names;
        for (int i = 1; i <= 10; i++) names << QString("Place %1").arg(i);
        QQuickItem *list = showRecents(names);
        if (QTest::currentTestFailed()) return;
        const auto position = [&] { return list->property("contentY").toDouble(); };
        QCOMPARE(position(), 0);
        drag(list->mapToScene({100, list->height() - 20}), {0, -100}, finger);
        QVERIFY2(position() > 20, qPrintable(QString::number(position())));
        QTRY_VERIFY(!list->property("moving").toBool());
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(m_gui.destinationCount(), 0);

        /* there is nothing more to scroll */
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        const QPointF p = middle(list);
        for (int i = 0; i < 3; i++) {
            QWheelEvent event(p, m_window->mapToGlobal(p), {}, {0, -120}, Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(m_window, &event);
        }
        QCOMPARE(moved.size(), 0);
        closeRecents();

        /* a card only covers a part of the map */
        const struct pcoord c = place(48.1004, 11.502);
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("Zoo")));
        const QQuickItem *sheet = findItem("PlaceSheet");
        QVERIFY(sheet->isVisible());
        m_window->grabWindow();
        drag(middle(m_gui.findButton("Save")), {0, -100}, finger);
        drag(sheet->mapToScene({20, 20}), {100, 0}, finger);
        QCOMPARE(moved.size(), 0);
        QVERIFY(m_gui.findButton("Save") && sheet->isVisible());
        drag(sheet->mapToScene({sheet->width() + 100, 20}), {100, 0}, finger);
        QVERIFY(moved.size() > 0);
        QVERIFY(sheet->isVisible());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        findItem(view)->setProperty("followVehicle", true);
    }

    /** The best position is suggested, and the user can change it */
    void addsAStop() {
        const QQuickItem *sheet = findItem("PlaceSheet");
        const auto open = [&](double lng, const char *name) {
            const struct pcoord c = place(48.1, lng);
            QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant(name)));
        };
        const auto stops = [&] {
            QStringList ret;
            CoreThread::run(
                [&] {
                    for (const RouteWaypoint &stop : m_navit->get_route()->destinations()) ret << stop.description;
                },
                true);
            return ret;
        };
        const auto click = [&](const char *name) {
            const QQuickItem *button = m_gui.findButton(name);
            QVERIFY2(button, name);
            QVERIFY2(button->isEnabled(), name);
            m_gui.click(button);
        };
        struct pcoord start = place(48.1, 11.5), end = place(48.1, 11.58);
        m_navit->set_position(&start);
        auto *route = m_layout->findChild<RouteController *>();
        QTRY_VERIFY(route->destinations().isEmpty());
        open(11.51, "Nowhere");
        QVERIFY(!m_gui.findButton("Add stop")); /* there is no route */
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        m_navit->set_destination(&end, "End", 1);
        QTRY_COMPARE(route->destinations(), QStringList{"End"});
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        waitForTheDrawers();

        open(11.54, "Middle");
        click("Add stop");
        QCOMPARE(sheet->property("stopPosition").toInt(), 0);
        click("Add stop");
        QVERIFY(!sheet->isVisible());
        QTRY_COMPARE(route->destinations(), (QStringList{"Middle", "End"}));

        open(11.56, "Late");
        click("Add stop");
        QCOMPARE(sheet->property("stopPosition").toInt(), 1);
        click("Back");
        click("Add stop");
        click("Earlier");
        QVERIFY(!m_gui.findButton("Earlier")->isEnabled());
        click("Later");
        click("Later");
        QVERIFY(!m_gui.findButton("Later")->isEnabled());
        click("Earlier");
        click("Add stop");
        QTRY_COMPARE(stops(), (QStringList{"Middle", "Late", "End"}));
        QTRY_COMPARE(route->destinations(), stops());

        /* a stop is passed while a position is chosen, the choice stays the same */
        open(11.51, "Early");
        click("Add stop");
        QCOMPARE(sheet->property("stopPosition").toInt(), 0);
        click("Later");
        click("Later");
        m_navit->remove_waypoint();
        QTRY_COMPARE(route->destinations(), (QStringList{"Late", "End"}));
        QCOMPARE(sheet->property("stopPosition").toInt(), 1);
        click("Add stop");
        QTRY_COMPARE(route->destinations(), (QStringList{"Late", "Early", "End"}));
        QCOMPARE(stops(), route->destinations());

        /* the route ends while a position is chosen */
        open(11.51, "Too late");
        click("Add stop");
        QCOMPARE(sheet->property("choosingStop").toBool(), true);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(sheet->property("choosingStop").toBool(), false);
        QVERIFY(!m_gui.findButton("Add stop"));
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        m_layout->setState("");
    }

    /** The new route is shown, also if there was another one before */
    void replacesTheDestination() {
        struct pcoord first = place(48.1030, 11.5031);
        const struct pcoord second = place(48.1011, 11.5055);
        m_navit->set_destination(&first, "First", 1);
        QQuickItem *preview = findItem("RoutePreview");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(preview->property("destination").toString(), "First");
        QVERIFY(QMetaObject::invokeMethod(preview, "started"));
        QCOMPARE(m_layout->state(), "");
        waitForTheDrawers();

        QVERIFY(
            QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(second.x, second.y)), QVariant("Second")));
        m_gui.click(m_gui.findButton("Navigate"));
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QCOMPARE(preview->property("destination").toString(), "Second");
        QVERIFY(QMetaObject::invokeMethod(m_layout->findChild<RouteController *>(), "saveDestination"));
        const SavedPlace saved = m_navit->getBookmarks().favourites().last();
        QCOMPARE(saved.label, "Second");
        QVERIFY(std::abs(saved.geo.lat - 48.1011) < 1e-4 && std::abs(saved.geo.lng - 11.5055) < 1e-4);
        QCOMPARE(m_gui.destinationCount(), 1);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_layout->findChild<RouteController *>()->destinations().isEmpty());
        m_layout->setState("");
        waitForTheDrawers();
    }

    /** What was found can be seen on the map: the search is closed, and the sheet stays open */
    void showsAResultOnTheMap() {
        const QQuickItem *sheet = findItem("PlaceSheet");
        const auto *place = m_layout->findChild<PlaceController *>();
        auto *controller = findItem("SearchDrawer")->findChild<SearchController *>();
        QVERIFY(controller);
        NavitSearchModel *addresses = controller->addresses();
        const auto search = [&] {
            m_layout->setState("searchDrawerSearchActive");
            findItem("SearchDrawer")->setState("searchOpen");
            addresses->setSearchType(NavitSearchModel::SearchCountry);
            addresses->setSearchQuery("Ger");
            QTRY_VERIFY(addresses->rowCount() > 0);
            addresses->select(0);
            addresses->setSearchQuery("Al");
            QTRY_COMPARE(addresses->data(addresses->index(0), NavitSearchModel::NameRole).toString(), "Alphastadt");
        };
        const auto is_shown = [&](const QString &name) {
            QCOMPARE(m_layout->state(), "");
            QVERIFY(sheet->isVisible());
            QVERIFY2(place->label().contains(name), qPrintable(place->label()));
            QVERIFY(findItem("SearchDrawer")->state().isEmpty());
            QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
            waitForTheDrawers();
        };

        search();
        if (QTest::currentTestFailed()) return;
        addresses->viewResultOnMap(0);
        is_shown("Alphastadt");
        if (QTest::currentTestFailed()) return;

        search();
        if (QTest::currentTestFailed()) return;
        addresses->select(0);
        QObject *menu = nullptr;
        for (QObject *object : findItem("SearchDrawer")->findChildren<QObject *>()) {
            if (QByteArray(object->metaObject()->className()).startsWith("SearchDrawerContextMenu")) menu = object;
        }
        QVERIFY(menu);
        QVERIFY(QMetaObject::invokeMethod(menu, "itemClicked", QVariant("view")));
        is_shown("Alphastadt");
    }

    /** The buttons for points of interest, and one of the results on the map */
    void findsPointsOfInterest() {
        QQuickItem *drawer = findItem("SearchDrawer");
        NavitPOIModel *pois = drawer->findChild<SearchController *>()->pois();
        /* the title depends on where the map is */
        const auto shows_text = [&](const QString &name) {
            return std::ranges::any_of(GuiFixture::findItems(drawer, "QQuickText"), [&](const QQuickItem *text) {
                return text->isVisible() && text->property("text").toString().startsWith(name);
            });
        };
        const auto open = [&](const char *button) {
            m_layout->setState("searchDrawerOpen");
            QTRY_COMPARE(drawer->x(), 0); /* it is still moving */
            QVERIFY(m_gui.findButton(button));
            m_gui.click(m_gui.findButton(button));
        };
        open("gasoline_pump");
        QTRY_VERIFY(shows_text("Petrol stations near"));
        QTRY_COMPARE(pois->rowCount(), 1);
        QCOMPARE(pois->data(pois->index(0), NavitPOIModel::NameRole).toString(), "Tankstelle Nord");
        QVERIFY(QMetaObject::invokeMethod(drawer, "closeDrawer"));
        waitForTheDrawers();

        open("md-more.svg");
        QTRY_VERIFY(shows_text("Places nearby") && !m_gui.isSettling());
        for (QQuickItem *text : GuiFixture::findItems(drawer, "QQuickText")) {
            if (text->isVisible() && text->property("text").toString() == "Points of Interest") m_gui.click(text);
        }
        QTRY_VERIFY(!shows_text("Places nearby"));
        QVERIFY(shows_text("Points of Interest") && !shows_text("Petrol stations near"));
        QTRY_VERIFY(pois->rowCount() > 1);
        QQuickItem *result = nullptr;
        QTRY_VERIFY([&] {
            for (QQuickItem *text : GuiFixture::findItems(drawer, "QQuickText")) {
                if (text->property("text").toString() == "Tankstelle Nord") result = text;
            }
            return result != nullptr;
        }());
        waitUntilItRests([&] { return result->mapToScene({}); }); /* the list is still moving */
        QTRY_VERIFY(!m_gui.isSettling());
        const int count = pois->rowCount();
        for (const Qt::MouseButton button : {Qt::LeftButton, Qt::RightButton}) {
            m_gui.click(result, button);
            QVERIFY(findItem("PlaceSheet")->isVisible());
            QCOMPARE(m_layout->state(), "");
            const auto *place = m_layout->findChild<PlaceController *>();
            QVERIFY2(place->label().startsWith("Tankstelle Nord"), qPrintable(place->label()));
            QCOMPARE(place->title(), "Tankstelle Nord");
            QCOMPARE(m_gui.destinationCount(), 0);
            /* back to the list, which is beside the map as before */
            waitForTheDrawers();
            QVERIFY(QMetaObject::invokeMethod(findItem("PlaceSheet"), "backRequested"));
            QCOMPARE(m_layout->state(), "searchDrawerOpen");
            QCOMPARE(drawer->state(), "poiView");
            QCOMPARE(pois->rowCount(), count);
            waitUntilItRests([&] { return result->mapToScene({}); });
        }
        /* the arrow in the row is the route, and the list is still there */
        QQuickItem *row = result;
        while (row && !QByteArray(row->metaObject()->className()).startsWith("PlaceRow")) row = row->parentItem();
        QVERIFY(row);
        m_gui.click(GuiFixture::findItems(row, "QQuickMouseArea").last());
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QVERIFY(QMetaObject::invokeMethod(findItem("RoutePreview"), "closed"));
        QCOMPARE(m_layout->state(), "searchDrawerOpen");
        QCOMPARE(pois->rowCount(), count);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QVERIFY(QMetaObject::invokeMethod(drawer, "closeDrawer"));
        QVERIFY(QMetaObject::invokeMethod(drawer, "close"));
        waitForTheDrawers();
    }

    /** The button with the arrow next to the address that was found so far */
    void navigatesToAnAddress() {
        QQuickItem *drawer = findItem("SearchDrawer");
        NavitSearchModel *addresses = nullptr;
        for (QObject *object : drawer->findChildren<QObject *>()) {
            if (auto *controller = qobject_cast<SearchController *>(object)) addresses = controller->addresses();
        }
        QVERIFY(addresses);
        m_layout->setState("searchDrawerSearchActive");
        drawer->setState("searchOpen");
        addresses->setSearchType(NavitSearchModel::SearchCountry);
        for (const auto &[text, name] : {std::pair("Ger", "Germany"), std::pair("Al", "Alphastadt")}) {
            addresses->setSearchQuery(text);
            QTRY_VERIFY(
                addresses->rowCount() > 0 &&
                addresses->data(addresses->index(0), NavitSearchModel::NameRole).toString() == name);
            addresses->select(0);
        }

        const QQuickItem *arrow = m_gui.findButton("md-arrow-forward.svg");
        QVERIFY(arrow);
        QTRY_COMPARE(drawer->x(), 0); /* it is still moving */
        m_gui.click(arrow);
        QTRY_COMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(m_navit->get_route()->destinationDescription(0), "80331 Alphastadt, Germany");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(drawer->state().isEmpty());
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        m_layout->setState("");
    }

    /** The buttons and the page of the menu that are about the route */
    void showsTheRoute() {
        const auto entry = [this](const char *name) -> QQuickItem * {
            for (QQuickItem *text : GuiFixture::findItems(findItem("MenuDrawer"), "QQuickText")) {
                if (text->property("text").toString() == name && text->isVisible()) return text;
            }
            return nullptr;
        };
        const auto open_menu = [this] {
            const QQuickItem *menu = findItem("MenuDrawer");
            m_layout->setState("menuDrawerOpen");
            QTRY_COMPARE(menu->x() + menu->width(), m_window->width()); /* it is still moving */
        };
        waitForTheDrawers();
        open_menu();
        QVERIFY(entry("Route Details"));
        QVERIFY(!entry("Route Details")->isEnabled());
        QVERIFY(entry("Show Route") && !entry("Show Route")->isEnabled());
        m_layout->setState("");

        struct pcoord start = place(48.0970, 11.4993), end = place(48.1030, 11.5031);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "Hafenweg 3", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        const auto *state = m_layout->findChild<NavigationState *>();
        QTRY_VERIFY(!state->directions().isEmpty());
        waitForTheDrawers();
        QTRY_COMPARE(findItem("RoutePreview")->opacity(), 1); /* it can't be seen at once */

        BookmarksStore &store = m_navit->getBookmarks();
        const qsizetype count = store.favourites().size();
        m_gui.click(m_gui.findButton("md-bookmark.svg"));
        QCOMPARE(store.favourites().size(), count + 1);
        const QList<SavedPlace> places = store.favourites();
        const bool is_saved = std::ranges::any_of(places, [](const SavedPlace &saved) {
            return saved.label == "Hafenweg 3" && saved.isAt({48.1030, 11.5031});
        });
        QVERIFY(is_saved);
        QTRY_VERIFY(m_gui.findButton("md-checkmark.svg") && !m_gui.findButton("md-checkmark.svg")->isEnabled());

        /* the whole route again after the user has looked at something else */
        const auto is_shown = [&] {
            const std::optional<Point2i> position = m_gui.view().toScreen(end.pro, {end.x, end.y});
            return position && QRect(QPoint(), m_window->size()).contains(position->x, position->y);
        };
        struct pcoord far_away = place(48.3, 11.9);
        m_navit->set_center(&far_away, 1);
        QVERIFY(!is_shown());
        m_gui.click(m_gui.findButton("md-expand.svg"));
        QTRY_VERIFY(is_shown());
        QCOMPARE(m_layout->state(), "routeOverview");

        open_menu();
        QVERIFY(entry("Show Route")->isEnabled());
        m_gui.click(entry("Route Details"));
        /* the vehicle drives, so the instructions of the route may be others already */
        const auto *page = GuiFixture::findItems(findItem("MenuDrawer"), "StackView").value(0);
        QVERIFY(page);
        const QStringList directions =
            page->property("currentItem").value<QObject *>()->property("directions").toStringList();
        QVERIFY(!directions.isEmpty());
        QTRY_VERIFY(entry(qPrintable(directions.first())));
        QVERIFY(entry(qPrintable(directions.last())));
        /* it stays as it is when the route ends */
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QTRY_VERIFY(state->distance().isEmpty());
        QVERIFY(entry(qPrintable(directions.first())));
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
    }

#ifdef NAVIT_USE_MAP_MANAGER
    /** The way of the driver to the voices. The settings of the test have no program and no list for them. */
    void pageForVoices() {
        const auto find = [this](const char *text) -> QQuickItem * {
            for (QQuickItem *item : GuiFixture::findItems(findItem("MenuDrawer"), "QQuickText")) {
                if (item->isVisible() && item->property("text").toString().startsWith(QLatin1String(text))) return item;
            }
            return nullptr;
        };
        waitForTheDrawers();
        m_layout->setState("menuDrawerOpen");
        m_gui.clickSettled([&] { return find("Settings"); }, "Settings");
        QTRY_VERIFY(find("Voice of the system")); /* below the name of the entry */
        m_gui.clickSettled([&] { return find("Voice of the system"); }, "Voice");
        QTRY_VERIFY(findItem("Voices"));
        QTRY_VERIFY(find("On this device"));
        QTRY_VERIFY(find("No list of voices is set"));
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "close"));
        m_layout->setState("");
        waitForTheDrawers();
    }
#endif

    /** The timer that hides the buttons on the map has nothing to do with the route, also if the map is moved */
    void keepsTheRouteOverview() {
        QObject *timer = nullptr;
        for (QObject *object : m_layout->findChildren<QObject *>()) {
            if (object->inherits("QQmlTimer") && object->property("interval").toInt() == 10000) timer = object;
        }
        QVERIFY(timer);
        const auto drag = [this] {
            QTest::mousePress(m_window, Qt::LeftButton, {}, {500, 250});
            for (int x = 500; x <= 560; x += 5) QTest::mouseMove(m_window, {x, 250});
            QTest::mouseRelease(m_window, Qt::LeftButton, {}, {560, 250});
        };
        struct pcoord end = place(48.1030, 11.5031);
        m_navit->set_destination(&end, "Destination", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        waitForTheDrawers();
        QTRY_VERIFY(!m_gui.isSettling()); /* the test before has chosen a place in a drawer */
        QSignalSpy moved(findItem("MapView2D"), SIGNAL(positionChanged()));
        drag();
        QVERIFY(!moved.isEmpty());
        QVERIFY(!timer->property("running").toBool());
        QCOMPARE(m_layout->state(), "routeOverview");
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        m_layout->setState("");
        waitForTheDrawers();

        QTest::mouseClick(m_window, Qt::LeftButton, {}, {500, 250});
        QCOMPARE(m_layout->state(), "mapControlsVisible");
        QVERIFY(timer->property("running").toBool());
        m_layout->setState("");
        QVERIFY(!timer->property("running").toBool());
    }

    /** Closing the menu doesn't move the map, and the overview is only flat as long as it is open */
    void keepsTheViewWhenSomethingIsClosed() {
        QQuickItem *map = findItem("MapView2D");
        const auto pitch = [&] { return map->property("pitch").toInt(); };
        m_layout->setState("");
        waitForTheDrawers();
        map->setProperty("pitch", 45);
        map->setProperty("followVehicle", false);
        for (const bool shows_buttons : {false, true}) {
            if (shows_buttons) {
                waitForTheDrawers();
                QTest::mouseClick(m_window, Qt::LeftButton, {}, {500, 250});
                QCOMPARE(m_layout->state(), "mapControlsVisible");
            }
            QVERIFY(QMetaObject::invokeMethod(findItem("MapNavigationBar"), "menuButtonClicked"));
            QCOMPARE(m_layout->state(), "menuDrawerOpen");
            QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "closeMenu"));
            QCOMPARE(m_layout->state(), "");
            QVERIFY(!map->property("followVehicle").toBool());
            QCOMPARE(pitch(), 45);
        }

        const auto open_overview = [&](const QString &before) {
            m_layout->setState(before);
            QVERIFY(QMetaObject::invokeMethod(findItem("MapNavigationBar"), "menuButtonClicked"));
            QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "routeOverview"));
            QCOMPARE(m_layout->state(), "routeOverview");
            QCOMPARE(pitch(), 0);
        };
        const auto cancel = [&] {
            QVERIFY(QMetaObject::invokeMethod(findItem("RoutePreview"), "closed"));
            QCOMPARE(m_layout->state(), "");
            QVERIFY(map->property("followVehicle").toBool());
        };
        open_overview("");
        open_overview("routeOverview"); /* it can be asked for again while it is open */
        cancel();
        QCOMPARE(pitch(), 45);
        /* nothing is left of the last time */
        open_overview("mapControlsVisible");
        cancel();
        QCOMPARE(pitch(), 45);
        map->setProperty("pitch", 0);
        open_overview("mapControlsVisible");
        cancel();
        QCOMPARE(pitch(), 0);
        map->setProperty("pitch", 45);
        waitForTheDrawers();

        /* its list of places belongs to it */
        QQuickItem *drawer = findItem("SearchDrawer");
        for (const bool searches : {false, true}) {
            open_overview("");
            QVERIFY(QMetaObject::invokeMethod(findItem("RoutePreview"), "poisRequested"));
            QCOMPARE(m_layout->state(), "routeOverviewPOIs");
            if (searches) {
                QVERIFY(QMetaObject::invokeMethod(drawer, "openSearch"));
                QVERIFY(QMetaObject::invokeMethod(drawer, "closeSearch"));
            }
            QVERIFY(QMetaObject::invokeMethod(drawer, "closeDrawer"));
            QCOMPARE(m_layout->state(), "routeOverview");
            waitForTheDrawers();
            QTRY_COMPARE(findItem("RoutePreview")->opacity(), 1);
            QCOMPARE(pitch(), 0);
            cancel();
            QCOMPARE(pitch(), 45);
        }
        map->setProperty("pitch", 0);
        waitForTheDrawers();
    }

    void calculatesARoute_data() { addViews(); }
    void calculatesARoute() {
        QFETCH(QByteArray, view);
        showView(view);
        struct pcoord start = place(48.0970, 11.4993), end = place(48.1030, 11.5031);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "Destination", 1);
        QTRY_VERIFY(!m_navit->get_route()->result()->segments.empty());
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QQuickItem *preview = findItem("RoutePreview");
        QVERIFY(preview);
        QTRY_VERIFY(!preview->property("distanceLeft").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(preview, "started"));
        QCOMPARE(m_layout->state(), "");
        /* the vehicle of the demo plugin drives along the route */
        QTRY_VERIFY(m_navit->getVehicleState().valid);
        QTRY_VERIFY(findItem("SpeedGauge")->property("speed").toInt() > 0);
        QTRY_VERIFY(m_navit->getVehicleState().progress && !m_navit->getVehicleState().ahead.empty());
        QVERIFY(!m_navit->getVehicleState().maneuvers.empty());
        QVERIFY(std::chrono::steady_clock::now() - m_navit->getVehicleState().time < std::chrono::seconds(30));
        m_window->grabWindow();
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_navit->get_route()->result()->segments.empty());
    }

    /** The simulated vehicle is where the user has put it, also without a route. The search measures from there. */
    void putsTheVehicleSomewhere() {
        QCOMPARE(m_navit->getVehicleName(), "Demo");
        QCOMPARE(m_gui.destinationCount(), 0);
        for (const double lng : {11.5031, 11.4993}) {
            struct pcoord c = place(48.1030, lng);
            m_navit->set_position(&c);
            QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lng - lng) < 0.0005);
            QVERIFY(std::abs(m_navit->getVehicleState().position.lat - 48.1030) < 0.0005);
            QVERIFY(m_navit->getVehicleState().valid);
            QCOMPARE(m_navit->getVehicleState().speed, 0);
        }

        /* a receiver knows better where the vehicle is */
        QVERIFY(m_gui.setVehicle("Parked"));
        const GeoCoord parked = track()[10];
        QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lng - parked.lng) < 0.0005);
        struct pcoord c = place(48.1030, 11.5031);
        m_navit->set_position(&c);
        CoreThread::run([] {}, true);
        QVERIFY(std::abs(m_navit->getVehicleState().position.lng - parked.lng) < 0.0005);
        QVERIFY(m_gui.setVehicle("Demo"));
    }

    /** Replay a track, record it, and go back to the other vehicle */
    void switchesTheVehicle() {
        QCOMPARE(m_navit->getVehicleName(), "Demo");
        QVERIFY(m_navit->getVehicleNames().contains("Track"));
        QVERIFY(!m_gui.setVehicle("Unknown"));
        SignalCounter changed(&m_navit->getSignals(), &NavitSignals::vehicleChanged);
        struct pcoord end = place(48.1030, 11.5031);
        m_navit->set_destination(&end, "Destination", 1);
        QVERIFY(m_gui.setVehicle("Track"));
        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(m_navit->getVehicleName(), "Track");
        QCOMPARE(m_navit->getVehicleProfile()->name, "bike");

        /* the position is on the street, and the route begins there */
        const GeoCoord last = track().back();
        QTRY_VERIFY(std::abs(m_navit->getVehicleState().position.lng - last.lng) < 0.0001);
        QVERIFY(std::abs(m_navit->getVehicleState().position.lat - last.lat) < 0.0001);
        QVERIFY(std::abs(m_navit->getVehicleState().speed - 55) < 0.1);
        QTRY_VERIFY(findItem("SpeedGauge")->property("speed").toInt() == 55);
        /* the map has no limit for this street */
        QCOMPARE(findItem("SpeedGauge")->property("speedLimit").toInt(), -1);
        QVERIFY(!findItem("SpeedGauge")->property("tooFast").toBool());
        QTRY_VERIFY(!m_navit->get_route()->result()->segments.empty());

        QVERIFY(m_gui.setVehicle("Demo"));
        QTRY_COMPARE(changed.count(), 2);
        QCOMPARE(m_navit->getVehicleProfile()->name, "car");
        m_navit->set_destination(nullptr, nullptr, 0);

        QFile file(m_gui.dir.filePath("log.gpx"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString error;
        const std::vector<PositionRecord> log = read_track(file, false, &error);
        QCOMPARE(error, "");
        QCOMPARE(log.size(), track().size());
        for (std::size_t i = 0; i < log.size(); i++) {
            QVERIFY(std::abs(log[i].fix.coord.lat - track()[i].lat) < 1e-5);
            QVERIFY(std::abs(log[i].fix.coord.lng - track()[i].lng) < 1e-5);
            QCOMPARE(log[i].fix.timestampSecs, 1700000001 + qint64(i));
            QVERIFY(std::abs(log[i].fix.speed - 55) < 0.1);
        }
    }

    /** Compares the speed of the vehicle with the limit of the street, in the unit of the user */
    void warnsAboutTheSpeed() {
        QQuickItem *gauge = findItem("SpeedGauge");
        const auto shows = [&](int speed, int limit, const char *unit, bool too_fast) {
            return gauge->property("speed").toInt() == speed && gauge->property("speedLimit").toInt() == limit &&
                   gauge->property("speedUnit").toString() == unit && gauge->property("tooFast").toBool() == too_fast;
        };
        m_layout->setState("");
        QVERIFY(m_gui.setVehicle("Too fast"));
        QTRY_VERIFY(shows(55, 30, "km/h", true));
        const QQuickItem *street = findItem("StreetLabel");
        QTRY_COMPARE(street->property("street").toString(), "Hafenweg");
        QTRY_VERIFY(street->isVisible()); /* the bar around it is animated */

        /* without the tracking nobody knows which street it is */
        CoreThread::run([this] { m_navit->setTracking(false); });
        QTRY_VERIFY(shows(55, -1, "km/h", false));
        QTRY_VERIFY(!street->isVisible());
        CoreThread::run([this] { m_navit->get_navigation()->setImperial(true); });
        CoreThread::run([this] { m_navit->setTracking(true); });
        QTRY_VERIFY(shows(34, 19, "mph", true));
        QTRY_VERIFY(street->isVisible());

        CoreThread::run([this] { m_navit->get_navigation()->setImperial(false); });
        QVERIFY(m_gui.setVehicle("Demo"));
        QTRY_COMPARE(gauge->property("speedUnit").toString(), "km/h");
    }

    /** After the user has looked at something else, but only while driving and if nothing is open. Both renderers have
     * to do the same. */
    void goesBackToTheVehicle_data() { addViews(); }
    void goesBackToTheVehicle() {
        QFETCH(QByteArray, view);
        ReturnFixture fixture{*this};
        fixture.start(view);
        if (QTest::currentTestFailed()) return;
        QQuickItem *map = fixture.map;
        const ReturnTimer *timer = fixture.timer;
        fixture.pass(fixture.delay * 2);
        QVERIFY(!fixture.isAway());

        if (view == "MapView2D") {
            const auto scale = [&] { return m_gui.view().scale(); };
            /* another test may have changed the zoom, that pauses the automatic one for 10 positions */
            fixture.waitForPositions(12);
            /* it doesn't wait for some more positions on the way back */
            const long usual = scale();
            fixture.drag();
            if (QTest::currentTestFailed()) return;
            QVERIFY(QMetaObject::invokeMethod(map, "zoomOut", Q_ARG(int, 16)));
            QCOMPARE(scale(), usual * 16);
            QVERIFY(QMetaObject::invokeMethod(map, "returnToVehicle"));
            QCOMPARE(scale(), usual);
            QTest::qWait(300);
            QCOMPARE(scale(), usual);
        }

        fixture.drag();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(timer->remaining(), 1.);
        fixture.pass(fixture.delay * 0.4);
        QVERIFY(std::abs(timer->remaining() - 0.6) < 0.01);
        fixture.pass(fixture.delay * 0.5);
        QVERIFY(fixture.isAway() && !fixture.isFollowed());
        fixture.pass(fixture.delay * 0.1 + 0.1);
        QTRY_VERIFY(!fixture.isAway() && fixture.isFollowed());

        /* zooming only pauses the automatic zoom */
        fixture.zoom();
        QVERIFY(fixture.isAway() && fixture.isFollowed() && fixture.usesAutoZoom());
        fixture.pass(fixture.delay + 0.1);
        QTRY_VERIFY(!fixture.isAway());
        QVERIFY(fixture.usesAutoZoom());

        if (const auto *camera = map->property("controller").value<QObject *>()) {
            /* the button does the same, and as calmly */
            const auto level = [&] { return camera->property("zoomLevel").toDouble(); };
            waitUntilItRests([&] { return QPointF(level() * 100, 0); });
            const double usual = level();
            for (int i = 0; i < 4; i++) fixture.zoom();
            QTRY_COMPARE_GT(level(), usual + 1.9);
            m_gui.click(fixture.button("md-locate.svg"));
            QElapsedTimer time;
            time.start();
            QVERIFY(!fixture.isAway());
            QTRY_COMPARE_LT_WITH_TIMEOUT(std::abs(level() - usual), 0.1, timeout);
            QCOMPARE_GT(time.elapsed(), 600);
        }
        fixture.stop();
    }

    void doesNotGoBackWhileSomethingIsOpen_data() { addViews(); }
    void doesNotGoBackWhileSomethingIsOpen() {
        QFETCH(QByteArray, view);
        ReturnFixture fixture{*this};
        fixture.start(view);
        if (QTest::currentTestFailed()) return;
        for (const char *state :
             {"menuDrawerOpen", "searchDrawerOpen", "searchDrawerSearchActive", "routeOverview", "routeOverviewPOIs"}) {
            fixture.drag();
            if (QTest::currentTestFailed()) return;
            m_layout->setState(state);
            QVERIFY2(fixture.stays(), state);
            m_layout->setState("");
            fixture.pass(fixture.delay + 0.1);
            QTRY_VERIFY(!fixture.isAway());
            waitForTheDrawers();
        }
        const struct pcoord c = place(48.1004, 11.502);
        fixture.drag();
        if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(m_layout, "openPlace", QVariant(QPoint(c.x, c.y)), QVariant("Home")));
        QVERIFY(fixture.stays());
        QVERIFY(QMetaObject::invokeMethod(m_layout, "closePlace"));
        fixture.pass(fixture.delay + 0.1);
        QTRY_VERIFY(!fixture.isAway());
        fixture.drag(false);
        QVERIFY(fixture.stays());
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, {560, 250});
        QVERIFY(fixture.isAway());
        fixture.pass(fixture.delay + 0.1);
        QTRY_VERIFY(!fixture.isAway());
        fixture.stop();
    }

    /** M is a choice of the user. Neither the time nor the button changes it. */
    void keepsTheZoomOfTheUser_data() { addViews(); }
    void keepsTheZoomOfTheUser() {
        QFETCH(QByteArray, view);
        ReturnFixture fixture{*this};
        fixture.start(view);
        if (QTest::currentTestFailed()) return;
        QTest::mouseClick(m_window, Qt::LeftButton, {}, {500, 250});
        m_gui.click(fixture.button("A"));
        QTRY_VERIFY(!fixture.usesAutoZoom());
        QVERIFY(fixture.button("M"));
        fixture.zoom();
        QVERIFY(!fixture.isAway());
        fixture.drag();
        if (QTest::currentTestFailed()) return;
        fixture.pass(fixture.delay + 0.1);
        QTRY_VERIFY(!fixture.isAway());
        QVERIFY(!fixture.usesAutoZoom());
        fixture.timer->setDelay(0);
        fixture.drag();
        if (QTest::currentTestFailed()) return;
        QVERIFY(fixture.stays());
        m_gui.click(fixture.button("md-locate.svg"));
        QVERIFY(!fixture.isAway() && !fixture.usesAutoZoom());
        m_gui.click(fixture.button("M"));
        QTRY_VERIFY(fixture.usesAutoZoom());
        fixture.stop();
    }

    void parkedDriverMayLook_data() { addViews(); }
    void parkedDriverMayLook() {
        QFETCH(QByteArray, view);
        ReturnFixture fixture{*this};
        fixture.start(view, false);
        if (QTest::currentTestFailed()) return;
        QQuickItem *map = fixture.map;
        QCOMPARE(m_navit->getVehicleState().speed, 0);
        const auto vehicle_place = [&] {
            const coord_geo geo = m_navit->getVehicleState().position;
            const struct pcoord c = place(geo.lat, geo.lng);
            const QPoint coordinate(c.x, c.y);
            QVariant ret;
            const auto result = Q_RETURN_ARG(QVariant, ret);
            /* it is a function of C++ or of QML */
            if (view == "MapView2D")
                QMetaObject::invokeMethod(map, "positionOf", result, Q_ARG(QPoint, coordinate));
            else
                QMetaObject::invokeMethod(map, "positionOf", result, Q_ARG(QVariant, coordinate));
            return ret.value<QPointF>();
        };
        const auto distance = [&](QPointF from) { return QLineF(from, vehicle_place()).length(); };
        /* it is below the middle */
        QTRY_COMPARE_LT_WITH_TIMEOUT(distance({map->width() / 2, map->height() / 2}), 200, timeout);
        waitUntilItRests(vehicle_place);
        const QPointF usual_place = vehicle_place();
        fixture.drag();
        if (QTest::currentTestFailed()) return;
        QVERIFY(fixture.stays());
        /* the last picture from before can come late */
        QTRY_COMPARE_GT_WITH_TIMEOUT(distance(usual_place), 40, timeout);
        m_gui.click(fixture.button("md-locate.svg"));
        QVERIFY(!fixture.isAway());
        /* one unit of the map is up to 16 pixels, and the automatic zoom can change that */
        QTRY_COMPARE_LT_WITH_TIMEOUT(distance(usual_place), 17, timeout);

        /* also without the button, like after a card is closed */
        fixture.drag();
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE_GT_WITH_TIMEOUT(distance(usual_place), 40, timeout);
        map->setProperty("followVehicle", true);
        QTRY_COMPARE_LT_WITH_TIMEOUT(distance(usual_place), 17, timeout);

        /* and it stays on the map if that is tilted or turned */
        const auto is_seen = [&] {
            const QPointF position = vehicle_place(); /* it is null if the vehicle isn't on the picture */
            return !position.isNull() && QRectF(200, 200, 400, 280).contains(position);
        };
        for (const char *name : {"pitch", "orientation"}) {
            const QVariant before = map->property(name);
            for (const QVariant &value : {QVariant(45), before}) {
                map->setProperty(name, value);
                QTRY_COMPARE(map->property(name), value);
                CoreThread::run([] {}, true);
                waitUntilItRests(vehicle_place);
                QTRY_VERIFY2_WITH_TIMEOUT(is_seen(), qPrintable(QDebug::toString(vehicle_place())), timeout);
            }
        }
        fixture.stop();
    }

    /** The profile "car_avoid_tolls" doesn't exist any more */
    void replacesTheOldProfileForTolls() {
        QCOMPARE(m_navit->getRouteOptions(), RouteOptions());
        QVERIFY(m_gui.setVehicle("Old"));
        QTRY_COMPARE(m_navit->getRouteOptions().avoid, RoadKinds(RoadKind::Toll));
        QCOMPARE(m_navit->getVehicleProfile()->name, "car");
        QVERIFY(!m_navit->getBookmarks().routeOptions());

        /* the user can change it, and that is kept */
        m_navit->setAvoided(RoadKind::Toll, false);
        QTRY_COMPARE(m_navit->getBookmarks().routeOptions(), RouteOptions());
        SignalCounter changed(&m_navit->getSignals(), &NavitSignals::vehicleChanged);
        QVERIFY(m_gui.setVehicle("Demo"));
        QVERIFY(m_gui.setVehicle("Old"));
        QTRY_COMPARE(changed.count(), 2);
        QCOMPARE(m_navit->getRouteOptions(), RouteOptions());
        QVERIFY(m_gui.setVehicle("Demo"));
        QTRY_COMPARE(changed.count(), 3);
    }

    /** All routes are beside the panel. They can be chosen from the list and on the map, before the start. It is
     * after replacesTheOldProfileForTolls(), which needs a user who hasn't chosen any options yet. */
    void choosesARoute_data() { addViews(); }
    void choosesARoute() {
        QFETCH(QByteArray, view);
        showView(view);
        parkInTheVillage();
        if (QTest::currentTestFailed()) return;
        QQuickItem *preview = findItem("RoutePreview"), *map = findItem(view);
        const auto *routes = m_layout->findChild<NavitAlternativesModel *>();
        QVERIFY(preview && map && routes);
        const auto rows = [&] { return GuiFixture::findItems(preview, "RouteRow"); };
        const auto labels = [&] { return GuiFixture::findItems(m_layout, "RouteLabel"); };
        const auto rect = [](const QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); };
        const auto position_of = [&](double lat, double lng) {
            const struct pcoord c = place(lat, lng);
            const QPoint coordinate(c.x, c.y);
            QVariant ret;
            if (view == "MapViewGpu")
                QMetaObject::invokeMethod(map, "positionOf", Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, coordinate));
            else
                QMetaObject::invokeMethod(map, "positionOf", Q_RETURN_ARG(QVariant, ret), coordinate);
            return ret.isValid() ? ret.toPointF() : QPointF(-1, -1);
        };
        /* both villages and the farthest place of each way */
        const auto shows_all = [&] {
            const QRectF panel = rect(preview);
            for (const auto &[lat, lng] : {std::pair(51.5, 1.991), {51.5, 2.109}, {51.508, 2.05}, {51.486, 2.05}}) {
                const QPointF p = position_of(lat, lng);
                if (!QRectF(QPointF(), m_window->size()).contains(p) || panel.contains(p)) return false;
            }
            return true;
        };

        struct pcoord end = place(51.5, 2.109);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(routes->count(), 3);
        QTRY_VERIFY(shows_all());
        waitUntilItRests([&] { return position_of(51.486, 2.05); });
        if (QTest::currentTestFailed()) return;
        m_window->grabWindow();
        QTRY_COMPARE(rows().size(), 3);
        QCOMPARE(labels().size(), 3);
        for (const QQuickItem *label : labels()) QVERIFY(label->isVisible());
        QVERIFY(QTest::qWaitFor([&] { return preview->opacity() == 1; }));

        /* the list, a label, and the line of a route */
        QTest::qWait(450); /* the first tap after there were other routes doesn't count */
        QTRY_VERIFY(!GuiFixture::isIgnoringTaps(preview));
        m_gui.click(rows()[2]);
        QTRY_COMPARE(routes->currentRow(), 2);
        QTRY_VERIFY(rows()[2]->property("current").toBool() && !rows()[0]->property("current").toBool());
        /* the instructions are for this one */
        const auto *state = m_layout->findChild<NavigationState *>();
        const auto next_turn = [&] { return state->directions().value(0); };
        const auto distance = [&](int row) {
            return routes->data(routes->index(row), NavitAlternativesModel::DistanceRole).toString();
        };
        QTRY_VERIFY(next_turn().contains("right"));
        QTRY_COMPARE(state->distance(), distance(2));
        m_gui.click(labels()[1]);
        QTRY_COMPARE(routes->currentRow(), 1);
        QTRY_VERIFY(next_turn().contains("left"));
        QTRY_COMPARE(state->distance(), distance(1));
        QTest::mouseClick(m_window, Qt::LeftButton, {}, (position_of(51.5, 2.03) + QPointF(0, 5)).toPoint());
        QTRY_COMPARE(routes->currentRow(), 0);
        QTest::mouseClick(m_window, Qt::LeftButton, {}, position_of(51.4885, 2.07).toPoint() + QPoint(0, 60));
        CoreThread::run([] {}, true);
        QCOMPARE(routes->currentRow(), 0);
        QVERIFY(shows_all());

        /* the arrow above the places leads back to this page, with the same route, and the trip hasn't started */
        m_gui.click(rows()[2]);
        QTRY_COMPARE(routes->currentRow(), 2);
        QTRY_VERIFY(rows()[2]->property("current").toBool());
        QTRY_VERIFY(!m_gui.isSettling());
        m_gui.click(m_gui.findButton("md-pin.svg"));
        QTRY_COMPARE(m_layout->state(), "routeOverviewPOIs");
        QTRY_COMPARE(findItem("SearchDrawer")->x(), 0);
        QTRY_VERIFY(!m_gui.isSettling() && m_gui.findButton("md-arrow-back.svg"));
        m_gui.click(m_gui.findButton("md-arrow-back.svg"));
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        /* a second tap on the arrow would hit something of the overview */
        QVERIFY(m_gui.isSettling());
        QTRY_VERIFY(!findItem("SearchDrawer")->isVisible() && preview->opacity() == 1);
        QCOMPARE(m_gui.destinationCount(), 1);
        QCOMPARE(routes->count(), 3);
        QCOMPARE(routes->currentRow(), 2);
        QVERIFY(rows()[2]->property("current").toBool());
        QVERIFY(m_gui.findButton("Cancel") && m_gui.findButton("Start"));
        QTRY_VERIFY(!m_gui.isSettling());
        QTRY_VERIFY(shows_all());
        m_gui.click(rows()[0]);
        QTRY_COMPARE(routes->currentRow(), 0);

        /* nothing moves while they are calculated again without the toll road */
        std::vector<QRectF> before;
        const auto places = [&] {
            std::vector<QRectF> ret{rect(preview), rect(m_gui.findButton("Start")), rect(m_gui.findButton("Cancel"))};
            for (const QQuickItem *row : rows()) {
                if (ret.size() < 5) ret.push_back(rect(row));
            }
            return ret;
        };
        before = places();
        QSignalSpy resets(routes, SIGNAL(modelReset()));
        const auto *options = preview->findChild<NavitRouteOptionsModel *>();
        QVERIFY(options);
        QCOMPARE(options->activeCount(), 0);
        m_gui.click(m_gui.findButton("Avoid..."));
        const QList<QQuickItem *> switches = GuiFixture::findItems(preview, "SwitchRow");
        QCOMPARE(switches.size(), 5);
        m_gui.click(switches[0]);
        QTRY_COMPARE(options->activeCount(), 1);
        QTRY_VERIFY(!resets.isEmpty());
        QTRY_VERIFY(!routes->isCalculating() && routes->count() >= 2);
        preview->setProperty("choosingOptions", false);
        QVERIFY(m_gui.findButton("Avoid (1)"));
        m_window->grabWindow();
        QCOMPARE(places(), before);
        /* a finger that is on one of the last ones, and is lifted when there are others */
        QTest::qWait(450);
        QTRY_VERIFY(!GuiFixture::isIgnoringTaps(preview));
        const QPoint finger = rect(rows()[1]).center().toPoint();
        resets.clear();
        QTest::mousePress(m_window, Qt::LeftButton, {}, finger);
        CoreThread::run([&] { m_navit->setAvoided(RoadKind::Toll, false); }, true);
        QTRY_VERIFY(!resets.isEmpty() && !routes->isCalculating() && routes->count() == 3);
        QTest::qWait(450);
        QTRY_VERIFY(!GuiFixture::isIgnoringTaps(preview));
        QSignalSpy chosen(routes, SIGNAL(currentRowChanged()));
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, finger);
        CoreThread::run([] {}, true);
        QCoreApplication::processEvents();
        QCOMPARE(chosen.size(), 0);

        /* a trip that hasn't started ends, and one that has started goes on */
        m_gui.click(m_gui.findButton("Cancel"));
        QCOMPARE(m_layout->state(), "");
        QTRY_COMPARE(m_gui.destinationCount(), 0);
        QVERIFY(map->property("followVehicle").toBool());
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QTRY_COMPARE(preview->opacity(), 1);
        m_gui.click(m_gui.findButton("Start"));
        QCOMPARE(m_layout->state(), "");
        QVERIFY(!map->property("showOtherRoutes").toBool());
        QTRY_VERIFY(!preview->isVisible());
        QCOMPARE(labels().size(), 0);
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "routeOverview"));
        QTRY_COMPARE(preview->opacity(), 1);
        QVERIFY(!m_gui.findButton("Cancel"));
        m_gui.click(m_gui.findButton("Close"));
        QCOMPARE(m_layout->state(), "");
        CoreThread::run([] {}, true);
        QCOMPARE(m_gui.destinationCount(), 1);

        /* the overview has nothing to show when the trip has ended */
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "routeOverview"));
        QCOMPARE(m_layout->state(), "routeOverview");
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_layout->state(), "");
        QVERIFY(m_gui.setVehicle("Demo"));
        waitForTheDrawers();
    }

    /** Each switch is for its own kind of road, and there is a new route with it */
    void avoidsEachKindOfRoad() {
        parkInTheVillage();
        if (QTest::currentTestFailed()) return;
        const auto *routes = m_layout->findChild<NavitAlternativesModel *>();
        struct pcoord end = place(51.5, 2.109);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(routes->count(), 3);
        QQuickItem *preview = findItem("RoutePreview");
        QVERIFY(QTest::qWaitFor([&] { return preview->opacity() == 1; }));
        m_gui.click(m_gui.findButton("Avoid..."));
        const auto calculated = [&](RoadKinds kinds) {
            const auto route = m_navit->get_route()->result();
            return !route->segments.empty() && route->options.avoid == kinds;
        };
        const QStringList names{
            "Avoid tolls", "Avoid motorways", "Avoid ferries", "Avoid unpaved roads", "Avoid seasonal roads"};
        QCOMPARE(names.size(), qsizetype(all_road_kinds.size()));
        for (qsizetype i = 0; i < names.size(); i++) {
            const RoadKinds kinds = all_road_kinds[i];
            const QQuickItem *option = GuiFixture::findItems(preview, "SwitchRow").value(i);
            QVERIFY(option);
            QCOMPARE(option->property("name").toString(), names[i]);
            QVERIFY(!option->property("active").toBool());
            m_gui.click(option);
            QTRY_VERIFY(calculated(kinds));
            QCOMPARE(m_navit->getRouteOptions().avoid, kinds);
            QTRY_VERIFY(option->property("active").toBool());
            m_gui.click(option);
            QTRY_VERIFY(calculated({}));
            QTRY_VERIFY(!option->property("active").toBool());
        }
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_layout->state(), "");
        QVERIFY(m_gui.setVehicle("Demo"));
    }

    void tellsThatThereIsNoRoute() {
        parkInTheVillage();
        if (QTest::currentTestFailed()) return;
        QQuickItem *preview = findItem("RoutePreview");
        const auto *routes = m_layout->findChild<NavitAlternativesModel *>();
        /* the other part of the map, no street leads there */
        struct pcoord far = place(48.1030, 11.5031), end = place(51.5, 2.109);
        m_navit->set_destination(&far, "Hafenweg 3", 1);
        QTRY_COMPARE(preview->property("message").toString(), "No route found");
        QVERIFY(QTest::qWaitFor([&] { return preview->opacity() == 1; }));
        QVERIFY(!m_gui.findButton("Start")->isEnabled());
        QCOMPARE(routes->count(), 0);
        /* another destination has one */
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(routes->count(), 3);
        QCOMPARE(preview->property("message").toString(), "");
        QVERIFY(m_gui.findButton("Start")->isEnabled());
        m_gui.click(m_gui.findButton("Cancel"));
        QTRY_VERIFY(m_layout->findChild<RouteController *>()->destinations().isEmpty());
        /* the next event closes an overview without a destination, see MainLayout.qml */
        QCoreApplication::processEvents();
        QTRY_COMPARE(m_layout->state(), "");

        /* there is nothing to start, however the overview was opened */
        QTRY_COMPARE(preview->opacity(), 0);
        QVERIFY(QMetaObject::invokeMethod(findItem("MenuDrawer"), "routeOverview"));
        QTRY_COMPARE(preview->opacity(), 1);
        QVERIFY(!m_gui.findButton("Start")->isEnabled());
        m_gui.click(m_gui.findButton("Close"));
        QCOMPARE(m_layout->state(), "");
        QVERIFY(m_gui.setVehicle("Demo"));
    }

    void switchesTheLayout() {
        QCOMPARE(m_navit->getLayouts().size(), QDir(NAVIT_TEST_CONFIG_DIR).entryList({"navit_layout_*.json"}).size());
        QCOMPARE(m_navit->getCurrentLayout()->getName(), "Car-Modern");
        QVERIFY(m_navit->set_layout_by_name("Unknown") != 0);
        for (Layout *layout : m_navit->getLayouts()) {
            QCOMPARE(m_navit->set_layout_by_name(layout->getName()), 0);
            QCOMPARE(m_navit->getCurrentLayout(), layout);
            QVERIFY(!m_window->grabWindow().isNull());
        }

        /* the track is recorded at night */
        QCOMPARE(m_navit->set_layout_by_name("Car"), 0);
        QVERIFY(m_gui.setVehicle("Track"));
        QTRY_COMPARE(m_navit->getCurrentLayout()->getName(), "Car-dark");
        QVERIFY(m_gui.setVehicle("Demo"));
        QCOMPARE(m_navit->set_layout_by_name("Car-Modern"), 0);
    }

    void adaptsToTheSizeOfTheWindow() {
        for (const QSize &size : {QSize(480, 800), QSize(800, 480), QSize(320, 240)}) {
            m_window->resize(size);
            QTRY_COMPARE(QSize(m_navit->get_width(), m_navit->get_height()), size);
            m_window->grabWindow();
        }
    }

    void cleanupTestCase() {
        QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n')));
        m_gui.stop();
    }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestGui test;
    return run_test_part(test);
}

#include "testGui.moc"
