#include <QGuiApplication>
#include <QImage>
#include <QPolygonF>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "core/core_thread.h"
#include "core/map_ground.h"
#include "core/plugin_registry.h"
#include "graphics.h"
#include "graphics/graphics_qt.h"
#include "graphics_displaylist.h"
#include "navit_fixture.h"
#include "offscreen_view.h"
#include "package_folder.h"
#include "region_map.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_tile_manager.h"

using RegionMap::package;
using RegionMap::rectangle;
using RegionMap::toMap;

namespace {

constexpr QSize view_size(800, 600);
constexpr double meter = 1 / 111195.; /**< In degrees of latitude */
constexpr int timeout = 60000;

/** What the map shows */
struct Place {
    GeoCoord center;
    int zoom;
    double pitch = 0, yaw = 0;
    int distance = 400; /**< Of the viewer, only for the CPU view. Navit uses 100, that is nearly on the ground. */
};

/** A picture of the map, and where the places are in it */
struct Picture {
    QImage image;
    std::function<std::optional<QPointF>(const GeoCoord &)> position;

    /** The colour of a place, black without alpha if it can't be seen */
    QColor at(const GeoCoord &place) const {
        const std::optional<QPointF> p = position(place);
        return p && image.rect().contains(p->toPoint()) ? image.pixelColor(p->toPoint()) : QColor(0, 0, 0, 0);
    }
};

}  // namespace

/** The colour of the ground in pictures of maps with packages. The maps are in the memory. */
class TestGroundPictures : public QObject {
    Q_OBJECT

    NavitFixture m_navit;

    static void addViews() {
        Gpu::addApis();
        QTest::newRow("CPU") << QByteArray("cpu");
    }

    Layout &layout(const char *name) const {
        for (Layout *layout : m_navit.navit().getLayouts()) {
            if (layout->getName() == name) return *layout;
        }
        qFatal("There is no such layout");
    }

    static QColor seaColor(Layout &layout) {
        const std::shared_ptr<const MapStyle> style = MapStyle::fromLayout(layout);
        for (const MapStyle::Group &group : style->groups) {
            if (std::ranges::count(group.types, type_poly_water_tiled)) return group.elements.front().color;
        }
        return {};
    }

    /** The view for the graphics hardware. It can be used for several pictures. */
    class GpuView {
       public:
        GpuView(const TestGroundPictures &test, const QByteArray &api) : m_gpu(Gpu::create(api)) {
            if (!m_gpu) return;
            auto *navit = test.m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
            m_view = OffscreenView::create(
                *m_gpu, test.m_navit.engine(), "qrc:/NavitGUI/MapViewGpu.qml", view_size,
                {{"navit", QVariant::fromValue(navit)}});
        }
        explicit operator bool() const { return m_view != nullptr; }

        void show(const std::vector<Map> &maps) const { tiles().setMaps(maps); }
        Picture draw(Layout &layout, const Place &place) const {
            auto *camera = m_view->item()->property("controller").value<MapCameraController *>();
            tiles().setStyle(MapStyle::fromLayout(layout));
            camera->setCenter(place.center);
            camera->setZoomLevel(place.zoom);
            camera->changePitch(place.pitch - camera->currentPitch());
            camera->changeYaw(place.yaw - camera->camera().yaw);
            QCoreApplication::processEvents();
            const auto is_ready = [&] {
                return tiles().visibleTiles() > 0 && !tiles().pendingTiles() && !tiles().isFading();
            };
            if (!QTest::qWaitFor(is_ready, timeout)) return {};
            return {m_view->grab(), [camera = camera->camera()](const GeoCoord &geo) {
                        return camera.groundToScreen(mercator_from_geo(geo));
                    }};
        }

       private:
        std::unique_ptr<Gpu> m_gpu;
        std::unique_ptr<OffscreenView> m_view;

        MapTileManager &tiles() const { return *m_view->item()->property("tileManager").value<MapTileManager *>(); }
    };

