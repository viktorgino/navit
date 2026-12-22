#include "testMapPlugin.h"

#include <QSemaphore>
#include <QSignalSpy>

#include "core/core_thread.h"
#include "core/router.h"
#include "core/track_file.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "gui_fixture.h"

Q_IMPORT_PLUGIN(RecordingMapFactory)

/** The whole program, see GuiFixture */
class TestGui : public QObject {
    Q_OBJECT

    GuiFixture m_gui;
    Navit *m_navit = nullptr;
    QQuickWindow *m_window = nullptr;
    QQuickItem *m_layout = nullptr; /**< MainLayout.qml */

    QQuickItem *findItem(const QByteArray &type) const { return m_gui.findItem(type); }

    static bool hasContent(const QImage &image) {
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                if (image.pixel(x, y) != image.pixel(0, 0)) return true;
            }
        }
        return false;
    }

    static struct pcoord place(double lat, double lng) { return GuiFixture::place(lat, lng); }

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

    void writeTrack(const QString &name, const std::vector<GeoCoord> &track, double direction) {
        std::vector<PositionRecord> records;
        PositionRecord record;
        record.fix = {.speed = 55, .direction = direction, .valid = true, .timestampSecs = 1700000000};
        for (const GeoCoord &coord : track) {
            record.fix.coord = coord;
            record.fix.timestampSecs++;
            records.push_back(record);
        }
        m_gui.writeTrack(name, records);
    }

   private slots:
    void initTestCase() {
        writeTrack("track.nmea", track(), 73);
        writeTrack("limited.nmea", limitedTrack(), 355);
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
            });
            config["vehicle"] = vehicles;
            config["developer"] = true;
            config["mapsets"] = QJsonArray{
                QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "recording"}, {"data", "map.bin"}}}}},
            };
        });
        if (QTest::currentTestFailed()) return;
        m_navit = m_gui.navit.get();
        m_window = m_gui.window;
        m_layout = m_gui.layout;
    }

    void showsTheMap() {
        /* there is a second run with this renderer, see CMakeLists.txt */
        if (qgetenv("NAVIT_RENDERER") == "gpu") {
            QVERIFY(findItem("MapViewGpu"));
            QVERIFY(!findItem("MapView2D"));
        }
        else {
            QTRY_VERIFY(m_navit->get_width() > 0);
            QCOMPARE(QSize(m_navit->get_width(), m_navit->get_height()), m_window->size());
            QVERIFY(findItem("MapView2D"));
        }
        QTRY_VERIFY(hasContent(m_window->grabWindow()));
    }

    /** All lists of the menu, which are only created when they are opened */
    void opensTheMenus() {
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
        QVERIFY(QMetaObject::invokeMethod(search, "searchPOIs", QVariant("")));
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
        QTRY_VERIFY(!findItem("SearchDrawer")->isVisible()); /* it is still moving away */
        for (const bool active : {false, true}) {
            QTest::mouseClick(m_window, Qt::LeftButton, {}, tracking->mapToScene(QPointF(5, 5)).toPoint());
            QTRY_COMPARE(m_navit->isTracking(), active);
            QTRY_COMPARE(tracking->property("text").toString(), active ? "Tracking : true" : "Tracking : false");
        }
    }

    /** The popup of a place is open at once, its address is searched by another thread */
    void showsAPlace() {
        QObject *popup = nullptr;
        for (QObject *object : m_layout->findChildren<QObject *>()) {
            if (QByteArray(object->metaObject()->className()).startsWith("MapPinpointPopup")) popup = object;
        }
        QVERIFY(popup);
        auto *controller = m_layout->findChild<PlaceController *>();
        QVERIFY(controller);
        QSignalSpy changed(controller, SIGNAL(addressChanged()));
        const auto open = [&](const struct pcoord &c, const char *name = "") {
            QVERIFY(QMetaObject::invokeMethod(
                m_layout, "openPinpoint", QVariant(QPoint(100, 100)), QVariant(QPoint(c.x, c.y)), QVariant(name)));
        };
        const auto text = [&](const char *name) { return popup->property(name).toString(); };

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
        const bool opened = popup->property("opened").toBool();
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
        QVERIFY(QMetaObject::invokeMethod(popup, "close"));
        QVERIFY(!controller->isSearching());
        QCOMPARE(text("label"), "");
        changed.clear();
        CoreThread::run([] {}, true);
        QTest::qWait(50);
        QCOMPARE(changed.size(), 0);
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

        QQuickItem *arrow = nullptr;
        for (QQuickItem *button : GuiFixture::findItems(drawer, "ThemeButton")) {
            if (button->property("icon").toString().endsWith("md-arrow-forward.svg")) arrow = button;
        }
        QVERIFY(arrow && arrow->isVisible());
        QTRY_COMPARE(drawer->x(), 0); /* it is still moving */
        QTest::mouseClick(m_window, Qt::LeftButton, {}, arrow->mapToScene(arrow->boundingRect().center()).toPoint());
        QTRY_COMPARE(m_navit->get_route()->destinationCount(), 1);
        QCOMPARE(m_navit->get_route()->destinationDescription(0), "80331 Alphastadt, Germany");
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QVERIFY(drawer->state().isEmpty());
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(m_navit->get_route()->destinationCount(), 0);
        m_layout->setState("");
    }

    void calculatesARoute() {
        struct pcoord start = place(48.0970, 11.4993), end = place(48.1030, 11.5031);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "Destination", 1);
        QTRY_VERIFY(!m_navit->get_route()->result().segments.empty());
        QTRY_COMPARE(m_layout->state(), "routeOverview");
        QQuickItem *bar = findItem("DestinationBar");
        QVERIFY(bar);
        QTRY_VERIFY(!bar->property("distanceLeft").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(bar, "startButtonClicked"));
        QCOMPARE(m_layout->state(), "");
        /* the vehicle of the demo plugin drives along the route */
        QTRY_VERIFY(m_navit->getVehicleState().valid);
        QTRY_VERIFY(findItem("SpeedGauge")->property("speed").toInt() > 0);
        m_window->grabWindow();
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_navit->get_route()->result().segments.empty());
    }

    /** Replay a track, record it, and go back to the other vehicle */
    void switchesTheVehicle() {
        QCOMPARE(m_navit->getVehicleName(), "Demo");
        QVERIFY(m_navit->getVehicleNames().contains("Track"));
        QVERIFY(!m_navit->setVehicle("Unknown"));
        QSignalSpy changed(&m_navit->getSignals(), &NavitSignals::vehicleChanged);
        struct pcoord end = place(48.1030, 11.5031);
        m_navit->set_destination(&end, "Destination", 1);
        QVERIFY(m_navit->setVehicle("Track"));
        QTRY_COMPARE(changed.size(), 1);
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
        QTRY_VERIFY(!m_navit->get_route()->result().segments.empty());

        QVERIFY(m_navit->setVehicle("Demo"));
        QTRY_COMPARE(changed.size(), 2);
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
        QVERIFY(m_navit->setVehicle("Too fast"));
        QTRY_VERIFY(shows(55, 30, "km/h", true));
        const QQuickItem *street = findItem("StreetLabel");
        QTRY_COMPARE(street->property("street").toString(), "Hafenweg");
        QTRY_VERIFY(street->isVisible()); /* the bar around it is animated */

        /* without the tracking nobody knows which street it is */
        m_navit->setTracking(false);
        QTRY_VERIFY(shows(55, -1, "km/h", false));
        QTRY_VERIFY(!street->isVisible());
        CoreThread::run([this] { m_navit->get_navigation()->setImperial(true); });
        m_navit->setTracking(true);
        QTRY_VERIFY(shows(34, 19, "mph", true));
        QTRY_VERIFY(street->isVisible());

        CoreThread::run([this] { m_navit->get_navigation()->setImperial(false); });
        QVERIFY(m_navit->setVehicle("Demo"));
        QTRY_COMPARE(gauge->property("speedUnit").toString(), "km/h");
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
        QVERIFY(m_navit->setVehicle("Track"));
        QTRY_COMPARE(m_navit->getCurrentLayout()->getName(), "Car-dark");
        QVERIFY(m_navit->setVehicle("Demo"));
        QCOMPARE(m_navit->set_layout_by_name("Car-Modern"), 0);
    }

    void adaptsToTheSizeOfTheWindow() {
        for (const QSize &size : {QSize(480, 800), QSize(800, 480), QSize(320, 240)}) {
            m_window->resize(size);
            QTRY_COMPARE(QSize(m_navit->get_width(), m_navit->get_height()), size);
            m_window->grabWindow();
        }
    }

    void hasNoWarnings() { QVERIFY2(m_gui.warnings.isEmpty(), qPrintable(m_gui.warnings.join('\n'))); }

    void cleanupTestCase() { m_gui.stop(); }
};

int main(int argc, char **argv) {
    GuiFixture::prepareEnvironment();
    QGuiApplication app(argc, argv);
    GuiFixture::prepareApplication(app);
    TestGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testGui.moc"
