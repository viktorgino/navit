#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

#include "config_loader.h"
#include "core/core_thread.h"
#include "graphics/graphics_qt.h"
#include "graphics/gui/navitfavouritesmodel.h"
#include "graphics/gui/navithelper.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/navitrecentsmodel.h"
#include "graphics/gui/navitsearchmodel.h"
#include "graphics/gui/navitvehiclesmodel.h"
#include "navit.h"

extern "C" {
#include "file.h"
#include "main.h"
}

/** Two streets, a wood and two cafes around 51.5 N 0 E */
static const char *const map_data =
    "type=street_3_city label=\"First Street\"\n0.0000 51.4950\n0.0000 51.5050\n"
    "type=street_1_city label=\"Second Street\"\n-0.0100 51.5000\n0.0100 51.5000\n"
    "type=poly_wood\n0.0010 51.5010\n0.0060 51.5010\n0.0060 51.5040\n0.0010 51.5040\n0.0010 51.5010\n"
    "type=poi_cafe label=\"Far Cafe\"\n0.0050 51.5000\n"
    "type=poi_cafe label=\"Near Cafe\"\n0.0005 51.5000\n"
    "type=poi_bank label=\"Bank\"\n0.0020 51.5000\n"
    "type=poi_cafe label=\"Other Town\"\n1.0000 51.5000\n";

static const char *const window_qml = R"(
import QtQuick
import QtQuick.Window
import Navit 1.0
import Navit.Graphics 2.0
Window {
    width: 400; height: 300; visible: true
    NavitMap { objectName: "map"; anchors.fill: parent; navit: Navit }
}
)";

/**
 * Runs Navit with the graphics plugin and a map in a window. There can only be one event thread per process, so that
 * all tests share the same instance.
 */