    static Transform cpuView(const Place &place) {
        Transform view(
            {*from_geo(projection_mg, place.center), projection_mg}, std::lround(std::ldexp(16., 14 - place.zoom)),
            static_cast<int>(place.yaw));
        view.setScreenSize(view_size.width(), view_size.height());
        if (place.pitch > 0) {
            view.setPitch(static_cast<int>(place.pitch));
            view.setDistance(place.distance);
        }
        return view;
    }

    Picture drawOnCpu(const std::vector<Map> &maps, Layout &layout, const Place &place) const {
        Transform view = cpuView(place);
        QImage image;
        CoreThread::run(
            [&] {
                GraphicsQtPlugin factory;
                Graphics graphics(m_navit.navit(), factory);
                graphics.init();
                auto &screen = dynamic_cast<GraphicsQt &>(graphics.get_graphics_interface());
                screen.resize(view_size.width(), view_size.height());
                point_rect rect{{0, 0}, {view_size.width(), view_size.height()}};
                graphics.set_rect(&rect);
                GraphicsDisplayList(graphics).load_mapset(MapCollection(maps), view, &layout, 0, 0);
                image = screen.frame().map.copy();
            },
            true);
        return {image, [view](const GeoCoord &geo) -> std::optional<QPointF> {
                    const auto p = view.toScreen(projection_mg, *from_geo(projection_mg, geo));
                    return p ? std::make_optional(QPointF(p->x, p->y)) : std::nullopt;
                }};
    }

    /** What is seen at some places, one letter for each: land, sea, no map, or a question mark for something else */
    static QByteArray ground(const Picture &picture, Layout &layout, const std::vector<GeoCoord> &places) {
        const auto is = [](const QColor &a, const QColor &b) {
            return a.alpha() && std::abs(a.red() - b.red()) <= 2 && std::abs(a.green() - b.green()) <= 2 &&
                   std::abs(a.blue() - b.blue()) <= 2;
        };
        QByteArray ret;
        for (const GeoCoord &place : places) {
            const QColor color = picture.at(place);
            ret += is(color, layout.getColor())     ? 'L'
                   : is(color, seaColor(layout))    ? 'S'
                   : is(color, layout.noMapColor()) ? '-'
                                                    : '?';
        }
        return ret;
    }

    /** The ground in the view of the current row, for the day and the night, flat and tilted */
    void compare(
        const std::vector<Map> &maps, const GeoCoord &center, int zoom, const std::vector<GeoCoord> &places,
        const QByteArray &expected) {
        QFETCH(QByteArray, api);
        std::optional<GpuView> gpu;
        if (api != "cpu" && !gpu.emplace(*this, api)) QSKIP("This interface isn't available");
        if (gpu) gpu->show(maps);
        for (const char *name : {"Car-Modern", "Car-dark"}) {
            for (const Place &place : {Place{center, zoom}, Place{center, zoom, 45, 30}}) {
                Layout &style = layout(name);
                const Picture picture = gpu ? gpu->draw(style, place) : drawOnCpu(maps, style, place);
                QVERIFY(!picture.image.isNull());
                const QString folder = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
                if (!folder.isEmpty())
                    picture.image.save(QString("%1/%2-%3-%4-%5.png")
                                           .arg(folder, QTest::currentTestFunction(), QTest::currentDataTag(), name)
                                           .arg(place.pitch));
                const QByteArray seen = ground(picture, style, places);
                const QByteArray text =
                    seen + " instead of " + expected + " with " + name + (place.pitch > 0 ? ", tilted" : "");
                QVERIFY2(seen == expected, text.constData());
            }
        }
    }

    /** A map without a border: a strip of land in the east, everything else is sea. Also where the package is. */
    static std::shared_ptr<MemoryMap> binfile() {
        auto ret = std::make_shared<MemoryMap>();
        ret->add(type_poly_water_tiled, toMap(rectangle(10.8, 47.9, 11.12, 48.2)));
        return ret;
    }

   private slots:
    void init() { Gpu::checkReleases(); }

    void initTestCase() {
        const QString error = m_navit.start(QByteArray("type=town_label\n11.5 48.5\n"));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(PluginRegistry::instance().add("map_pmtiles"));
    }

