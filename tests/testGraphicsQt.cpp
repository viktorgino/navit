#include <QAbstractItemModelTester>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QPointingDevice>
#include <algorithm>
#include <memory>
#include <mutex>

#include "config_loader.h"
#include "core/core_thread.h"
#include "core/plugin_registry.h"
#include "graphics/graphics_qt.h"
#include "graphics/gui/navigationstate.h"
#include "graphics/gui/navitalternativesmodel.h"
#include "graphics/gui/navitfavouritesmodel.h"
#include "graphics/gui/navithelper.h"
#include "graphics/gui/navitpoimodel.h"
#include "graphics/gui/navitrecentsmodel.h"
#include "graphics/gui/navitsearchmodel.h"
#include "graphics/gui/navitoptionsmodel.h"
#include "graphics/gui/placecontroller.h"
#include "graphics/gui/routecontroller.h"
#include "graphics/gui/searchcontroller.h"
#include "graphics/gui/windowinsets.h"
#include "gui_fixture.h"
#include "navit.h"
#include "package_folder.h"
#include "place_pins.h"
#include "recording_map.h"
#include "runtime_paths.h"
#include "signal_counter.h"

/** Two streets, a wood and two cafes around 51.5 N 0 E, a cafe and a church at 51.5 N 1 E, and three roads between two
 * villages around 51.5 N 2 E */
static const char *const map_data =
    "type=street_3_city label=\"First Street\"\n0.0000 51.4950\n0.0000 51.5050\n"
    "type=street_1_city label=\"Second Street\"\n-0.0100 51.5000\n0.0100 51.5000\n"
    "type=poly_wood\n0.0010 51.5010\n0.0060 51.5010\n0.0060 51.5040\n0.0010 51.5040\n0.0010 51.5010\n"
    "type=poi_cafe label=\"Far Cafe\"\n0.0050 51.5000\n"
    "type=poi_cafe label=\"Near Cafe\"\n0.0005 51.5000\n"
    "type=poi_bank label=\"Bank\"\n0.0020 51.5000\n"
    "type=poi_cafe label=\"Other Town\"\n1.0000 51.5000\n"
    "type=poi_church label=\"Old Church\"\n1.0010 51.5000\n"
    "type=street_4_land label=\"Long Road\"\n1.9000 51.5000\n1.9900 51.5000\n"
    "type=street_4_land label=\"West Village\"\n1.9900 51.5000\n2.0000 51.5000\n"
    "type=street_4_land label=\"East Village\"\n2.1000 51.5000\n2.1100 51.5000\n"
    "type=street_4_land label=\"Valley Road\"\n2.0000 51.5000\n2.1000 51.5000\n"
    "type=street_4_land label=\"Hill Road\" flags=67109888\n2.0000 51.5000\n2.0500 51.5080\n2.1000 51.5000\n"
    "type=street_4_land label=\"Forest Road\"\n2.0000 51.5000\n2.0500 51.4860\n2.1000 51.5000\n";

static const char *const window_qml = R"(
import QtQuick
import QtQuick.Window
import NavitGUI
Window {
    width: 400; height: 300; visible: true
    MapView2D { objectName: "map"; anchors.fill: parent; navit: NavitController }
}
)";

/** Routes that don't come from the core, and the row that was chosen last */
class FakeRoutes : public NavitAlternativesModel {
    Q_OBJECT

   public:
    using NavitAlternativesModel::show;
    int chosen = -1;
    Q_INVOKABLE void select(int row) { chosen = row; }