class TestGraphicsQt : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    NavitConfig m_config;
    std::unique_ptr<Navit> m_navit;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    QQuickWindow *m_window = nullptr;
    QQuickItem *m_map = nullptr;
    GraphicsQt *m_graphics = nullptr;

    void writeFile(const QString &name, const QByteArray &content) {
        QFile file(m_dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }

    /** The default configuration with the plugins and the map of this test */
    void writeConfig() {
        QFile file(NAVIT_TEST_CONFIG_DIR "/navit.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(!config.isEmpty());
        config["center"] = "5130 N 0000 E";
        config["plugins"] = QJsonArray{
            QJsonObject{{"path", "graphics_qt"}, {"active", true}},
            QJsonObject{{"path", "map_textfile"}, {"active", true}},
#ifdef NAVIT_ENABLE_TRAFFIC
            QJsonObject{
                {"path", "traffic_mock"},
                { "active",
                  true }},
#endif
        };
        config["traffic"] = QJsonArray{QJsonObject{{"type", "mock"}, {"data", "traffic.json"}}};
        config["mapsets"] = QJsonArray{
            QJsonObject{{"maps", QJsonArray{QJsonObject{{"type", "textfile"}, {"data", "map.txt"}}}}},
        };
        writeFile("navit.json", QJsonDocument(config).toJson());
    }

    static bool hasContent(const QImage &image) {
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                if (image.pixel(x, y) != image.pixel(0, 0)) return true;
            }
        }
        return false;
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        writeFile("map.txt", map_data);
        writeFile(
            "traffic.json",
            R"({"events": [{"id": "1", "line": ["51.5,0.004", "51.5,0.008"], "direction": "both", "delay": 6000}]})");
        QVERIFY(QFile::copy(
            NAVIT_TEST_CONFIG_DIR "/navit_layout_car_modern.json", m_dir.filePath("navit_layout_car_modern.json")));
        QVERIFY(QFile::copy(
            NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", m_dir.filePath("navit_vehicleprofiles.json")));
        writeConfig();
        QVERIFY(QDir::setCurrent(m_dir.path()));

        QByteArray program = QCoreApplication::applicationFilePath().toLocal8Bit();
        main_init(program.data());
        file_init();

        QString error;
        QVERIFY2(ConfigLoader::loadNavit("navit.json", m_config, &error), qPrintable(error));
        m_navit = std::make_unique<Navit>(m_config);

        m_engine = std::make_unique<QQmlApplicationEngine>();
        m_engine->loadData(window_qml);
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
        QVERIFY(m_window);
        m_map = m_window->findChild<QQuickItem *>("map");
        QVERIFY(m_map);
        auto *instance = m_map->property("navit").value<NavitInstance *>();
        QVERIFY(instance);
        m_graphics = static_cast<GraphicsQt *>(&instance->getGraphics());
    }

    void iconsRender_data() {
        QTest::addColumn<QString>("name");
        for (const char *name : {"charging_station", "tram", "dimension_2D", "dimension_3D"})
            QTest::newRow(name) << name;
    }

    void iconsRender() {
        QFETCH(const QString, name);
        QTest::failOnWarning();
        QSvgRenderer renderer(QStringLiteral(NAVIT_TEST_ICONS_DIR "/%1.svg").arg(name));
        QVERIFY(renderer.isValid());
        QImage image(48, 48, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        renderer.render(&painter);
        painter.end();
        QImage empty(image.size(), image.format());
        empty.fill(Qt::transparent);
        QVERIFY(image != empty);
    }

    void drawsMapInSizeOfItem() {
        QTRY_VERIFY(hasContent(m_graphics->frame().map));
        const GraphicsFrame frame = m_graphics->frame();
        QCOMPARE(frame.map.size(), QSize(400, 300));
        QCOMPARE(frame.map.format(), QImage::Format_ARGB32_Premultiplied);
        QVERIFY(frame.background.isValid());
        QTRY_VERIFY(hasContent(m_window->grabWindow()));
    }

    void framesDontChangeOnceTaken() {
        const GraphicsFrame frame = m_graphics->frame();
        const QImage before = frame.map.copy();

        QVERIFY(QMetaObject::invokeMethod(m_map, "mapMove", 0, 0, 40, 30));
        QTRY_VERIFY(m_graphics->frame().map != before);
        QVERIFY(QMetaObject::invokeMethod(m_map, "mapMove", 40, 30, 0, 0));
        QTRY_VERIFY(m_graphics->frame().map == before);

        QVERIFY(frame.map == before);
    }

    void zoomLevelFollowsMap() {
        const int zoomLevel = m_map->property("zoomLevel").toInt();
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomIn", 2));
        QTRY_COMPARE(m_map->property("zoomLevel").toInt(), zoomLevel + 1);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomOut", 2));
        QTRY_COMPARE(m_map->property("zoomLevel").toInt(), zoomLevel);
    }

    void propertiesFollowNavit() {
        for (const char *name : {"tracking", "autoZoom", "followVehicle"}) {
            const bool value = m_map->property(name).toBool();
            QVERIFY(m_map->setProperty(name, !value));
            QTRY_COMPARE(m_map->property(name).toBool(), !value);
            QVERIFY(m_map->setProperty(name, value));
            QTRY_COMPARE(m_map->property(name).toBool(), value);
        }
        QVERIFY(m_map->setProperty("orientation", 90));
        QTRY_COMPARE(m_map->property("orientation").toInt(), 90);
        QVERIFY(m_map->setProperty("orientation", 0));
        QTRY_COMPARE(m_map->property("orientation").toInt(), 0);
    }

    void modelsFollowTheBookmarks() {
        auto *navit = m_map->property("navit").value<NavitInstance *>();
        BookmarksStore &store = navit->getNavit().getBookmarks();
        const auto labels = [](const NavitPlacesModel &model) {
            QStringList ret;
            for (int i = 0; i < model.rowCount(); i++)
                ret << model.data(model.index(i, 0), NavitPlacesModel::LabelRole).toString();
            return ret;
        };
        store.addFavourite({"Zoo", {48.1, 11.5}});
        NavitFavouritesModel favourites;
        favourites.setNavit(navit);
        QCOMPARE(labels(favourites), QStringList{"Zoo"});
        NavitRecentsModel recents;
        recents.setNavit(navit);
        QCOMPARE(labels(recents), QStringList());

        NavitHelper::addBookmark(navit->getNavit(), "Park", 1280000, 6120000);
        QTRY_COMPARE(labels(favourites), (QStringList{"Zoo", "Park"}));
        QCOMPARE(
            favourites.data(favourites.index(1, 0), NavitPlacesModel::CoordinatesRole).toPoint(),
            QPoint(1280000, 6120000));
        favourites.move(1, 0);
        favourites.rename(1, "Animals");
        QTRY_COMPARE(labels(favourites), (QStringList{"Park", "Animals"}));

        favourites.setAsDestination(1);
        QTRY_COMPARE(labels(recents), QStringList{"Animals"});
        favourites.remove(0);
        favourites.remove(5);
        QTRY_COMPARE(labels(favourites), QStringList{"Animals"});
        recents.addAsBookmark(0); /* it is one already */
        recents.remove(0);
        QTRY_COMPARE(labels(recents), QStringList());
        QCOMPARE(labels(favourites), QStringList{"Animals"});
    }

    void findsAddressStepByStep() {
        auto *navit = m_map->property("navit").value<NavitInstance *>();
        NavitSearchModel model;
        model.setNavit(navit);
        QSignalSpy place(&model, SIGNAL(placeRequested(QPoint, QString)));
        QVERIFY(place.isValid());
        model.setSearchType(NavitSearchModel::SearchCountry);
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchCountry);
        for (const char *text : {"G", "Ge", "Germ"}) model.setSearchQuery(text);
        QTRY_COMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), NavitSearchModel::NameRole).toString(), "Germany");
        QCOMPARE(model.data(model.index(0, 0), NavitSearchModel::DistanceRole).toInt(), -1);
        model.viewResultOnMap(0); /* it has no position */
        model.select(0);
        QCOMPARE(model.property("country").toString(), "Germany");
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchTown);
        QCOMPARE(model.getSearchQuery(), "");
        QCOMPARE(model.rowCount(), 0);
        /* a step can't be left out */
        model.setSearchType(NavitSearchModel::SearchHouse);
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchTown);
        model.setSearchType(NavitSearchModel::SearchCountry);
        QCOMPARE(model.getSearchQuery(), "Germ");
        QCOMPARE(model.property("country").toString(), "");
        QTRY_COMPARE(model.rowCount(), 1);
        QCOMPARE(place.size(), 0);
        model.setSearchQuery("Fr");
        model.reset(); /* while it waits */
        QTest::qWait(300);
        QCOMPARE(model.rowCount(), 0);
    }

    void findsPointsOfInterest() {
        auto *navit = m_map->property("navit").value<NavitInstance *>();
        NavitPOIModel model;
        model.setNavit(navit);
        const auto names = [&] {
            QStringList ret;
            for (int i = 0; i < model.rowCount(); i++)
                ret << model.data(model.index(i, 0), NavitPOIModel::NameRole).toString();
            return ret;
        };
        model.search("poi_cafe", -1, -1, 2000);
        QTRY_COMPARE(names(), (QStringList{"Near Cafe", "Far Cafe"}));
        model.search("", -1, -1, 2000);
        QTRY_COMPARE(names(), (QStringList{"Near Cafe", "Bank", "Far Cafe"}));

        /* no results of an earlier search */
        for (int i = 0; i < 50; i++) {
            model.search("", -1, -1, 2000);
            if (i % 2) QTest::qWait(1);
            model.search("poi_bank", -1, -1, 2000);
        }
        QTRY_COMPARE(names(), QStringList{"Bank"});
        QTest::qWait(20);
        QCOMPARE(names(), QStringList{"Bank"});
        model.search("poi_cafe", -1, -1, 2000);
        model.reset();
        QTest::qWait(20);
        QCOMPARE(names(), QStringList());
        model.search("", -1, -1, 2000); /* destroyed while searching */
    }

    void overlayIsShownWhenFinished() {
        const auto on_core_thread = [](std::function<void()> task) { CoreThread::run(std::move(task), true); };
        std::unique_ptr<GraphicsQt> overlay;
        GraphicsContextQt gc;
        gc.set_foreground(Qt::red);

        on_core_thread([&] {
            overlay = std::make_unique<GraphicsQt>(point{10, 20}, 8, 4, 0, *m_graphics);
            overlay->draw_mode(draw_mode_begin);
            point origin{0, 0};
            overlay->draw_rectangle(&gc, &origin, 8, 4);
        });
        QCOMPARE(m_graphics->frame().overlays.size(), 1);
        QVERIFY(m_graphics->frame().overlays[0].image.isNull());

        on_core_thread([&] {
            point position{30, 40};
            overlay->draw_drag(&position);
            overlay->draw_mode(draw_mode_end);
        });
        const GraphicsFrame frame = m_graphics->frame();
        QCOMPARE(frame.overlays[0].image.size(), QSize(8, 4));
        QCOMPARE(frame.overlays[0].image.pixelColor(3, 3), QColor(Qt::red));
        QCOMPARE(frame.overlays[0].position, QPoint(30, 40));

        on_core_thread([&] { overlay->overlay_disable(1); });
        QCOMPARE(m_graphics->frame().overlays.size(), 0);
        on_core_thread([&] { overlay.reset(); });
        QCOMPARE(m_graphics->frame().overlays.size(), 0);
    }

    void itemWithoutNavitDrawsNothing() {
        QQmlComponent component(m_engine.get());
        component.setData("import Navit.Graphics 2.0\nNavitMap { width: 50; height: 50 }", QUrl());
        std::unique_ptr<QObject> object(component.create());
        QVERIFY2(object, qPrintable(component.errorString()));
        auto *item = qobject_cast<QQuickItem *>(object.get());
        item->setParentItem(m_window->contentItem());
        item->setSize({60, 60});
        QVERIFY(QMetaObject::invokeMethod(item, "zoomIn", 2));
        QVERIFY(QMetaObject::invokeMethod(item, "mapMove", 0, 0, 1, 1));
        m_window->grabWindow();
    }

    void survivesConcurrentPanZoomAndResize() {
        for (int i = 0; i < 300; i++) {
            const int x = 150 + (i * 37) % 60;
            QMetaObject::invokeMethod(m_map, "mapMove", 150, 150, x, 170);
            QMetaObject::invokeMethod(m_map, i % 2 ? "zoomInToPoint" : "zoomOutFromPoint", 2, x, 100);
            if (i % 5 == 0) m_window->resize(200 + (i * 31) % 400, 150 + (i * 17) % 300);
            if (i % 7 == 0) m_map->setProperty("pitch", (i % 3) * 20);
            QCoreApplication::processEvents();
            const GraphicsFrame frame = m_graphics->frame();
            if (!frame.map.isNull()) QVERIFY(frame.map.sizeInBytes() > 0);
        }
        m_window->resize(320, 240);
        QTRY_COMPARE(m_graphics->frame().map.size(), QSize(320, 240));
    }

    /** The list in the menu, and the route that is calculated again */
    void switchesVehicleProfile() {
        auto *navit = m_map->property("navit").value<NavitInstance *>();
        NavitVehiclesModel model;
        model.setNavit(navit);
        const auto active = [&] {
            QStringList ret;
            for (int i = 0; i < model.rowCount(); i++) {
                const QModelIndex index = model.index(i, 0);
                if (!model.data(index, NavitVehiclesModel::ImageUrlRole).toString().isEmpty())
                    ret << model.data(index, NavitVehiclesModel::NameRole).toString();
            }
            return ret;
        };
        QCOMPARE(model.rowCount(), int(m_navit->getVehicleProfiles().size()));
        QCOMPARE(active(), QStringList{"car"});

        const auto route_time = [&] {
            const RouteResult res = m_navit->get_route()->result();
            return res.segments.empty() ? -1L : long(res.totalTime);
        };
        const auto place = [](double lat, double lng) {
            const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
            return pcoord{projection_mg, c->x, c->y};
        };
        struct pcoord start = place(51.4960, 0), end = place(51.5040, 0);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        QTRY_VERIFY(route_time() > 0);
        const long car_time = route_time(); /* 40 km/h */

        QSignalSpy changed(&m_navit->getSignals(), &NavitSignals::vehicleProfileChanged);
        model.setVehicle("pedestrian"); /* 5 km/h */
        QTRY_COMPARE(active(), QStringList{"pedestrian"});
        QTRY_VERIFY(std::abs(route_time() - 8 * car_time) < 50);
        QCOMPARE(m_navit->getVehicleProfile()->name, "pedestrian");
        QCOMPARE(changed.count(), 1);

        QVERIFY(m_navit->setVehicleProfile("pedestrian"));
        QVERIFY(!m_navit->setVehicleProfile("plane"));
        QVERIFY(m_navit->setVehicleProfile("car"));
        QTRY_COMPARE(active(), QStringList{"car"});
        QTRY_COMPARE(route_time(), car_time);
        QCOMPARE(changed.count(), 2);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(route_time(), -1);
    }

    /** The delay of traffic.json is on the only street to the destination. It is ignored without NAVIT_ENABLE_TRAFFIC.
     */
    void usesTrafficInformation() {
        const auto place = [](double lat, double lng) {
            const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
            return pcoord{projection_mg, c->x, c->y};
        };
        struct pcoord start = place(51.5, -0.009), end = place(51.5, 0.009);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        const auto result = [&] { return m_navit->get_route()->result(); };
        const auto done = [&] {
            const RouteStatus status = result().status;
            return status == RouteStatus::DoneNew || status == RouteStatus::DoneIncremental;
        };
#ifdef NAVIT_ENABLE_TRAFFIC
        QTRY_VERIFY(done() && result().totalTime > 60000);
#else
        QTRY_VERIFY(done());
        QVERIFY(result().totalTime < 60000);
#endif
        QCOMPARE(result().segments.size(), std::size_t(1));
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(result().segments.empty());
    }

    void cleanupTestCase() {
        /* the same order as in start_real.cpp */
        if (m_navit) m_navit->shutdown();
        m_engine.reset();
        m_navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    TestGraphicsQt test;
    return QTest::qExec(&test, argc, argv);
}

#include "testGraphicsQt.moc"