    void placesWithoutAMapHaveTheirColor_data() { addViews(); }
    void placesWithoutAMapHaveTheirColor() {
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        tiles->add(type_poly_water_tiled, toMap(rectangle(11, 48, 11.02, 48.1)));
        const std::vector<Map> maps = {package(
            {{rectangle(11, 48, 11.1, 48.1), rectangle(11.04, 48.04, 11.06, 48.06)},
             {rectangle(11.045, 48.045, 11.05, 48.05)},
             {rectangle(11.11, 48.04, 11.12, 48.05)}},
            tiles)};
        /* sea, land, the hole, an island in it, beside the package, another island */
        const std::vector<GeoCoord> places = {{48.05, 11.015},  {48.05, 11.03},   {48.055, 11.055},
                                              {48.047, 11.047}, {48.045, 11.105}, {48.045, 11.115}};
        compare(maps, {48.05, 11.06}, 9, places, "SL-L-L");
    }

    void seaIsBelowThePackages_data() { addViews(); }
    void seaIsBelowThePackages() {
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        tiles->add(type_poly_water_tiled, toMap(rectangle(11, 48, 11.02, 48.1)));
        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}}, tiles);
        /* sea and land of the package, sea and land of the binfile */
        const std::vector<GeoCoord> places = {
            {48.05, 11.015}, {48.05, 11.03}, {48.05, 11.09}, {48.05, 11.11}, {48.05, 11.13}};
        compare({Map(binfile(), {}), region}, {48.05, 11.06}, 9, places, "SLLSL");
        if (QTest::currentTestFailed()) return;
        /* without the package, it is as if there were no packages at all */
        compare({Map(binfile(), {})}, {48.05, 11.06}, 9, places, "SSSSL");
    }

    void neighboursHaveNoGap_data() { addViews(); }
    void neighboursHaveNoGap() {
        const auto between = [](double gap) {
            return std::vector<Map>{
                package({{rectangle(11, 48, 11.1, 48.05)}}), package(
                                                                 {{rectangle(11, 48.05 + gap * meter, 11.1, 48.1)}},
                                                                 std::make_shared<RegionMap::Tiles>(), "xx-two")};
        };
        std::vector<GeoCoord> places;
        for (int i = -5; i <= 15; i++) places.push_back({48.05 + i * 5 * meter, 11.05});
        compare(between(50), {48.05, 11.05}, 15, places, QByteArray(21, 'L'));
        if (QTest::currentTestFailed()) return;
        compare(between(5000), {48.05, 11.05}, 15, {{48.0495, 11.05}, {48.0505, 11.05}}, "L-");
    }

    void missingTilesAreInTheOtherMap_data() { addViews(); }
    void missingTilesAreInTheOtherMap() {
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        tiles->has_all = false;
        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}}, tiles);
        compare({region, Map(binfile(), {})}, {48.05, 11.06}, 9, {{48.05, 11.05}, {48.05, 11.13}}, "SL");
        if (QTest::currentTestFailed()) return;
        compare({region}, {48.05, 11.06}, 9, {{48.05, 11.05}, {48.05, 11.13}}, "L-");
    }

    /** Nobody knows that a tile is damaged before it is read. The first picture has to be right, too. */
    void damagedTilesAreInTheOtherMap_data() { addViews(); }
    void damagedTilesAreInTheOtherMap() {
        const TileAddress tile{14, 8710, 5670};
        const Point2i middle = VectorMap::toMap(tile, {2048, 2048});
        const GeoCoord center = to_geo(projection_mg, middle);
        const QTemporaryDir dir;
        for (const bool is_damaged : {true, false}) {
            PackageFolder folder;
            folder.set(
                "area", PackageFolder::area(
                            {{center.lng - 0.1, center.lat - 0.1},
                             {center.lng + 0.1, center.lat - 0.1},
                             {center.lng + 0.1, center.lat + 0.1},
                             {center.lng - 0.1, center.lat + 0.1},
                             {center.lng - 0.1, center.lat - 0.1}}));
            for (std::uint32_t i = 0; i < 25; i++) {
                const TileAddress other{14, tile.x - 2 + i % 5, tile.y - 2 + i / 5};
                folder.archive.tile(other) =
                    VectorMap::layer({{VectorMap::Kind::Points, {{"type", "poi_fuel"}}, {{{9, 9}}}}});
            }
            if (is_damaged) folder.archive.tile(tile) = "damaged";
            folder.describeFiles();
            const QString path = dir.filePath(is_damaged ? "damaged" : "good");
            QVERIFY(folder.write(path));
            const Map region = Map::open({.type = "package", .path = path});
            QVERIFY(region);
            const auto below = std::make_shared<MemoryMap>();
            below->add(
                type_poly_water_tiled,
                toMap(rectangle(center.lng - 0.05, center.lat - 0.05, center.lng + 0.05, center.lat + 0.05)));
            compare({Map(below, {}), region}, center, 16, {center}, is_damaged ? "S" : "L");
            if (QTest::currentTestFailed()) return;
        }
    }

    /** An area as large as a country, with a lake that isn't part of it. Most of the lines are far outside of the view,
     * or behind it. */
    void largeAreaInTiltedViews_data() {
        QTest::addColumn<int>("pitch");
        for (const int pitch : {0, 30, 45, 70}) QTest::addRow("%d degrees", pitch) << pitch;
    }
    void largeAreaInTiltedViews() {
        QFETCH(int, pitch);
        const GeoCoord center{52, -3.5};
        const auto ring = [&](double radius, int count) {
            RegionMap::Line ret;
            for (int i = 0; i < count; i++) {
                const double angle = 2 * std::numbers::pi * i / count;
                const double r = radius * (1 + 0.15 * std::sin(7 * angle) + 0.05 * std::sin(31 * angle + 1));
                ret.push_back({center.lat + 0.62 * r * std::sin(angle), center.lng + r * std::cos(angle)});
            }
            ret.push_back(ret.front());
            return ret;
        };
        const RegionMap::Line outline = ring(1, 700), lake = ring(0.2, 90);
        const std::vector<Map> maps = {package({{outline, lake}})};
        const auto polygon = [](const RegionMap::Line &line) {
            QPolygonF ret;
            for (const Point2i &p : toMap(line)) ret << QPointF(p.x, p.y);
            return ret;
        };
        const QPolygonF outside = polygon(outline), inside = polygon(lake);
        const auto distance = [](const QPolygonF &line, const QPointF &p) {
            double ret = 1e9;
            for (qsizetype i = 1; i < line.size(); i++) {
                const QPointF d = line[i] - line[i - 1], v = p - line[i - 1];
                const double t = std::clamp(QPointF::dotProduct(v, d) / QPointF::dotProduct(d, d), 0., 1.);
                ret = std::min(ret, std::hypot(v.x() - t * d.x(), v.y() - t * d.y()));
            }
            return ret;
        };
        Layout &style = layout("Car-Modern");
        int points = 0;
        for (int i = 0; i < 48; i++) {
            const RegionMap::Line &line = i % 4 ? outline : lake;
            const Place place{
                line[static_cast<std::size_t>(i) * 397 % line.size()], 11 + i % 6, double(pitch), double(i * 67 % 360),
                100};
            const Picture picture = drawOnCpu(maps, style, place);
            const Transform view = cpuView(place);
            for (int y = 10; y < view_size.height(); y += 40) {
                for (int x = 10; x < view_size.width(); x += 40) {
                    /* not at the border */
                    const std::optional<Point2i> p = view.toMap({x, y}), next = view.toMap({x, y + 3});
                    if (!p || !next) continue;
                    const double pixels = std::hypot(p->x - next->x, p->y - next->y); /* of 3 pixels */
                    const QPointF at(p->x, p->y);
                    if (std::min(distance(outside, at), distance(inside, at)) < 60 + 4 * pixels) continue;
                    const bool is_known =
                        outside.containsPoint(at, Qt::OddEvenFill) && !inside.containsPoint(at, Qt::OddEvenFill);
                    const QColor expected = is_known ? style.getColor() : style.noMapColor();
                    points++;
                    const QByteArray text = "at " + QByteArray::number(x) + ", " + QByteArray::number(y) + " of " +
                                            QByteArray::number(i) + (is_known ? ", in the area" : ", outside");
                    QVERIFY2(picture.image.pixelColor(x, y) == expected, text.constData());
                }
            }
        }
        QVERIFY2(points > 1000, qPrintable(QString::number(points)));
    }

    void areaIsSplitAtTheDateLine_data() { addViews(); }
    void areaIsSplitAtTheDateLine() {
        const std::vector<Map> maps = {package({{rectangle(179, -18, 180, -16)}, {rectangle(-180, -18, -179, -16)}})};
        compare(maps, {-17, 179.9}, 5, {{-17, 179.8}, {-17, 179.95}, {-17, 178.9}}, "LL-");
        if (QTest::currentTestFailed()) return;
        compare(maps, {-17, -179.9}, 5, {{-17, -179.8}, {-17, -179.95}, {-17, -178.9}}, "LL-");
    }

    /** The maps are replaced while the view shows them */
    void mapsAreAddedAndRemoved_data() { Gpu::addApis(); }
    void mapsAreAddedAndRemoved() {
        QFETCH(QByteArray, api);
        const GpuView view(*this, api);
        if (!view) QSKIP("This interface isn't available");
        const auto tiles = std::make_shared<RegionMap::Tiles>();
        tiles->add(type_poly_water_tiled, toMap(rectangle(11, 48, 11.02, 48.1)));
        const Map region = package({{rectangle(11, 48, 11.1, 48.1)}}, tiles), bin(binfile(), {});
        const std::vector<GeoCoord> places = {{48.05, 11.015}, {48.05, 11.05}, {48.05, 11.11}, {48.05, 11.13}};
        Layout &style = layout("Car-Modern");
        const std::vector<std::pair<std::vector<Map>, const char *>> steps = {
            {{region}, "SL--"}, {{region, bin}, "SLSL"}, {{bin}, "SSSL"}, {{bin, region}, "SLSL"}, {{region}, "SL--"},
            {{}, "----"},       {{region}, "SL--"}};
        for (const auto &[maps, expected] : steps) {
            view.show(maps);
            /* there is still a picture of the last ones until the new tiles are there */
            QCOMPARE(ground(view.draw(style, {{48.05, 11.06}, 9}), style, places), QByteArray(expected));
        }
    }

    /** The colour can't be taken for something else in any layout, also not the one for a layout without a value */
    void everyLayoutHasAColor() {
        const auto distance = [](const QColor &a, const QColor &b) {
            return std::hypot(a.red() - b.red(), a.green() - b.green(), a.blue() - b.blue());
        };
        for (Layout *layout : m_navit.navit().getLayouts()) {
            const std::shared_ptr<const MapStyle> style = MapStyle::fromLayout(*layout);
            const QColor land = style->background.isValid() ? style->background : QColor(Qt::black);
            for (const QColor &color : {style->noMap, Layout::defaultNoMapColor(layout->getColor())}) {
                QVERIFY2(color.isValid() && color.alpha() == 255, qPrintable(layout->getName()));
                QVERIFY2(color.hsvSaturation() < 30, qPrintable(layout->getName()));
                QVERIFY2(distance(color, land) > 40, qPrintable(layout->getName() + ": land"));
                const QColor sea = seaColor(*layout);
                QVERIFY2(!sea.isValid() || distance(color, sea) > 30, qPrintable(layout->getName() + ": sea"));
            }
            /* bright places are disturbing at night */
            if (style->isDark()) QVERIFY2(qGray(style->noMap.rgb()) < 90, qPrintable(layout->getName()));
        }
    }

    void cleanupTestCase() { m_navit.stop(); }
};

QTEST_MAIN(TestGroundPictures)
#include "testGroundPictures.moc"
