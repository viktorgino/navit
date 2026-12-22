#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

#include "config_loader.h"
#include "core/nmea.h"
#include "core/router.h"
#include "core/track_file.h"
#include "navit.h"
#include "runtime_paths.h"

/** Runs the whole program without a screen, like main.cpp does it */
class TestGui : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    NavitConfig m_config;
    std::unique_ptr<Navit> m_navit;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QQuickItem *m_layout = nullptr; /**< MainLayout.qml */
    QStringList m_warnings;

    /** Find an item by the name of its type in QML, also if it isn't visible */
    static QList<QQuickItem *> findItems(QQuickItem *parent, const QByteArray &type) {
        QList<QQuickItem *> ret;
        for (QQuickItem *item : parent->childItems()) {
            if (QByteArray(item->metaObject()->className()).startsWith(type)) ret << item;
            ret << findItems(item, type);
        }
        return ret;
    }

    QQuickItem *findItem(const QByteArray &type) { return findItems(m_layout, type).value(0); }

    static bool hasContent(const QImage &image) {
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                if (image.pixel(x, y) != image.pixel(0, 0)) return true;
            }
        }
        return false;
    }

    static struct pcoord place(double lat, double lng) {
        const Point2i c = from_geo(projection_mg, {lat, lng}).value_or(Point2i{});
        return {projection_mg, c.x, c.y};
    }

    /** Drive along Hauptstraße, once per second */
    static std::vector<GeoCoord> track() {
        std::vector<GeoCoord> ret;
        for (int i = 0; i <= 20; i++) ret.push_back({48.1002 + 0.00004 * i, 11.501 + 0.0002 * i});
        return ret;
    }

    void writeTrack() {
        QFile file(m_dir.filePath("track.nmea"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        PositionRecord record;
        record.fix = {.speed = 55, .direction = 73, .valid = true, .timestampSecs = 1700000000};
        for (const GeoCoord &coord : track()) {
            record.fix.coord = coord;
            record.fix.timestampSecs++;
            file.write(to_nmea(record));
        }
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QStandardPaths::setTestModeEnabled(true); /* the size of the window is stored there */
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        qputenv("NAVIT_SHAREDIR", m_dir.path().toLocal8Bit());
        QVERIFY(QDir().mkdir(m_dir.filePath("icons")));
        for (const QFileInfo &icon : QDir(NAVIT_TEST_ICONS_DIR).entryInfoList({"nav_*.svg"}))
            QVERIFY(QFile::copy(icon.filePath(), m_dir.filePath("icons/" + icon.fileName())));
        for (const QString &name : QDir(NAVIT_TEST_CONFIG_DIR).entryList({"*.json"}))
            QVERIFY(QFile::copy(QString(NAVIT_TEST_CONFIG_DIR "/") + name, m_dir.filePath(name)));
        QVERIFY(QFile::copy(NAVIT_TEST_DATA_DIR "/search_test.bin", m_dir.filePath("map.bin")));

        QFile file(m_dir.filePath("navit.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        config["center"] = "4806 N 1130 E";
        config["mapsets"] = QJsonArray{
            QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "binfile"}, {"data", "map.bin"}}}}},
        };
        config["speech"] = QJsonObject{{"enabled", false}};
        writeTrack();
        QJsonArray vehicles = config["vehicle"].toArray();
        vehicles.append(QJsonObject{
            {"name", "Track"},
            {"enabled", true},
            {"profilename", "bike"},
            {"source", "file:" + m_dir.filePath("track.nmea")},
            {"interval", 50},
            {"on_eof", "stop"},
            {"log", QJsonObject{{"enabled", true}, {"type", "gpx"}, {"data", "log.gpx"}, {"flush_size", 100000}}},
        });
        vehicles.append(
            QJsonObject{{"name", "Old"}, {"enabled", true}, {"profilename", "car_avoid_tolls"}, {"source", "demo://"}});
        config["vehicle"] = vehicles;
        QFile::remove(file.fileName());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(config).toJson());
        file.close();
        QVERIFY(QDir::setCurrent(m_dir.path()));

        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());
        QString error;
        QVERIFY2(ConfigLoader::loadNavit("navit.json", m_config, &error), qPrintable(error));
        m_navit = std::make_unique<Navit>(m_config);
        m_engine = std::make_unique<QQmlApplicationEngine>();
        for (const QString &path : NavitPaths::qmlImportPaths()) m_engine->addImportPath(path);
        connect(m_engine.get(), &QQmlEngine::warnings, this, [this](const QList<QQmlError> &warnings) {
            for (const QQmlError &warning : warnings) m_warnings << warning.toString();
        });
        m_engine->load(QUrl("qrc:/mainWindow.qml"));
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
        QVERIFY2(m_window, qPrintable(m_warnings.join('\n')));
        m_layout = findItems(m_window->contentItem(), "MainLayout").value(0);
        QVERIFY(m_layout);
    }

    void showsTheMap() {
        QTRY_VERIFY(m_navit->get_width() > 0);
        QCOMPARE(QSize(m_navit->get_width(), m_navit->get_height()), m_window->size());
        QVERIFY(findItem("MapView2D"));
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

    void calculatesARoute() {
        struct pcoord start = place(48.0970, 11.4993), end = place(48.1030, 11.5031);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "Destination", 1);
        QTRY_VERIFY(!m_navit->get_route()->result()->segments.empty());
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
        QTRY_VERIFY(m_navit->get_route()->result()->segments.empty());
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
        QTRY_VERIFY(!m_navit->get_route()->result()->segments.empty());

        QVERIFY(m_navit->setVehicle("Demo"));
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(m_navit->getVehicleProfile()->name, "car");
        m_navit->set_destination(nullptr, nullptr, 0);

        QFile file(m_dir.filePath("log.gpx"));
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

    /** The profile "car_avoid_tolls" doesn't exist any more */
    void replacesTheOldProfileForTolls() {
        QCOMPARE(m_navit->getRouteOptions(), RouteOptions());
        QVERIFY(m_navit->setVehicle("Old"));
        QTRY_COMPARE(m_navit->getRouteOptions().avoid, RoadKinds(RoadKind::Toll));
        QCOMPARE(m_navit->getVehicleProfile()->name, "car");
        QVERIFY(!m_navit->getBookmarks().routeOptions());

        /* the user can change it, and that is kept */
        m_navit->setAvoided(RoadKind::Toll, false);
        QTRY_COMPARE(m_navit->getBookmarks().routeOptions(), RouteOptions());
        QSignalSpy changed(&m_navit->getSignals(), &NavitSignals::vehicleChanged);
        QVERIFY(m_navit->setVehicle("Demo"));
        QVERIFY(m_navit->setVehicle("Old"));
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(m_navit->getRouteOptions(), RouteOptions());
        QVERIFY(m_navit->setVehicle("Demo"));
        QTRY_COMPARE(changed.size(), 3);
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

    void hasNoWarnings() { QVERIFY2(m_warnings.isEmpty(), qPrintable(m_warnings.join('\n'))); }

    void cleanupTestCase() {
        if (m_navit) m_navit->shutdown();
        m_engine.reset();
        m_navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    QGuiApplication app(argc, argv);
    app.setApplicationName("Navit");
    app.setOrganizationName("navit-test");
    TestGui test;
    return QTest::qExec(&test, argc, argv);
}

#include "testGui.moc"