    static RouteChoice route(quint64 number, int minutes, const QList<QPoint> &places = {}, bool current = false) {
        return {.number = number, .seconds = minutes * 60, .current = current, .places = places};
    }
};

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
        config["speech"] = QJsonObject{{"enabled", false}, {"type", "null"}}; /* is slow without an audio device */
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
        /* The names of the vehicles are needed, but none of them drives. With NAVIT_STATIC_PLUGINS the one for
         * demonstrations would, although it isn't in this list. */
        QJsonArray vehicles = config["vehicle"].toArray();
        for (QJsonValueRef vehicle : vehicles) {
            QJsonObject object = vehicle.toObject();
            object["active"] = 0;
            vehicle = object;
        }
        config["vehicle"] = vehicles;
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

    static QStringList activeOptions(const NavitOptionsModel &model) {
        QStringList ret;
        for (int i = 0; i < model.rowCount(); i++) {
            const QModelIndex index = model.index(i);
            const bool active = model.data(index, NavitOptionsModel::ActiveRole).toBool();
            if (active == model.data(index, NavitOptionsModel::ImageUrlRole).toString().isEmpty())
                return {"wrong icon"};
            if (active) ret << model.data(index, NavitOptionsModel::NameRole).toString();
        }
        return ret;
    }

    static void selectOption(NavitOptionsModel &model, const QString &name) {
        const QModelIndexList found = model.match(model.index(0), NavitOptionsModel::NameRole, name);
        QCOMPARE(found.size(), 1);
        model.select(found[0].row());
    }

    /** Where a coordinate of the map is in the window */
    QPoint toScreen(Point2i coordinate) {
        std::optional<Point2i> p;
        CoreThread::run([&] { p = m_navit->get_trans()->toScreen(projection_mg, coordinate); }, true);
        return p ? QPoint(p->x, p->y) : QPoint(-1, -1);
    }

    Point2i toMap(QPoint position) {
        std::optional<Point2i> p;
        CoreThread::run([&] { p = m_navit->get_trans()->toMap({position.x(), position.y()}); }, true);
        return p.value_or(Point2i{});
    }

    /** What the item of the map says, which knows the picture that is shown */
    QPoint coordinateAt(QPoint position) const {
        QPoint ret;
        const bool is_called = QMetaObject::invokeMethod(
            m_map, "coordinateAt", qReturnArg(ret), static_cast<int>(position.x()), static_cast<int>(position.y()));
        return is_called ? ret : QPoint();
    }

    long scale() const {
        long ret = 0;
        CoreThread::run([&] { ret = m_navit->get_trans()->scale(); }, true);
        return ret;
    }
    int yaw() const {
        int ret = 0;
        CoreThread::run([&] { ret = m_navit->get_trans()->yaw(); }, true);
        return ret;
    }

    static bool isClose(QPoint a, QPoint b) { return (a - b).manhattanLength() <= 4; }

    static struct pcoord place(double lat, double lng) {
        const std::optional<Point2i> c = from_geo(projection_mg, {lat, lng});
        return {projection_mg, c->x, c->y};
    }

   private slots:
    void initTestCase() {
        /* events that come before the next picture would be merged, which depends on how busy the computer is */
        qputenv("QML_NO_TOUCH_COMPRESSION", "1");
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

        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());

        QString error;
        QVERIFY2(ConfigLoader::loadNavit("navit.json", m_config, &error), qPrintable(error));
        m_navit = std::make_unique<Navit>(m_config);

        m_engine = std::make_unique<QQmlApplicationEngine>();
        for (const QString &path : NavitPaths::qmlImportPaths()) m_engine->addImportPath(path);
        m_engine->loadData(window_qml);
        m_window = qobject_cast<QQuickWindow *>(m_engine->rootObjects().value(0));
        QVERIFY(m_window);
        m_map = m_window->findChild<QQuickItem *>("map");
        QVERIFY(m_map);
        auto *instance = m_map->property("navit").value<NavitController *>();
        QVERIFY(instance);
        m_graphics = static_cast<GraphicsQt *>(&instance->getGraphics());
    }

    void iconsRender_data() {
        QTest::addColumn<QString>("name");
        for (const char *name : {"nav_destination_bk", "gui_vehicle", "dimension_2D", "dimension_3D"})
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
        /* it is 0 until the map view hears of the first picture, which can be ready long before */
        QTRY_VERIFY(m_map->property("zoomLevel").toInt() > 0);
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
        auto *navit = m_map->property("navit").value<NavitController *>();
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

    /** What all rows with places show */
    void placesHaveNamesAndDistances() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        BookmarksStore &store = navit->getNavit().getBookmarks();
        const auto clear = [&] {
            while (!store.favourites().isEmpty()) store.removeFavourite(0);
        };
        clear();
        const auto finished = qScopeGuard([&] {
            navit->getNavit().get_navigation()->setImperial(false);
            clear();
        });
        const std::tuple<const char *, const char *, const char *> places[] = {
            {"Zoo", "Zoo", ""},
            {"Work, Ringallee 7, 80331 Alphastadt", "Work", "Ringallee 7, 80331 Alphastadt"},
            {"Castle Street 12,Caerphilly", "Castle Street 12", "Caerphilly"},
            {"51.88350, -3.43640", "51.88350, -3.43640", ""},
            {"12, High Street, Cardiff", "12, High Street", "Cardiff"},
            {"\u6771\u4eac, \u65e5\u672c", "\u6771\u4eac", "\u65e5\u672c"},
            {"Home,", "Home", ""},
        };
        NavitFavouritesModel model;
        for (const auto &[label, name, detail] : places) store.addFavourite({label, {51.5, 0.05}});
        model.setNavit(navit);
        QCOMPARE(model.rowCount(), int(std::size(places)));
        const auto get = [](const QAbstractItemModel &m, int row, const char *role) {
            return m.data(m.index(row, 0), m.roleNames().key(role)).toString();
        };
        for (int i = 0; i < model.rowCount(); i++) {
            QCOMPARE(get(model, i, "name"), std::get<1>(places[i]));
            QCOMPARE(get(model, i, "detail"), std::get<2>(places[i]));
        }

        /* there is no vehicle, see updatesTheDistances() in testDriving.cpp */
        QCOMPARE(get(model, 0, "distance"), "");

        NavitPOIModel pois;
        pois.setNavit(navit);
        QTRY_VERIFY(navit->mapCenter());
        pois.search("poi_bank", "", 2000);
        QTRY_COMPARE(pois.rowCount(), 1);
        navit->getNavit().get_navigation()->setImperial(true);
        const int meters = pois.data(pois.index(0, 0), NavitPOIModel::MetersRole).toInt();
        QCOMPARE(get(pois, 0, "distance"), Navigation::formatDistance(meters, true));
        navit->getNavit().get_navigation()->setImperial(false);
        QCOMPARE(get(pois, 0, "distance"), Navigation::formatDistance(meters, false));
        QVERIFY(get(pois, 0, "distance") != Navigation::formatDistance(meters, true));
    }

    void findsAddressStepByStep() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitSearchModel model;
        model.setNavit(navit);
        QSignalSpy place(&model, SIGNAL(placeRequested(QPoint, QString)));
        QVERIFY(place.isValid());
        model.setSearchType(NavitSearchModel::SearchCountry);
        QCOMPARE(model.getSearchType(), NavitSearchModel::SearchCountry);
        for (const char *text : {"G", "Ge", "Germ"}) model.setSearchQuery(text);
        QTRY_COMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), NavitSearchModel::NameRole).toString(), "Germany");
        QCOMPARE(model.data(model.index(0, 0), NavitSearchModel::MetersRole).toInt(), -1);
        QCOMPARE(model.data(model.index(0, 0), NavitSearchModel::DistanceRole).toString(), "");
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
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitPOIModel model;
        model.setNavit(navit);
        const auto names = [&] {
            QStringList ret;
            for (int i = 0; i < model.rowCount(); i++)
                ret << model.data(model.index(i, 0), NavitPOIModel::NameRole).toString();
            return ret;
        };
        model.search("poi_cafe", "", 2000);
        QTRY_COMPARE(names(), (QStringList{"Near Cafe", "Far Cafe"}));
        model.search("", "", 2000);
        QTRY_COMPARE(names(), (QStringList{"Near Cafe", "Bank", "Far Cafe"}));

        /* no results of an earlier search */
        for (int i = 0; i < 50; i++) {
            model.search("", "", 2000);
            if (i % 2) QTest::qWait(1);
            model.search("poi_bank", "", 2000);
        }
        QTRY_COMPARE(names(), QStringList{"Bank"});
        QTest::qWait(20);
        QCOMPARE(names(), QStringList{"Bank"});
        model.search("poi_cafe", "", 2000);
        model.reset();
        QTest::qWait(20);
        QCOMPARE(names(), QStringList());
        model.search("", "", 2000); /* destroyed while searching */
    }

    /** The tester checks all signals of the models, also the ones of the changes below */
    void modelsAreConsistent() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        SearchController search;
        NavitLayoutsModel layouts;
        NavitLayersModel layers;
        NavitMapsModel maps;
        NavitVehicleProfilesModel profiles;
        NavitVehiclesModel vehicles;
        const auto mode = QAbstractItemModelTester::FailureReportingMode::QtTest;
        std::vector<std::unique_ptr<QAbstractItemModelTester>> testers;
        for (QAbstractItemModel *model : std::initializer_list<QAbstractItemModel *>{
                 search.addresses(), search.pois(), search.recents(), search.favourites(), &layouts, &layers, &maps,
                 &profiles, &vehicles}) {
            testers.push_back(std::make_unique<QAbstractItemModelTester>(model, mode));
            QCOMPARE(model->rowCount(), 0);
            QCOMPARE(model->columnCount(), 1);
            QVERIFY(!model->roleNames().isEmpty());
        }
        search.setNavit(navit);
        for (NavitOptionsModel *model :
             std::initializer_list<NavitOptionsModel *>{&layouts, &layers, &maps, &profiles, &vehicles}) {
            model->setNavit(navit);
            QVERIFY(model->rowCount() > 0);
            model->select(-1);
            model->select(model->rowCount());
        }
        search.pois()->search("", "", 2000);
        QTRY_COMPARE(search.pois()->rowCount(), 3);
        search.addresses()->setSearchType(NavitSearchModel::SearchCountry);
        search.addresses()->setSearchQuery("Fr");
        QTRY_VERIFY(search.addresses()->rowCount() > 0);
        search.reset();
        QCOMPARE(search.addresses()->rowCount(), 0);
        QCOMPARE(search.pois()->rowCount(), 0);
        BookmarksStore &store = navit->getNavit().getBookmarks();
        const int count = search.favourites()->rowCount();
        store.addFavourite({"Tested", {48.2, 11.6}});
        QTRY_COMPARE(search.favourites()->rowCount(), count + 1);
        search.favourites()->remove(count);
        QTRY_COMPARE(search.favourites()->rowCount(), count);
        search.setNavit(nullptr);
        layers.setNavit(nullptr);
        QCOMPARE(layers.rowCount(), 0);
        QCOMPARE(search.favourites()->rowCount(), 0);
    }

    void switchesLayersAndMaps() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitLayersModel layers;
        layers.setNavit(navit);
        QVERIFY(!layers.isExclusive());
        const QStringList before = activeOptions(layers);
        QVERIFY(before.contains("streets"));
        QTRY_VERIFY(hasContent(m_graphics->frame().map));
        const QImage map = m_graphics->frame().map.copy();
        QSignalSpy reset(&layers, &QAbstractItemModel::modelReset);
        QSignalSpy changed(&layers, &QAbstractItemModel::dataChanged);
        selectOption(layers, "streets");
        QTRY_VERIFY(!activeOptions(layers).contains("streets"));
        QCOMPARE(changed.size(), 1);
        QTRY_VERIFY(m_graphics->frame().map != map);
        selectOption(layers, "streets");
        QTRY_COMPARE(activeOptions(layers), before);
        QTRY_VERIFY(m_graphics->frame().map == map);
        QCOMPARE(reset.size(), 0); /* the list stays where it is */

        NavitMapsModel maps;
        maps.setNavit(navit);
        QCOMPARE(maps.rowCount(), 1);
        QCOMPARE(activeOptions(maps), QStringList{"textfile:map.txt"});
        maps.select(0);
        QTRY_COMPARE(activeOptions(maps), QStringList());
        QTRY_VERIFY(!hasContent(m_graphics->frame().map));
        maps.select(0);
        QTRY_COMPARE(activeOptions(maps).size(), 1);
        QTRY_VERIFY(m_graphics->frame().map == map);
    }

    void movesMapWithMouse() {
        m_map->setProperty("followVehicle", true);
        QTRY_COMPARE(m_map->property("followVehicle").toBool(), true);
        const Point2i place = toMap({200, 150});
        QSignalSpy clicked(m_map, SIGNAL(leftButtonClicked(QPointF)));
        QSignalSpy menu(m_map, SIGNAL(rightButtonClicked(QPointF)));
        QVERIFY(clicked.isValid() && menu.isValid());

        QTest::mousePress(m_window, Qt::LeftButton, {}, {200, 150});
        for (int i = 1; i <= 6; i++) QTest::mouseMove(m_window, {200 + i * 10, 150 - i * 5});
        QVERIFY(isClose(toScreen(place), {200, 150})); /* it isn't drawn again until the button is released */
        QTest::mouseRelease(m_window, Qt::LeftButton, {}, {260, 120});
        QTRY_VERIFY(isClose(toScreen(place), {260, 120}));
        QTRY_COMPARE(m_map->property("followVehicle").toBool(), false);
        QCOMPARE(clicked.size(), 0);

        QTest::mouseClick(m_window, Qt::LeftButton, {}, {100, 100});
        QTRY_COMPARE(clicked.size(), 1);
        QTest::mouseClick(m_window, Qt::RightButton, {}, {100, 100});
        QCOMPARE(menu.size(), 1);
        QVERIFY(isClose(toScreen(place), {260, 120}));

        /* the place below the pointer stays there */
        const long before = scale();
        const auto wheel = [&](int delta) {
            QWheelEvent event(
                {260, 120}, m_window->mapToGlobal(QPointF(260, 120)), {}, {0, delta}, Qt::NoButton, {},
                Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(m_window, &event);
        };
        wheel(60);
        wheel(60);
        QTRY_COMPARE(scale(), before / 2);
        QVERIFY(isClose(toScreen(place), {260, 120}));
        wheel(-120);
        QTRY_COMPARE(scale(), before);
    }

    /** Move two fingers around the place at 200, 150 */
    void pinch(double from, double to, double degrees) const {
        const std::unique_ptr<QPointingDevice> screen(QTest::createTouchDevice());
        const auto finger = [&](int i, double part) {
            const double distance = from + (to - from) * part, angle = qDegreesToRadians(degrees * part);
            const QPointF offset(distance * std::cos(angle), distance * std::sin(angle));
            return (QPointF(200, 150) + (i ? offset : -offset)).toPoint();
        };
        QTest::touchEvent(m_window, screen.get()).press(0, finger(0, 0)).press(1, finger(1, 0));
        for (int i = 1; i <= 20; i++)
            QTest::touchEvent(m_window, screen.get()).move(0, finger(0, i / 20.0)).move(1, finger(1, i / 20.0));
        QTest::touchEvent(m_window, screen.get()).release(0, finger(0, 1)).release(1, finger(1, 1));
    }

    void zoomsAndRotatesWithTwoFingers() {
        const long before = scale();
        const int direction = yaw();
        const Point2i place = toMap({200, 150});
        pinch(50, 100, 3); /* too little to rotate it */
        QTRY_VERIFY(scale() < before * 0.65);
        QVERIFY(scale() > before * 0.45);
        QCOMPARE(yaw(), direction);
        QVERIFY(isClose(toScreen(place), {200, 150}));

        SignalCounter orientation(&m_navit->getSignals(), &NavitSignals::orientationChanged);
        pinch(100, 100, 90);
        QTRY_VERIFY(orientation.count() > 0);
        /* the gesture is recognized a bit later than it starts */
        const int turned = (direction - yaw() + 360) % 360;
        QVERIFY2(turned > 60 && turned <= 91, qPrintable(QString::number(turned)));
        QVERIFY(isClose(toScreen(place), {200, 150}));

        m_navit->transformView({200, 150}, {200, 150}, 0, 0); /* ignored */
        m_navit->transformView({200, 150}, {200, 150}, double(scale()) / before, -turned);
        QTRY_COMPARE(yaw(), direction);
        QCOMPARE(scale(), before);
        m_map->setProperty("orientation", 0);
        QTRY_COMPARE(m_map->property("orientation").toInt(), 0);
    }

    /** Zooming only pauses the automatic zoom, and everything is like before afterwards */
    void returnsToTheVehicle() {
        const auto is = [&](const char *property) { return m_map->property(property).toBool(); };
        const auto go_back = [&] {
            QVERIFY(QMetaObject::invokeMethod(m_map, "returnToVehicle"));
            QVERIFY(!is("away") && is("followVehicle"));
            CoreThread::run([] {}, true);
            QVERIFY(m_navit->isFollowingVehicle());
        };
        m_map->setProperty("followVehicle", true);
        m_map->setProperty("autoZoom", true);
        QTRY_VERIFY(m_navit->isAutozoomActive() && !is("away"));
        const long before = scale();
        pinch(50, 100, 3);
        QVERIFY(is("followVehicle") && is("autoZoom") && is("away"));
        QCOMPARE_LT(scale(), before);
        QVERIFY(!m_navit->isAutozoomActive() && m_navit->isFollowingVehicle());
        QTest::qWait(0); /* what the core tells is about the pause, and not about the choice */
        QVERIFY(is("autoZoom"));
        go_back();
        QVERIFY(m_navit->isAutozoomActive());
        QTest::qWait(0);
        QVERIFY(is("autoZoom") && !is("away"));

        /* the same for a zoom of a map that was moved */
        QVERIFY(QMetaObject::invokeMethod(m_map, "centerOnPosition"));
        const long usual = scale();
        for (const bool moves_first : {true, false}) {
            if (moves_first) m_map->setProperty("followVehicle", false);
            QVERIFY(QMetaObject::invokeMethod(m_map, "zoomOut", Q_ARG(int, 2)));
            m_map->setProperty("followVehicle", false);
            QVERIFY(QMetaObject::invokeMethod(m_map, "zoomOut", Q_ARG(int, 4)));
            QCOMPARE(scale(), usual * 8);
            go_back();
            QCOMPARE(scale(), usual);
            QVERIFY(m_navit->isAutozoomActive());
        }

        /* the route is shown from above, but only until then */
        m_map->setProperty("pitch", 30);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomToRoute"));
        QVERIFY(!is("followVehicle"));
        QCOMPARE(m_map->property("pitch").toInt(), 0);
        go_back();
        QCOMPARE(m_map->property("pitch").toInt(), 30);
        m_map->setProperty("pitch", 0);

        /* the core can be busy, and the direction that it has told last is an old one then */
        for (const int orientation : {-1, 0}) {
            QSemaphore busy;
            CoreThread::post([&] { busy.acquire(); });
            m_map->setProperty("orientation", orientation);
            QVERIFY(QMetaObject::invokeMethod(m_map, "turnByHand", Q_ARG(int, 70), Q_ARG(int, 0)));
            QVERIFY(QMetaObject::invokeMethod(m_map, "returnToVehicle"));
            busy.release();
            CoreThread::run([] {}, true);
            QCOMPARE(m_navit->getOrientation(), orientation);
            QTest::qWait(0);
            QCOMPARE(m_map->property("orientation").toInt(), orientation);
        }

        /* M, with a zoom of the user */
        m_map->setProperty("autoZoom", false);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomOut", Q_ARG(int, 2)));
        QVERIFY(!is("away"));
        const long own = scale();
        QTRY_VERIFY(m_map->property("orientation").toInt() == 0);
        pinch(100, 100, 90);
        QVERIFY(!is("followVehicle") && is("away"));
        QTRY_VERIFY(m_map->property("orientation").toInt() != 0);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomOut", Q_ARG(int, 4)));
        QCOMPARE_GT(scale(), own * 3);
        go_back();
        QTRY_COMPARE(m_map->property("orientation").toInt(), 0);
        QCOMPARE(scale(), own);
        QVERIFY(!m_navit->isAutozoomActive());

        /* a button is for all of the time, a gesture isn't */
        m_map->setProperty("followVehicle", false);
        m_map->setProperty("pitch", 20);
        QVERIFY(QMetaObject::invokeMethod(m_map, "turnByHand", Q_ARG(int, 70), Q_ARG(int, 50)));
        QTRY_COMPARE(m_navit->getOrientation(), 70);
        QCOMPARE(m_map->property("pitch").toInt(), 50);
        go_back();
        QCOMPARE(m_map->property("pitch").toInt(), 20);
        QCOMPARE(m_navit->getOrientation(), 0);
        m_map->setProperty("pitch", 0);
        m_navit->transformView({200, 150}, {200, 150}, double(own) / before, 0);
        CoreThread::run([] {}, true);
    }

    /** The core thread is ahead of the picture while the map moves, but the user touches what is shown */
    void touchedPlaceIsTheOneOfThePicture() {
        m_map->setProperty("followVehicle", false);
        const struct pcoord here = place(51.5, 0), away = place(51.5, 1);
        const QPoint middle(200, 150), touched(120, 80), shown(here.x, here.y);
        m_navit->set_center(const_cast<struct pcoord *>(&here), 1);
        QTRY_COMPARE(coordinateAt(middle), shown);
        const QPoint expected = coordinateAt(touched);
        QVERIFY(expected != shown);

        auto *controller = m_map->property("navit").value<NavitController *>();
        NavitPOIModel pois;
        pois.setNavit(controller);
        NavitSearchModel towns;
        towns.setNavit(controller);
        {
            QSemaphore moved, busy;
            const auto go_on = qScopeGuard([&] { busy.release(); });
            CoreThread::post([&] {
                struct pcoord center = away;
                m_navit->set_center(&center, 1);
                moved.release();
                busy.acquire(); /* before it can draw */
            });
            moved.acquire();
            QTest::qWait(0);
            QCOMPARE(coordinateAt(touched), expected);
            QVariant position;
            QVERIFY(QMetaObject::invokeMethod(m_map, "positionOf", qReturnArg(position), expected));
            QVERIFY(isClose(position.toPoint(), touched));

            /* what is searched is close to the place that is shown, too */
            QCOMPARE(controller->mapCenter(), (MapCoord{{here.x, here.y}, projection_mg}));
            pois.search("poi_cafe", "", 2000);
            QTRY_COMPARE(pois.rowCount(), 2);
            QCOMPARE(pois.data(pois.index(0, 0), NavitPOIModel::NameRole).toString(), "Near Cafe");

            /* the picture follows the finger, also after that until there is a new one */
            const QPointF from(200, 150), to(260, 110);
            for (const char *gesture : {"previewGesture", "applyGesture"}) {
                QVERIFY(QMetaObject::invokeMethod(m_map, gesture, from, to, 2.0, 0.0));
                QVERIFY(isClose(coordinateAt(to.toPoint()), shown));
                const QPoint beside = coordinateAt(to.toPoint() + 2 * (touched - middle));
                QVERIFY(isClose(beside, expected));
                const QPoint center = coordinateAt(middle);
                QVERIFY(!isClose(center, shown));
                QCOMPARE(controller->mapCenter(), (MapCoord{{center.x(), center.y()}, projection_mg}));
            }

            /* the other one is in the middle now, but the core hasn't drawn that yet */
            const struct pcoord other = place(51.5, 0.005);
            QVERIFY(QMetaObject::invokeMethod(m_map, "previewGesture", from, from, 1.0, 0.0));
            QVERIFY(QMetaObject::invokeMethod(m_map, "positionOf", qReturnArg(position), QPoint(other.x, other.y)));
            const QPointF start = position.toPointF();
            for (const char *gesture : {"previewGesture", "applyGesture"})
                QVERIFY(QMetaObject::invokeMethod(m_map, gesture, start, from, 1.0, 0.0));
            pois.search("poi_cafe", "", 2000);
            QTRY_COMPARE(pois.rowCount(), 2);
            QCOMPARE(pois.data(pois.index(0, 0), NavitPOIModel::NameRole).toString(), "Far Cafe");
        }
        QTRY_VERIFY(std::abs(coordinateAt(middle).x() - away.x) < std::abs(away.x - here.x) / 10);
        m_navit->transformView({200, 150}, {200, 150}, 0.5, 0);
        m_navit->set_center(const_cast<struct pcoord *>(&here), 1);
        QTRY_COMPARE(coordinateAt(middle), shown);
    }

    /** The CPU renderer has the same pins as the item of the GPU renderer in testPlacePins.cpp, with the names beside
     */
    void placesHavePins() {
        m_map->setProperty("followVehicle", false);
        const struct pcoord cafe = place(51.5, 0.005);
        const QPoint middle(200, 150);
        const double factor = scale() / 4.;
        m_navit->transformView({200, 150}, {200, 150}, factor, 0);
        m_navit->set_center(const_cast<struct pcoord *>(&cafe), 1);
        QTRY_COMPARE(coordinateAt(middle), QPoint(cafe.x, cafe.y));
        const PlaceIcons &icons = PlaceIcons::instance();
        const PlacePin pin = icons.pin(type_poi_cafe, icons.colors(*m_navit->getCurrentLayout())).value_or(PlacePin());
        QVERIFY(!pin.picture.isEmpty());
        const QImage expected = pin.image(24);
        const auto different = [&] {
            const QImage map = m_graphics->frame().map;
            int ret = 0;
            for (int y = 0; y < 24; y++) {
                for (int x = 0; x < 24; x++) {
                    if (qAlpha(expected.pixel(x, y)) < 255) continue;
                    ret += map.pixel(middle + QPoint(x - 12, y - 12)) != expected.pixel(x, y);
                }
            }
            return ret;
        };
        QTRY_COMPARE(different(), 0);
        m_navit->transformView({200, 150}, {200, 150}, 1 / factor, 0);
    }

    /** A place in a list looks like on the map, see placeicons.h */
    void listsShowThePinsOfTheMap() {
        m_map->setProperty("followVehicle", false);
        const struct pcoord here = place(51.5, 1), before = place(51.5, 0);
        m_navit->set_center(const_cast<struct pcoord *>(&here), 1);
        QTRY_COMPARE(coordinateAt({200, 150}), QPoint(here.x, here.y));
        NavitPOIModel pois;
        pois.setNavit(m_map->property("navit").value<NavitController *>());
        pois.search("", "", 2000);
        QTRY_COMPARE(pois.rowCount(), 2);
        QCOMPARE(pois.data(pois.index(1), NavitPOIModel::NameRole).toString(), "Old Church");

        QSignalSpy warnings(m_engine.get(), &QQmlEngine::warnings);
        QQmlComponent component(m_engine.get());
        component.setData(
            "import QtQuick\nimport NavitGUI\nWindow { property alias results: list.results; width: 400; height: 300; "
            "visible: true; SearchDrawerSearchResults { id: list; anchors.fill: parent } }",
            QUrl("qrc:/NavitGUI/TestPins.qml"));
        const std::unique_ptr<QObject> object(component.create());
        auto *window = qobject_cast<QQuickWindow *>(object.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        QVERIFY(window->setProperty("results", QVariant::fromValue<QObject *>(&pois)));
        QQuickItem *icon = nullptr;
        QTRY_VERIFY([&] {
            for (QQuickItem *item : GuiFixture::findItems(window->contentItem(), "Icon")) {
                if (item->isVisible() && item->property("source") == pois.data(pois.index(1), NavitPOIModel::IconRole))
                    icon = item;
            }
            return icon != nullptr;
        }());
        const PlaceIcons &icons = PlaceIcons::instance();
        const PlacePin pin =
            icons.pin(type_poi_church, icons.colors(*m_navit->getCurrentLayout())).value_or(PlacePin());
        QCOMPARE(icon->property("source").toUrl(), QUrl(pin.url()));
        /** How much of it has a colour, the edges are between two of them */
        const auto part = [&](const QColor &color) {
            const QImage image = window->grabWindow();
            const double ratio = image.width() / double(window->width());
            const QRectF area = GuiFixture::rect(icon);
            const QRect pixels = QRectF(area.topLeft() * ratio, area.size() * ratio).toRect() & image.rect();
            int ret = 0;
            for (int y = pixels.top(); y <= pixels.bottom(); y++) {
                for (int x = pixels.left(); x <= pixels.right(); x++) ret += image.pixelColor(x, y) == color;
            }
            return ret / std::max(double(pixels.width()) * pixels.height(), 1.);
        };
        QTRY_VERIFY2(part(pin.color) > 0.3, qPrintable(QString::number(part(pin.color))));
        QVERIFY2(part(pin.foreground) > 0.02, qPrintable(QString::number(part(pin.foreground))));
        QCOMPARE(warnings.size(), 0);
        m_navit->set_center(const_cast<struct pcoord *>(&before), 1);
        QTRY_COMPARE(coordinateAt({200, 150}), QPoint(before.x, before.y));
    }

    void insetsAreConfigurable() {
        WindowInsets insets;
        QCOMPARE(insets.left(), 0);
        m_config.screen_insets = {5, 6, 7, 8};
        insets.setWindow(m_window);
        QCOMPARE(insets.left(), 5);
        QCOMPARE(insets.top(), 6);
        QCOMPARE(insets.right(), 7);
        QCOMPARE(insets.bottom(), 8);
        m_config.screen_insets = {5};
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("screen_insets"));
        QCOMPARE(insets.left(), 0);
        m_config.screen_insets = {};
    }

    void overlayIsShownWhenFinished() {
        const auto on_core_thread = [](std::function<void()> task) { CoreThread::run(std::move(task), true); };
        std::unique_ptr<GraphicsQt> overlay;
        GraphicsContextQt gc;
        gc.set_foreground(Qt::red);

        on_core_thread([&] {
            overlay = std::make_unique<GraphicsQt>(point{10, 20}, 8, 4, 0, *m_graphics);
            overlay->draw_mode(DrawMode::Begin);
            point origin{0, 0};
            overlay->draw_rectangle(&gc, &origin, 8, 4);
        });
        QCOMPARE(m_graphics->frame().overlays.size(), 1);
        QVERIFY(m_graphics->frame().overlays[0].image.isNull());

        on_core_thread([&] {
            point position{30, 40};
            overlay->draw_drag(&position);
            overlay->draw_mode(DrawMode::End);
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
        component.setData("import NavitGUI\nNavitMap { width: 50; height: 50 }", QUrl());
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
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitVehicleProfilesModel model;
        model.setNavit(navit);
        const auto active = [&] { return activeOptions(model); };
        QCOMPARE(model.rowCount(), int(m_navit->getVehicleProfiles().size()));
        QCOMPARE(active(), QStringList{"car"});

        const auto route_time = [&] {
            const std::shared_ptr<const RouteResult> res = m_navit->get_route()->result();
            return res->segments.empty() ? -1L : long(res->totalTime);
        };
        struct pcoord start = place(51.4960, 0), end = place(51.5040, 0);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        QTRY_VERIFY(route_time() > 0);
        const long car_time = route_time(); /* 40 km/h */

        SignalCounter changed(&m_navit->getSignals(), &NavitSignals::vehicleProfileChanged);
        selectOption(model, "pedestrian"); /* 5 km/h */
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

    /** The switches change the current route, and are kept for the next start */
    void changesRouteOptions() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitRouteOptionsModel model;
        model.setNavit(navit);
        QVERIFY(!model.isExclusive());
        QCOMPARE(model.rowCount(), int(all_road_kinds.size()));
        for (int i = 0; i < model.rowCount(); i++)
            QVERIFY(!model.data(model.index(i), NavitOptionsModel::NameRole).toString().isEmpty());
        QCOMPARE(activeOptions(model), QStringList());
        QVERIFY(!m_navit->getBookmarks().routeOptions());

        struct pcoord start = place(51.4960, 0), end = place(51.5040, 0);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        const auto options = [&] { return m_navit->get_route()->result()->options.avoid; };
        QTRY_VERIFY(!m_navit->get_route()->result()->segments.empty());
        QCOMPARE(options(), RoadKinds());

        /* both, even if the first one isn't done yet */
        selectOption(model, "Avoid tolls");
        selectOption(model, "Avoid ferries");
        QTRY_COMPARE(activeOptions(model), QStringList({"Avoid tolls", "Avoid ferries"}));
        QTRY_COMPARE(options(), RoadKind::Toll | RoadKind::Ferry);
        QCOMPARE(m_navit->getRouteOptions().avoid, RoadKind::Toll | RoadKind::Ferry);
        QTRY_COMPARE(m_navit->getBookmarks().routeOptions(), m_navit->getRouteOptions());

        selectOption(model, "Avoid tolls");
        QTRY_COMPARE(activeOptions(model), QStringList("Avoid ferries"));
        selectOption(model, "Avoid ferries");
        QTRY_COMPARE(options(), RoadKinds());
        QTRY_COMPARE(m_navit->getBookmarks().routeOptions(), RouteOptions());
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_navit->get_route()->result()->segments.empty());
    }

    /** Nothing is offered that none of the maps knows, but it is still an option when there is another map */
    void hidesSeasonalRoadsOnPackages() {
        if (!PluginRegistry::instance().add("routing_valhalla")) QSKIP("This build has no routes on packages");
        QVERIFY(PluginRegistry::instance().add("map_pmtiles"));
        const QTemporaryDir dir;
        QVERIFY(PackageFolder().write(dir.filePath("package")));
        const Map package = Map::open({.type = "package", .path = dir.filePath("package")});
        QVERIFY(package && package.routing());

        NavitRouteOptionsModel model;
        QAbstractItemModelTester tester(&model);
        model.setNavit(m_map->property("navit").value<NavitController *>());
        selectOption(model, "Avoid seasonal roads");
        QTRY_COMPARE(activeOptions(model), QStringList("Avoid seasonal roads"));
        const MapCollection maps = m_navit->getMaps();
        m_navit->setMaps(MapCollection({package}));
        QTRY_COMPARE(model.rowCount(), int(all_road_kinds.size()) - 1);
        QCOMPARE(model.activeCount(), 0);
        selectOption(model, "Avoid unpaved roads");
        QTRY_COMPARE(activeOptions(model), QStringList("Avoid unpaved roads"));
        QCOMPARE(m_navit->getRouteOptions().avoid, RoadKind::Unpaved | RoadKind::Seasonal);

        /* one of the maps is enough */
        std::vector<Map> both(maps.all().begin(), maps.all().end());
        both.push_back(package);
        m_navit->setMaps(MapCollection(both));
        QTRY_COMPARE(activeOptions(model), QStringList({"Avoid unpaved roads", "Avoid seasonal roads"}));
        selectOption(model, "Avoid unpaved roads");
        selectOption(model, "Avoid seasonal roads");
        QTRY_COMPARE(m_navit->getRouteOptions(), RouteOptions());
        m_navit->setMaps(maps);
        QTRY_COMPARE(m_navit->getMaps().all().size(), maps.all().size());
        QCOMPARE(model.rowCount(), int(all_road_kinds.size()));
    }

    /** The first route is the best one, and the other ones can be chosen */
    void showsAlternatives() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        NavitAlternativesModel model;
        QAbstractItemModelTester tester(&model);
        model.setNavit(navit);
        QSignalSpy counts(&model, SIGNAL(countChanged())), rows(&model, SIGNAL(currentRowChanged()));
        QCOMPARE(model.count(), 0);
        QCOMPARE(model.currentRow(), -1);

        struct pcoord start = place(51.5, 1.991), end = place(51.5, 2.109);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(model.count(), 3);
        QVERIFY(counts.size() >= 1);
        QCOMPARE(model.currentRow(), 0);
        const auto get = [&](int row, int role) { return model.data(model.index(row), role); };
        using Model = NavitAlternativesModel;
        QCOMPARE(get(0, Model::DistanceRole).toString(), "8.2 km");
        QCOMPARE(get(0, Model::TimeDifferenceRole).toString(), QString());
        QCOMPARE(get(0, Model::DistanceDifferenceRole).toString(), QString());
        QCOMPARE(get(0, Model::NoticesRole).toStringList(), QStringList());
        QVERIFY(get(0, Model::CurrentRole).toBool());
        for (int row = 1; row < 3; row++) {
            QVERIFY(!get(row, Model::CurrentRole).toBool());
            const int seconds = get(row, Model::SecondsDifferenceRole).toInt();
            QCOMPARE(seconds, get(row, Model::SecondsRole).toInt() - get(0, Model::SecondsRole).toInt());
            QVERIFY(seconds > 0);
            const int minutes = get(row, Model::SecondsRole).toInt() / 60 - get(0, Model::SecondsRole).toInt() / 60;
            QCOMPARE(
                get(row, Model::TimeDifferenceRole).toString(),
                minutes ? "+" + NavigationState::formatDuration(minutes * 60) : "same time");
            QVERIFY(get(row, Model::MetersDifferenceRole).toInt() > 0);
            QVERIFY(get(row, Model::DistanceDifferenceRole).toString().startsWith("+"));
        }

        QCOMPARE(get(1, Model::NoticesRole).toStringList(), QStringList("Includes a toll road (7.1 km)"));
        QVERIFY(!get(1, Model::UnwantedRole).toBool());

        /* each label is on its own street, and a tap finds the one that is close */
        const auto place_at = [&](double lat, double lng) {
            const struct pcoord c = place(lat, lng);
            return QPoint(c.x, c.y);
        };
        for (int row = 0; row < 3; row++) {
            const QVariantList places = get(row, Model::PlacesRole).toList();
            QVERIFY(places.size() > 3);
            for (const QVariant &label : places) {
                QCOMPARE(model.rowAt(label.toPoint(), 50), row);
                QCOMPARE(std::ranges::count(places, label), 1);
            }
            QCOMPARE(model.rowAt(places[0].toPoint() + QPoint(0, 40), 50), row);
        }
        QCOMPARE(model.rowAt(place_at(51.5080, 2.05), 50), 1);
        QCOMPARE(model.rowAt(place_at(51.4860, 2.05), 50), 2);
        QCOMPARE(model.rowAt(place_at(51.4830, 2.05), 50), -1);
        /* the start is the same for all of them */
        QCOMPARE(model.rowAt(place_at(51.5, 1.993), 50), 0);

        const std::shared_ptr<const RouteResult> first = m_navit->get_route()->result();
        rows.clear();
        model.select(2);
        QTRY_COMPARE(model.currentRow(), 2);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(model.rowAt(place_at(51.5, 1.993), 50), 2);
        QCOMPARE(model.count(), 3);
        QVERIFY(m_navit->get_route()->result() != first);
        NavigationState state;
        state.setNavit(navit);
        QTRY_COMPARE(state.distance(), get(2, Model::DistanceRole).toString());

        /* the vehicle has taken the last one */
        for (const double part : {0.2, 0.4, 0.6, 0.8}) {
            struct pcoord p = place(51.5 - 0.014 * part, 2.0 + 0.05 * part);
            m_navit->set_position(&p);
        }
        QTRY_COMPARE(model.count(), 1);
        QCOMPARE(model.currentRow(), 0);
        QTRY_VERIFY(get(0, Model::MetersRole).toInt() < 6500);
        QCOMPARE(m_navit->get_route()->routes().size(), std::size_t(1));

        /* the notice for the toll road disappears when it was passed */
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_COMPARE(model.count(), 3);
        model.select(1);
        QTRY_COMPARE(model.currentRow(), 1);
        struct pcoord inside = place(51.5040, 2.025), behind = place(51.5, 2.105);
        m_navit->set_position(&inside);
        QTRY_COMPARE(model.count(), 1);
        QCOMPARE(get(0, Model::NoticesRole).toStringList(), QStringList("Includes a toll road (7.1 km)"));
        m_navit->set_position(&behind);
        QTRY_COMPARE(get(0, Model::NoticesRole).toStringList(), QStringList());

        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_COMPARE(model.count(), 0);
        QCOMPARE(model.currentRow(), -1);
        model.setNavit(nullptr);
    }

    /** The difference has to be the one between the two times that the driver sees */
    void differencesFitTheTimes() {
        struct Model : NavitAlternativesModel {
            using NavitAlternativesModel::show;
        } model;
        const auto route = [](quint64 number, int seconds) {
            return RouteChoice{.number = number, .seconds = seconds, .current = number == 1};
        };
        const auto get = [&](int row, int role) { return model.data(model.index(row), role).toString(); };
        const auto minutes = [](int m, int s) { return m * 60 + s; };
        model.show({route(1, minutes(45, 50)), route(2, minutes(56, 10)), route(3, minutes(45, 59))}, false);
        QCOMPARE(get(0, Model::TimeRole), "45 min");
        QCOMPARE(get(1, Model::TimeRole), "56 min");
        QCOMPARE(get(1, Model::TimeDifferenceRole), "+11 min"); /* and not 10, which is what 10:20 would give */
        QCOMPARE(get(2, Model::TimeRole), "45 min");
        QCOMPARE(get(2, Model::TimeDifferenceRole), "same time");
        /* over an hour, and one that is faster than the first one */
        model.show({route(1, minutes(191, 55)), route(4, minutes(255, 5)), route(5, minutes(189, 58))}, false);
        QCOMPARE(get(0, Model::TimeRole), "3 h 11 min");
        QCOMPARE(get(1, Model::TimeRole), "4 h 15 min");
        QCOMPARE(get(1, Model::TimeDifferenceRole), "+1 h 4 min");
        QCOMPARE(get(2, Model::TimeRole), "3 h 9 min");
        QCOMPARE(get(2, Model::TimeDifferenceRole), "-2 min");
    }

    /** A street that is only open for some is the first thing to know about a route */
    void tellsClosedStreets() {
        struct Model : NavitAlternativesModel {
            using NavitAlternativesModel::show;
        } model;
        RouteChoice usual{.number = 1, .seconds = 1200, .current = true}, closed{.number = 2, .seconds = 600};
        closed.closure = StreetClosure{.local_from = QTime(7, 0), .local_to = QTime(19, 0)};
        closed.roads.add(RoadKind::Toll, 1500);
        model.show({usual, closed}, false);
        const auto notices = [&](int row) { return model.data(model.index(row), Model::NoticesRole).toStringList(); };
        QCOMPARE(notices(0), QStringList());
        QCOMPARE(
            notices(1),
            QStringList({QStringLiteral("No through traffic 07:00\u201319:00"), "Includes a toll road (1.5 km)"}));
        QVERIFY(!model.data(model.index(0), Model::UnwantedRole).toBool());
        QVERIFY(model.data(model.index(1), Model::UnwantedRole).toBool());

        /* the driver had another one, but it doesn't fit to his new stop. He knows it when he has chosen again. */
        auto route = std::make_shared<RouteResult>();
        route->hasLeftChosenWay = true;
        usual.route = route;
        model.show({usual, closed}, false);
        QCOMPARE(notices(0), QStringList("Not the way that you had chosen"));
        QVERIFY(model.data(model.index(0), Model::UnwantedRole).toBool());
        usual.current = false;
        closed.current = true;
        model.show({usual, closed}, false);
        QCOMPARE(notices(0), QStringList());
    }

    /** What the driver is about to touch stays where it is when more routes arrive */
    void alternativesKeepTheirRows() {
        struct Model : NavitAlternativesModel {
            using NavitAlternativesModel::show;
            QStringList times() const {
                QStringList ret;
                for (int row = 0; row < count(); row++) ret << data(index(row), TimeRole).toString();
                return ret;
            }
        } model;
        QAbstractItemModelTester tester(&model);
        QSignalSpy resets(&model, SIGNAL(modelReset()));
        const auto route = [](quint64 number, int minutes, bool current = false) {
            return RouteChoice{.number = number, .seconds = minutes * 60, .current = current};
        };
        model.show({route(1, 10, true)}, false);
        model.show({route(1, 10, true), route(2, 14)}, false);
        resets.clear();
        /* it is better than the second one, but it has come later */
        model.show({route(1, 10, true), route(3, 12), route(2, 14)}, false);
        QCOMPARE(model.times(), (QStringList{"10 min", "14 min", "12 min"}));
        QCOMPARE(model.data(model.index(2), Model::TimeDifferenceRole).toString(), "+2 min");
        model.show({route(1, 9), route(3, 11, true), route(2, 13)}, false);
        QCOMPARE(model.times(), (QStringList{"9 min", "13 min", "11 min"}));
        QCOMPARE(model.currentRow(), 2);
        model.show({route(1, 8), route(3, 10, true)}, false);
        QCOMPARE(model.times(), (QStringList{"8 min", "10 min"}));
        QCOMPARE(model.currentRow(), 1);
        QCOMPARE(resets.size(), 0);
        /* calculated again */
        model.show({route(4, 20, true), route(5, 30)}, false);
        QCOMPARE(model.times(), (QStringList{"20 min", "30 min"}));
        QCOMPARE(resets.size(), 1);
        model.show({}, false);
        QCOMPARE(model.count(), 0);
    }

    /** Each time can be read and touched, also if the routes are close together. A tap never chooses another route. */
    void timesOfRoutesDontCoverEachOther() {
        FakeRoutes model;
        QQmlComponent component(m_engine.get());
        component.setData(
            R"(import QtQuick
               import NavitGUI
               RouteTimes {
                   width: 800; height: 480
                   area: Qt.rect(300, 0, 500, 480)
                   map: QtObject { signal viewChanged(); function positionOf(c) { return c.x < 0 ? undefined : c; } }
               })",
            QUrl("qrc:/test.qml"));
        const std::unique_ptr<QObject> object(component.create());
        auto *times = qobject_cast<QQuickItem *>(object.get());
        QVERIFY2(times, qPrintable(component.errorString()));
        times->setProperty("routes", QVariant::fromValue<NavitAlternativesModel *>(&model));
        const auto labels = [&] {
            CoreThread::run([] {}, true);
            QCoreApplication::processEvents();
            QHash<int, QRectF> ret;
            for (QQuickItem *item : times->childItems()) {
                if (item->property("placed").toBool())
                    ret[item->property("index").toInt()] = QRectF(item->position(), item->size());
            }
            return ret;
        };
        const auto row_at = [&](QPointF position) {
            QVariant ret;
            QMetaObject::invokeMethod(times, "rowAt", Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, position));
            return ret.toInt();
        };

        /* the bubbles are separate, but a finger needs more space than there is between them */
        for (const int distance : {40, 32, 0, 12}) {
            for (int current = 0; current < 3; current++) {
                const QPoint middle(500, 200), step(0, distance);
                QList<RouteChoice> routes;
                for (int row = 0; row < 3; row++) {
                    const QPoint place = middle + row * step;
                    routes << FakeRoutes::route(
                        row + 1, 20 + row, {place, place - QPoint(110, 0), place + QPoint(110, 0)}, row == current);
                }
                model.show({}, false);
                model.show(routes, false);
                const QHash<int, QRectF> placed = labels();
                QCOMPARE(placed.size(), 3);
                QCOMPARE(placed[current].center().toPoint(), middle + current * step);
                for (int row = 0; row < 3; row++) {
                    for (int other = 0; other < row; other++) QVERIFY(!placed[row].intersects(placed[other]));
                    for (const QPointF &p :
                         {placed[row].center(), placed[row].topLeft() + QPointF(1, 1),
                          placed[row].bottomRight() - QPointF(1, 1)})
                        QCOMPARE(row_at(p), row);
                }
            }
        }
        /* only on one of them, or beside it */
        const QRectF first = labels()[0];
        QCOMPARE(row_at(first.center() - QPointF(0, first.height() / 2 + 5)), 0);
        QCOMPARE(row_at(first.center() - QPointF(0, 100)), -1);

        /* there is no space for the second one, and none in the visible part of the map for the third one */
        model.show(
            {FakeRoutes::route(7, 20, {{500, 200}}), FakeRoutes::route(8, 25, {{510, 205}}, true),
             FakeRoutes::route(9, 30, {{100, 200}, {-1, 0}})},
            false);
        QCOMPARE(labels().keys(), QList<int>{1});
        QCOMPARE(row_at({500, 200}), 1);
        /* the other one is used now */
        model.show(
            {FakeRoutes::route(7, 20, {{500, 200}}, true), FakeRoutes::route(8, 25, {{510, 205}}),
             FakeRoutes::route(9, 30, {{100, 200}, {-1, 0}})},
            false);
        QCOMPARE(labels().keys(), QList<int>{0});
        times->setProperty("routes", QVariant::fromValue<NavitAlternativesModel *>(nullptr));
        QVERIFY(labels().isEmpty());
        QCOMPARE(row_at({500, 200}), -1);
    }

    /** What happens to the list while there is a finger on it, or on its way */
    void listDoesntMoveUnderTheFinger() {
        FakeRoutes model;
        QQmlComponent component(m_engine.get());
        component.setData(
            R"(import QtQuick
               import QtQuick.Window
               import NavitGUI
               Window {
                   property NavitAlternativesModel fakes
                   width: 400; height: 480; visible: true
                   RoutePreview { anchors.fill: parent; routes: fakes; route: RouteController {} }
               })",
            QUrl("qrc:/test.qml"));
        const std::unique_ptr<QObject> object(
            component.createWithInitialProperties({{"fakes", QVariant::fromValue<NavitAlternativesModel *>(&model)}}));
        auto *window = qobject_cast<QQuickWindow *>(object.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto *list = window->findChild<QQuickItem *>("routeList");
        QVERIFY(list);
        const double height = list->property("rowHeight").toDouble();
        const auto place_of = [&](int row) { return list->mapToScene({100, (row + 0.5) * height}).toPoint(); };
        const auto settle = [&] {
            QTest::qWait(450);
            QTRY_VERIFY(!GuiFixture::isIgnoringTaps(window));
            window->grabWindow();
            model.chosen = -1;
        };
        /* the rows get their places with the next picture. This must not wait: a tap is only refused for some time. */
        const auto press = [&](int row) {
            window->grabWindow();
            QTest::mousePress(window, Qt::LeftButton, {}, place_of(row));
        };
        const auto release = [&](int row) {
            window->grabWindow();
            QTest::mouseRelease(window, Qt::LeftButton, {}, place_of(row));
        };
        const RouteChoice first = FakeRoutes::route(1, 10), second = FakeRoutes::route(2, 12),
                          third = FakeRoutes::route(3, 14);

        /* the others arrive below it */
        model.show({first}, false);
        settle();
        press(0);
        model.show({first, second, third}, false);
        release(0);
        QCOMPARE(model.chosen, 0);

        /* the vehicle passes the place where the second one turns off */
        settle();
        model.show({first, third}, false);
        press(1);
        release(1);
        QCOMPARE(model.chosen, -1);
        settle();
        press(1);
        release(1);
        QCOMPARE(model.chosen, 1);
        model.show({first, third, second}, false);
        settle();
        press(1);
        model.show({first, second}, false);
        settle();
        release(1);
        QCOMPARE(model.chosen, -1);

        /* they are calculated again, however long the finger stays there */
        settle();
        press(1);
        model.show({FakeRoutes::route(4, 10), FakeRoutes::route(5, 12)}, false);
        settle();
        release(1);
        QCOMPARE(model.chosen, -1);
        model.show({FakeRoutes::route(6, 10), FakeRoutes::route(7, 12)}, false);
        press(1);
        release(1);
        QCOMPARE(model.chosen, -1);
    }

    /** All of them are in the part of the map that nothing covers, and the ones that aren't used have less colour */
    void overviewShowsAllRoutes() {
        const auto find = [&](double lat, double lng, const QColor &color) {
            const struct pcoord c = place(lat, lng);
            const QPoint p = toScreen({c.x, c.y});
            const QImage map = m_graphics->frame().map;
            for (int x = p.x() - 3; x <= p.x() + 3; x++) {
                for (int y = p.y() - 3; y <= p.y() + 3; y++) {
                    if (map.rect().contains(x, y) && map.pixelColor(x, y) == color) return true;
                }
            }
            return false;
        };
        const QColor used("#4597ff"), muted("#6889b2");
        const std::array<std::pair<double, double>, 3> middles{{{51.5, 2.055}, {51.5072, 2.055}, {51.4874, 2.055}}};
        const auto shows = [&](int row) {
            for (int i = 0; i < 3; i++) {
                const auto &[lat, lng] = middles[i];
                if (!find(lat, lng, i == row ? used : muted) || find(lat, lng, i == row ? muted : used)) return false;
            }
            return true;
        };
        /* the lowest place of the routes, and both ends */
        const auto is_inside = [&](const QRect &part) {
            for (const auto &[lat, lng] : {std::pair(51.5, 1.991), {51.5, 2.109}, {51.486, 2.05}, {51.508, 2.05}}) {
                const struct pcoord c = place(lat, lng);
                if (!part.contains(toScreen({c.x, c.y}))) return false;
            }
            return true;
        };
        const auto width = [&] {
            const struct pcoord from = place(51.5, 1.991), to = place(51.5, 2.109);
            return toScreen({to.x, to.y}).x() - toScreen({from.x, from.y}).x();
        };

        const QRect beside(160, 0, 240, 300);
        m_map->setProperty("freeArea", QRectF(beside));
        m_map->setProperty("showOtherRoutes", true);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomToRoute"));
        struct pcoord start = place(51.5, 1.991), end = place(51.5, 2.109);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_VERIFY(m_navit->get_route()->routes().size() == 3 && is_inside(beside) && shows(0));
        QCOMPARE_GT(width(), beside.width() * 2 / 3);

        /* the vehicle has driven a long way on the street that all of them use: that part isn't shown any more */
        struct pcoord behind = place(51.5, 1.901);
        const auto drive = [&](double lng) {
            struct pcoord p = place(51.5, lng);
            m_navit->set_position(&p);
        };
        m_navit->set_position(&behind);
        m_navit->set_destination(&end, "East Village", 1);
        QTRY_VERIFY(m_navit->get_route()->routes().size() == 3 && toScreen({behind.x, behind.y}).x() > beside.left());
        for (int i = 1; i < 10; i++) drive(1.901 + 0.01 * i);
        QTRY_VERIFY(m_navit->get_route()->state().progress.remainingDistance < 8500);
        QCOMPARE(m_navit->get_route()->routes().size(), std::size_t(3));
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomToRoute"));
        QTRY_VERIFY(is_inside(beside) && shows(0));
        QCOMPARE_GT(width(), beside.width() * 2 / 3);
        const std::vector<std::shared_ptr<const RouteResult>> routes = m_navit->get_route()->routes();
        CoreThread::run([&] { m_navit->chooseRoute(routes[2]->number); }, true);
        QTRY_VERIFY(shows(2));

        /* something else covers the map */
        const QRect above(0, 0, 400, 150);
        m_map->setProperty("freeArea", QRectF(above));
        QTRY_VERIFY(is_inside(above) && shows(2));

        /* the user looks at something, and that stays there */
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomIn", Q_ARG(int, 2)));
        const int zoomed = width();
        m_map->setProperty("freeArea", QRectF());
        CoreThread::run([] {}, true);
        QCOMPARE(width(), zoomed);

        /* only the one that is used */
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomToRoute"));
        m_map->setProperty("showOtherRoutes", false);
        QTRY_VERIFY(find(51.4874, 2.055, used) && !find(51.5, 2.055, muted) && !find(51.5072, 2.055, muted));

        /* the destination is shown as long as there is no route: nothing leads there. There is no vehicle here. */
        m_map->setProperty("showOtherRoutes", true);
        QVERIFY(QMetaObject::invokeMethod(m_map, "zoomToRoute"));
        struct pcoord nowhere = place(51.5, 3);
        m_navit->set_destination(&nowhere, "Nowhere", 1);
        const auto shows_place = [&](const struct pcoord &c) {
            return QRect(0, 0, 400, 300).contains(toScreen({c.x, c.y}));
        };
        QTRY_VERIFY(shows_place(nowhere) && !shows_place(start));
        m_map->setProperty("showOtherRoutes", false);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_navit->get_route()->result()->segments.empty());
        QVERIFY(QMetaObject::invokeMethod(m_map, "returnToVehicle"));
    }

    void showsRouteAndProgress() {
        auto *navit = m_map->property("navit").value<NavitController *>();
        RouteController route;
        route.setNavit(navit);
        NavigationState state;
        state.setNavit(navit);
        QSignalSpy added(&route, SIGNAL(destinationAdded(QString, QPoint))),
            removed(&route, SIGNAL(destinationRemoved())), finished(&route, SIGNAL(navigationFinished())),
            progress(&state, SIGNAL(progressChanged()));
        QTRY_COMPARE(state.status(), NavigationState::Idle);
        QCOMPARE(state.distance(), QString());
        QCOMPARE(state.timeLeft(), QString());
        QCOMPARE(state.arrivalTime(), QString());

        const auto point = [](const struct pcoord &c) { return QPoint(c.x, c.y); };
        route.setPosition(point(place(51.4960, 0)));
        route.setDestination("End", point(place(51.5040, 0)));
        QTRY_COMPARE(route.destinations(), QStringList{"End"});
        QCOMPARE(added.size(), 1);
        QCOMPARE(added[0][0].toString(), "End");
        QVERIFY(QLineF(added[0][1].toPoint(), point(place(51.5040, 0))).length() < 2);
        QTRY_COMPARE(state.status(), NavigationState::Navigating);
        QTRY_COMPARE(state.distance(), "900 m");
        QVERIFY(!state.timeLeft().isEmpty());
        QVERIFY(!state.arrivalTime().isEmpty()); /* "18:00" or "6:00 PM", see test_opening_texts */
        QVERIFY(!state.directions().isEmpty());
        QVERIFY(!state.nextTurn().isEmpty());
        QVERIFY(progress.size() > 0);

        route.startTrip();
        route.addStop("Stop", point(place(51.5000, 0)), 0);
        QTRY_COMPARE(route.destinations(), (QStringList{"Stop", "End"}));
        QCOMPARE(added.size(), 2);
        QCOMPARE(added[1][0].toString(), "Stop");
        const std::optional<SavedDestination> saved = m_navit->getBookmarks().destination();
        QCOMPARE(saved->waypoints.size(), 2);
        QCOMPARE(saved->waypoints[0].label, "Stop");
        QCOMPARE(saved->waypoints[1].label, "End");
        const struct pcoord between = place(51.5020, 0);
        QCOMPARE(route.bestStopPosition(point(between)), 1);
        m_navit->add_stop({{between.x, between.y}, between.pro}, "Shortest", std::nullopt);
        QTRY_COMPARE(route.destinations(), (QStringList{"Stop", "Shortest", "End"}));
        QCOMPARE(removed.size(), 0);
        RouteController late; /* what exists already isn't new */
        QSignalSpy late_added(&late, SIGNAL(destinationAdded(QString, QPoint)));
        late.setNavit(navit);
        QTRY_COMPARE(late.destinations(), route.destinations());
        QCOMPARE(late_added.size(), 0);

        /* only another end isn't saved, also if it has the same name */
        const auto &favourites = m_navit->getBookmarks();
        const qsizetype count = favourites.favourites().size();
        QVERIFY(!route.isDestinationSaved());
        route.saveDestination();
        QVERIFY(route.isDestinationSaved());
        QCOMPARE(favourites.favourites().size(), count + 1);
        route.addStop("One more", point(place(51.4980, 0)), 0);
        QTRY_COMPARE(route.destinations().size(), 4);
        QVERIFY(route.isDestinationSaved());
        route.addStop("End", point(place(51.5045, 0)), 4);
        QTRY_COMPARE(route.destinations().size(), 5);
        QCOMPARE(route.destinations().last(), "End");
        QVERIFY(!route.isDestinationSaved());

        route.cancelNavigation();
        QTRY_COMPARE(state.status(), NavigationState::Idle);
        QTRY_COMPARE(state.distance(), QString());
        QTRY_COMPARE(route.destinations(), QStringList());
        QCOMPARE(removed.size(), 1);
        QCOMPARE(finished.size(), 1);

        /* another destination instead of the one before, and one without a name */
        added.clear();
        const struct pcoord first = place(51.5040, 0), other = place(51.5010, 0);
        route.setDestination("First", point(first));
        QTRY_COMPARE(route.destinations(), QStringList{"First"});
        route.setDestination("", point(other));
        QTRY_COMPARE(route.destinations(), QStringList{"Map Point"});
        QCOMPARE(added.size(), 2);
        QCOMPARE(added[1][0].toString(), "Map Point");
        QVERIFY(QLineF(added[1][1].toPoint(), point(other)).length() < 2);

        /* everybody knows at once that a stop was passed, the new route can take some time */
        m_navit->add_stop({{first.x, first.y}, first.pro}, "Next", 1);
        QTRY_COMPARE(route.destinations().size(), 2);
        SignalCounter changed(&m_navit->getSignals(), &NavitSignals::destinationChanged);
        CoreThread::run([this] { m_navit->remove_waypoint(); }, true);
        QCOMPARE(changed.count(), 1);
        QTRY_COMPARE(route.destinations(), QStringList{"Next"});
        QCOMPARE(added.size(), 3);
        route.cancelNavigation();
        QTRY_COMPARE(route.destinations(), QStringList());

        QCOMPARE(NavigationState::formatDuration(42), "42 seconds");
        QCOMPARE(NavigationState::formatDuration(60), "1 min");
        QCOMPARE(NavigationState::formatDuration(3 * 3600 + 125), "3 h 2 min");
        QCOMPARE(NavigationState::formatDuration(86400 * 2 + 3600 + 60), "2 day 1 h 1 min");
    }

    void hidesTheDrivenPartOfTheRoute() {
        struct pcoord start = place(51.4960, -0.0001), middle = place(51.5000, -0.0001), end = place(51.5040, -0.0001);
        CoreThread::run([&] { m_navit->zoom_level(4, nullptr); }, true);
        m_navit->set_center(&middle, 0);
        /* Streets are white and the route is blue. It goes through the middle of the map, where the labels are. Its
         * left edge is there, so that this looks a bit further to the right. */
        const auto showsRoute = [&](bool top) {
            const QImage map = m_graphics->frame().map;
            if (map.isNull()) return false;
            return map.pixelColor(map.width() / 2 + 4, top ? 5 : map.height() - 5).hslSaturation() > 200;
        };

        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        QTRY_VERIFY(showsRoute(true) && showsRoute(false));
        const std::shared_ptr<const RouteResult> route = m_navit->get_route()->result();
        m_navit->set_position(&middle);
        QTRY_VERIFY(showsRoute(true) && !showsRoute(false));

        /* it is still the same route */
        const RouteState state = m_navit->get_route()->state();
        QCOMPARE(state.route, route);
        QVERIFY(state.progress.remainingDistance < route->totalDistance * 0.6);
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(m_navit->get_route()->result()->segments.empty());
    }

    void findsTheAddressOfAPlace() {
        const struct pcoord c = place(51.4960, 0);
        PlaceController controller;
        controller.select({c.x, c.y}); /* without maps nothing is known */
        QCOMPARE(controller.label(), "");
        controller.setNavit(m_map->property("navit").value<NavitController *>());
        controller.select({c.x, c.y});
        QCOMPARE(controller.coordinate(), QPoint(c.x, c.y));
        QCOMPARE(controller.position(), "51.49600, 0.00000");
        QCOMPARE(controller.label(), controller.position());
        QVERIFY(controller.isSearching());
        QTRY_COMPARE(controller.address(), "First Street");
        QCOMPARE(controller.label(), "First Street");
        QVERIFY(!controller.isSearching());
        controller.clear();
        QCOMPARE(controller.label(), "");
        QCOMPARE(controller.address(), "");

        /* somebody waits for the label, only for the place that is selected now */
        QSignalSpy ready(&controller, SIGNAL(labelReady()));
        auto *timer = controller.findChild<QTimer *>();
        QVERIFY(timer);
        timer->setInterval(60000);
        controller.requestLabel();
        QCOMPARE(ready.size(), 0);
        controller.select({c.x, c.y}, "Home");
        controller.requestLabel();
        QCOMPARE(ready.size(), 1);
        controller.select({c.x, c.y});
        controller.requestLabel();
        controller.select({c.x, c.y});
        QCOMPARE(ready.size(), 1);
        QTRY_COMPARE(controller.address(), "First Street");
        QCOMPARE(ready.size(), 1);
        controller.select({c.x, c.y});
        controller.requestLabel();
        controller.requestLabel();
        QTRY_COMPARE(ready.size(), 2);
        QCOMPARE(controller.label(), "First Street");

        /* but not forever */
        const MapCollection maps = m_navit->getMaps();
        const auto log = std::make_shared<RecordingMap::Log>();
        m_navit->setMaps(MapCollection({Map(std::make_shared<RecordingMap>(maps.all()[0], log), {})}));
        CoreThread::run([] {}, true);
        timer->setInterval(1);
        std::unique_lock slow_map = log->stop();
        controller.select({c.x, c.y});
        controller.requestLabel();
        QTRY_COMPARE(ready.size(), 3);
        QCOMPARE(controller.label(), controller.position());
        slow_map.unlock();
        QTRY_COMPARE(controller.label(), "First Street");
        QCOMPARE(ready.size(), 3);
        m_navit->setMaps(maps);
    }

    /** The delay of traffic.json is on the only street to the destination. It is ignored without NAVIT_ENABLE_TRAFFIC.
     */
    void usesTrafficInformation() {
        struct pcoord start = place(51.5, -0.009), end = place(51.5, 0.009);
        m_navit->set_position(&start);
        m_navit->set_destination(&end, "End", 1);
        const auto result = [&] { return m_navit->get_route()->result(); };
        const auto done = [&] { return m_navit->get_route()->state().status == RouteStatus::Done; };
#ifdef NAVIT_ENABLE_TRAFFIC
        QTRY_VERIFY(done() && result()->totalTime > 60000);
#else
        QTRY_VERIFY(done());
        QVERIFY(result()->totalTime < 60000);
#endif
        QCOMPARE(result()->segments.size(), std::size_t(1));
        m_navit->set_destination(nullptr, nullptr, 0);
        QTRY_VERIFY(result()->segments.empty());
    }

    void cleanupTestCase() {
        /* the same order as in main.cpp */
        if (m_navit) m_navit->shutdown();
        m_engine.reset();
        m_navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QML_NO_TOUCH_COMPRESSION", "1"); /* a slow computer would get only a part of a gesture */
    QGuiApplication app(argc, argv);
    TestGraphicsQt test;
    return QTest::qExec(&test, argc, argv);
}

#include "testGraphicsQt.moc"
