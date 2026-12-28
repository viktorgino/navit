#include <QAbstractItemModelTester>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtMath>
#include <cmath>
#include <limits>
#include <memory>
#include <span>
#include <thread>
#include <tuple>

#include "config_loader.h"
#include "core/core_thread.h"
#include "core/map_transform.h"
#include "core/route_follower.h"
#include "core/router.h"
#include "core/way_ahead.h"
#include "memory_map.h"
#include "navit_fixture.h"
#include "place_pins.h"
#include "renderer3d/label_overlay_controller.h"
#include "renderer3d/map_camera.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_route.h"
#include "renderer3d/map_tile_manager.h"
#include "renderer3d/mesh_buffer.h"
#include "renderer3d/tile_builder.h"
#include "renderer3d/tile_selection.h"
#include "test_fonts.h"
#include "watched_map.h"
#ifdef HAVE_QUICK3D
#include "renderer3d/route_geometry.h"
#endif
#ifdef HAVE_GPU_RENDERER
#include "renderer3d/map_rhi_item.h"
#endif

/** Two streets, a wood, a building, a town and a station around 51.5 N 0 E */
static const char *const map_data =
    "type=street_3_city label=\"First Street\"\n-0.0001 51.4950\n-0.0001 51.5050\n"
    "type=street_1_city label=\"Second Street\"\n-0.0100 51.5000\n0.0100 51.5000\n"
    "type=poly_wood\n0.0010 51.5010\n0.0060 51.5010\n0.0060 51.5040\n0.0010 51.5040\n0.0010 51.5010\n"
    "type=poly_building height=30\n-0.0004 51.4996\n-0.0002 51.4996\n-0.0002 51.4998\n-0.0004 51.4998\n"
    "-0.0004 51.4996\n"
    "type=town_label_1e4 label=\"Town\"\n-0.0006 51.5003\n"
    "type=poi_rail_station label=\"Station\"\n0.0008 51.5004\n";

static const GeoCoord map_center{.lat = 51.5, .lng = 0};

/** Other programs may keep the processor busy, and the threads that build the tiles have a low priority */
static constexpr int timeout = 60000;

/** %1 is the file of the view */
static const char *const window_qml = R"(
import QtQuick
import QtQuick.Window
import NavitGUI
Window {
    width: 400; height: 300; visible: true
    Loader {
        objectName: "loader"; anchors.fill: parent; source: "qrc:/NavitGUI/%1"
        onLoaded: item.navit = NavitController
    }
}
)";

static bool fuzzy(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

static bool is_near(QPointF a, QPointF b, double tolerance) {
    return std::hypot(a.x() - b.x(), a.y() - b.y()) <= tolerance;
}

/** The area covered by triangles on the ground, areas that are covered twice count twice */
static double mesh_area(std::span<const MeshBuffer::Vertex> v, std::span<const uint32_t> idx) {
    double ret = 0;
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        const auto &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
        ret += std::abs((double(b.x) - a.x) * (double(c.z) - a.z) - (double(c.x) - a.x) * (double(b.z) - a.z)) / 2;
    }
    return ret;
}

static double mesh_area(const MeshBuffer &mesh) { return mesh_area(mesh.vertices(), mesh.indices()); }

static double mesh_area(const MeshData &mesh) {
    const auto *vertices = reinterpret_cast<const MeshBuffer::Vertex *>(mesh.vertices.constData());
    const auto *indices = reinterpret_cast<const uint32_t *>(mesh.indices.constData());
    const size_t vertex_count = mesh.vertices.size() / sizeof(MeshBuffer::Vertex);
    const size_t index_count = mesh.indices.size() / sizeof(uint32_t);
    return mesh_area({vertices, vertex_count}, {indices, index_count});
}

/** The corners of the triangles that are drawn of a ribbon, and which way they are moved by its width */
static std::vector<std::pair<QPointF, QPointF>> visible_corners(
    const RouteRibbon &ribbon, const RouteRibbon::Start &start = {}) {
    std::vector<std::pair<QPointF, QPointF>> ret;
    const auto *vertices = reinterpret_cast<const RouteRibbon::Vertex *>(ribbon.vertices.constData());
    const auto *indices = reinterpret_cast<const quint32 *>(ribbon.indices.constData());
    for (const RouteRibbon::Part &part : ribbon.parts) {
        for (quint32 i = std::max(part.firstIndex, start.firstIndex); i < part.firstIndex + part.indexCount; i++) {
            const RouteRibbon::Vertex &v = vertices[indices[i]];
            QPointF p = part.origin + QPointF(v.x, -v.z);
            /* the same as the shader */
            if (i < start.firstIndex + RouteRibbon::line_size)
                p += start.direction * std::max(0.0, QPointF::dotProduct(start.coordinate - p, start.direction));
            ret.emplace_back(p, QPointF(v.nx, -v.nz));
        }
    }
    return ret;
}

static MapCamera make_camera(double zoom, double yaw, double pitch) {
    /* not on the border of a tile */
    return {
        .center = mercator_from_geo({.lat = 51.5003, .lng = 0.0004}),
        .zoom = zoom,
        .yaw = yaw,
        .pitch = pitch,
        .viewport = {800, 600}};
}

/** Its clock only goes on with each frame */
class TestCamera : public MapCameraController {
   public:
    TestCamera() {
        setClock([this] { return m_time; });
    }
    VehicleMotion::Time now() const { return m_time; }
    void tick(double seconds) {
        m_time += std::chrono::duration_cast<VehicleMotion::Time::duration>(std::chrono::duration<double>(seconds));
        MapCameraController::tick(seconds);
    }

   private:
    VehicleMotion::Time m_time{std::chrono::hours(1)};
};

static bool overlap(const std::vector<TileKey> &tiles) {
    for (size_t i = 0; i < tiles.size(); i++) {
        for (size_t j = 0; j < tiles.size(); j++) {
            if (i != j && tiles[i].contains(tiles[j])) return true;
        }
    }
    return false;
}

/**
 * There can only be one event thread per process, so that all tests share an instance of Navit.
 */
class TestRenderer3d : public QObject {
    Q_OBJECT

    NavitFixture m_navit;
    std::shared_ptr<const MapStyle> m_style;
    std::shared_ptr<TileBuilder> m_builder;

    std::unique_ptr<TileMeshData> build(int lod) const {
        const std::atomic<bool> canceled = false;
        /* the building is south west of the center */
        return m_builder->build(TileKey::at(mercator_from_geo({51.4997, -0.0003}), lod), m_style, canceled);
    }

   private slots:
    void initTestCase() {
        /* events that come before the next picture would be merged, which depends on how busy the computer is */
        qputenv("QML_NO_TOUCH_COMPRESSION", "1");
        QVERIFY(load_test_fonts());
        const QString error = m_navit.start(QByteArray(map_data));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        Layout *layout = m_navit.navit().getCurrentLayout();
        QVERIFY(layout);
        m_style = MapStyle::fromLayout(*layout);
        QVERIFY(!m_style->groups.empty());
        const std::vector<Map> maps = m_navit.navit().getMaps().maps();
        QCOMPARE(maps.size(), size_t(1));
        m_builder = std::make_shared<TileBuilder>(maps);
    }

    /** Each map has sea where the other one has its land */
    void showsTheLandOfSeveralMaps() {
        const TileKey key = TileKey::at({220000, 5920000}, 7);
        const SeaSquare west = {11, 1035, 1327}, east = {11, 1036, 1327};
        const std::atomic<bool> canceled = false;
        std::vector<Map> maps;
        for (const auto &[land, sea] : {std::pair(west, east), {east, west}}) {
            const auto map = std::make_shared<MemoryMap>();
            map->addLand(land, LandCounter::max_count, type_highway_land);
            map->addSea(sea);
            maps.emplace_back(map, MapOptions{});
        }
        const std::unique_ptr<TileMeshData> single = TileBuilder({maps[0]}).build(key, m_style, canceled);
        const std::unique_ptr<TileMeshData> both = TileBuilder(maps).build(key, m_style, canceled);
        QCOMPARE(single->items, LandCounter::max_count + 1);
        QCOMPARE(both->items, 2 * LandCounter::max_count);
    }

    /** Both "gpu" and "quick3d" use the graphics hardware if there is some, whichever Navit was built with */
    void selectsAnAvailableRenderer() {
        const auto *navit = m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
        QVERIFY(navit);
#ifdef HAVE_GPU_RENDERER
        QString gpu = "gpu";
#else
        QString gpu = "quick3d";
#endif
#ifdef HAVE_QUICK3D
        QString quick3d = "quick3d";
#else
        QString quick3d = "gpu";
#endif
        QQuickWindow window;
        window.resize(10, 10);
        if (window.grabWindow().isNull() ||
            !QSGRendererInterface::isApiRhiBased(window.rendererInterface()->graphicsApi()))
            gpu = quick3d = "cpu";
        QCOMPARE(navit->renderer(), gpu);
        for (const auto &[configured, expected] :
             {std::pair("cpu", QString("cpu")), {"gpu", gpu}, {"quick3d", quick3d}}) {
            qputenv("NAVIT_RENDERER", configured);
            QCOMPARE(navit->renderer(), expected);
        }
        qunsetenv("NAVIT_RENDERER");
    }

    void convertsGeographicCoordinates() {
        for (const GeoCoord geo : {GeoCoord{0, 0}, {51.5, -0.12}, {-33.9, 151.2}, {80, 179}}) {
            const GeoCoord back = geo_from_mercator(mercator_from_geo(geo));
            QVERIFY(fuzzy(back.lat, geo.lat, 1e-9) && fuzzy(back.lng, geo.lng, 1e-9));
        }
        /* a degree on the equator */
        QVERIFY(fuzzy(mercator_from_geo({0, 1}).x(), 111194.93, 0.01));
        QVERIFY(fuzzy(mercator_scale(mercator_from_geo({60, 0}).y()), 2, 1e-9));
    }

    void cameraMapsPositions_data() {
        QTest::addColumn<double>("zoom");
        QTest::addColumn<double>("yaw");
        QTest::addColumn<double>("pitch");
        QTest::addColumn<double>("shift");
        for (double zoom : {2., 10., 14.5, 18.}) {
            for (double yaw : {0., 77., 250.}) {
                for (double pitch : {0., 30., 60., 75., 82., 90.}) {
                    /* a drawer on the left, none, and on the right */
                    for (double shift : {0.25, 0., -0.25})
                        QTest::addRow("zoom %g yaw %g pitch %g shift %g", zoom, yaw, pitch, shift)
                            << zoom << yaw << pitch << shift;
                }
            }
        }
    }
    void cameraMapsPositions() {
        QFETCH(double, zoom);
        QFETCH(double, yaw);
        QFETCH(double, pitch);
        QFETCH(double, shift);
        MapCamera camera = make_camera(zoom, yaw, pitch);
        camera.shift = shift;
        const double middle = 400 + 800 * shift;
        if (pitch <= MapCamera::max_orbit) QVERIFY(is_near(*camera.groundToScreen(camera.center), {middle, 300}, 1e-6));
        for (const QPointF p : {QPointF(400, 340), {10, 590}, {790, 400}, {200, pitch > 60 ? 350. : 200.}}) {
            const std::optional<QPointF> ground = camera.screenToGround(p);
            QVERIFY(ground);
            const std::optional<QPointF> back = camera.groundToScreen(*ground);
            QVERIFY(back);
            QVERIFY(is_near(*back, p, 1e-4));
        }
    }

    void matrixAgreesWithThePositions_data() { cameraMapsPositions_data(); }
    void matrixAgreesWithThePositions() {
        QFETCH(double, zoom);
        QFETCH(double, yaw);
        QFETCH(double, pitch);
        QFETCH(double, shift);
        MapCamera camera = make_camera(zoom, yaw, pitch);
        camera.shift = shift;
        const QPointF origin = TileKey::at(camera.center, 15).origin();
        const QMatrix4x4 matrix = camera.viewProjection(origin);
        for (const double height : {0., 40 * camera.resolution()}) {
            for (const QPointF p : {QPointF(400, 340), {10, 590}, {790, 400}, {200, pitch > 60 ? 350. : 200.}}) {
                const QPointF ground = *camera.screenToGround(p);
                const QPointF offset = ground - origin;
                const QVector4D clip = matrix * QVector4D(offset.x(), height, -offset.y(), 1);
                const QPointF position(400 + clip.x() / clip.w() * 400, 300 - clip.y() / clip.w() * 300);
                QVERIFY(is_near(position, *camera.groundToScreen(ground, height), 0.05));
                QVERIFY(std::abs(clip.z()) < clip.w());
                if (height == 0) QVERIFY(fuzzy(clip.w() / camera.depth(ground), 1, 1e-4));
            }
        }
        /* the closest and the furthest place that can be seen, along the ground and up from the center */
        for (const auto &[depth, expected] : {std::pair(camera.clipNear(), -1.0), {camera.clipFar(), 1.0}}) {
            const double p = qDegreesToRadians(pitch), y = qDegreesToRadians(yaw);
            const double missing = depth - camera.depth(camera.center);
            const double height = -missing * std::cos(p), ahead = missing * std::sin(p);
            const QPointF offset = camera.center + QPointF(std::sin(y), std::cos(y)) * ahead - origin;
            const QVector4D clip = matrix * QVector4D(offset.x(), height, -offset.y(), 1);
            QVERIFY(fuzzy(clip.z() / clip.w(), expected, 1e-3));
        }
    }

    void cameraLooksInTheRightDirection() {
        MapCamera camera = make_camera(13, 0, 0);
        QCOMPARE(camera.resolution(), 2.0);
        QVERIFY(is_near(*camera.screenToGround({500, 300}) - camera.center, {200, 0}, 1e-6));
        QVERIFY(is_near(*camera.screenToGround({400, 200}) - camera.center, {0, 200}, 1e-6));
        camera.yaw = 90;
        QVERIFY(is_near(*camera.screenToGround({400, 200}) - camera.center, {200, 0}, 1e-6));
        /* the upper part shows what is further away */
        camera = make_camera(13, 0, 50);
        const double up = camera.screenToGround({400, 200})->y() - camera.center.y();
        const double down = camera.center.y() - camera.screenToGround({400, 400})->y();
        QVERIFY(up > down);
        /* and high objects reach up */
        QVERIFY(camera.groundToScreen(camera.center, 50)->y() < 300);
    }

    /** Only what is shown moves to the side. A road that goes up from the middle doesn't lean to where it came from. */
    void viewCanBeBesideTheMiddle() {
        for (const double pitch : {0., 45., 65., 90.}) {
            for (const double shift : {0.25, -0.1}) {
                const MapCamera camera = make_camera(16, 30, pitch);
                MapCamera shifted = camera;
                shifted.shift = shift;
                QCOMPARE(shifted.scenePosition({}), camera.scenePosition({}));
                QCOMPARE(shifted.sceneRotation(), camera.sceneRotation());
                for (const QPointF p : {QPointF(400, 599), {400, 400}, {400, 345}, {100, 500}, {700, 350}}) {
                    const QPointF ground = *camera.screenToGround(p);
                    QCOMPARE(shifted.depth(ground), camera.depth(ground));
                    QVERIFY(is_near(*shifted.groundToScreen(ground), p + QPointF(800 * shift, 0), 1e-4));
                }
            }
        }
    }

    /** The camera doesn't sink into the ground, and the view doesn't jump where it stops to go around the center */
    void raisesTheViewToTheHorizon() {
        const double lowest = make_camera(16, 0, MapCamera::max_orbit).scenePosition({}).y();
        QVERIFY(lowest > 0);
        std::optional<QPointF> previous;
        for (double pitch = 60; pitch <= 90; pitch += 0.5) {
            const MapCamera camera = make_camera(16, 20, pitch);
            QVERIFY(camera.scenePosition({}).y() >= lowest - 1e-3);
            const std::optional<QPointF> position = camera.groundToScreen(camera.center);
            QVERIFY(position && position->y() < 600);
            QVERIFY(!previous || std::abs(position->y() - previous->y()) < 12);
            previous = position;
        }

        /* the horizon is in the middle, there is nothing above it, and what is too far away isn't drawn */
        const MapCamera camera = make_camera(16, 0, 90);
        QVERIFY(!camera.screenToGround({400, 100}));
        QVERIFY(!camera.screenToGround({400, 300}));
        QVERIFY(!camera.screenToGround({400, 305}));
        QVERIFY(camera.screenToGround({400, 340}));
        QVERIFY(std::abs(camera.groundToScreen(camera.center + QPointF(0, 1e7))->y() - 300) < 0.1);
        /* a building as high as the camera reaches the horizon */
        QVERIFY(fuzzy(camera.groundToScreen(camera.center, lowest)->y(), 300, 1e-3));

        for (double pitch : {0., 45., 60., 75., 90.}) {
            const MapCamera tilted = make_camera(16, 0, pitch);
            const QPointF position = tilted.movablePosition({400, 0});
            const std::optional<QPointF> ground = tilted.screenToGround(position);
            QVERIFY(ground);
            QVERIFY(tilted.depth(*ground) <= tilted.distance() * 3.001);
            QCOMPARE(tilted.movablePosition({400, 599}), QPointF(400, 599));
        }
    }

    void movesPlaceToPosition() {
        MapCamera camera = make_camera(15, 40, 45);
        const QPointF place = *camera.screenToGround({100, 500});
        camera.moveTo(place, {700, 350});
        QVERIFY(is_near(*camera.groundToScreen(place), {700, 350}, 1e-4));
    }

    void tileKeysFormATree() {
        const TileKey key = TileKey::at(mercator_from_geo({-10.5, -20.2}), 12);
        QVERIFY(QRectF(key.origin(), QSizeF(key.size(), key.size())).contains(mercator_from_geo({-10.5, -20.2})));
        for (int i = 0; i < 4; i++) {
            QVERIFY(key.child(i).parent() == key);
            QVERIFY(key.contains(key.child(i).child(3)));
            QVERIFY(!key.child(i).contains(key));
        }
        QVERIFY(!key.contains(TileKey{12, key.x + 1, key.y}));
        QCOMPARE(key.size(), 2 * key.child(0).size());
    }

    void selectedTilesCoverTheView_data() {
        QTest::addColumn<double>("shift");
        QTest::newRow("whole window") << 0.;
        QTest::newRow("drawer on the left") << 0.25;
        QTest::newRow("drawer on the right") << -0.25;
    }
    void selectedTilesCoverTheView() {
        QFETCH(double, shift);
        for (double zoom : {3., 9.4, 14.6, 19.}) {
            for (double pitch : {0., 30., 60., 75., 90.}) {
                MapCamera camera = make_camera(zoom, 33, pitch);
                camera.shift = shift;
                const std::vector<TileKey> tiles = select_tiles(camera);
                QVERIFY(!tiles.empty());
                QVERIFY2(tiles.size() <= (pitch > 60 ? 60 : 30), qPrintable(QString::number(tiles.size())));
                QVERIFY(!overlap(tiles));
                /* the first one is the most important one */
                QVERIFY(tiles.front().contains(TileKey::at(camera.center, TileKey::max_lod)));
                const double top = pitch > 80 ? 340 : pitch > 60 ? 240 : 200;
                for (const QPointF p : {QPointF(400, top), {1, 599}, {799, 599}, {1, top}, {799, top}, {400, 450}}) {
                    const TileKey place = TileKey::at(*camera.screenToGround(p), TileKey::max_lod);
                    QVERIFY(std::ranges::any_of(tiles, [&](const TileKey &key) { return key.contains(place); }));
                }
            }
        }
    }

    void tilesAheadAreSelected() {
        for (double pitch : {0., 50.}) {
            const MapCamera camera = make_camera(16.3, 0, pitch);
            const std::vector<TileKey> wanted = select_tiles(camera);
            QVERIFY(select_tiles_ahead(camera, {0, 0}, wanted).empty());
            /* to the east, a view per second */
            const QPointF velocity(camera.resolution() * 800, 0);
            const std::vector<TileKey> ahead = select_tiles_ahead(camera, velocity, wanted);
            QVERIFY(!ahead.empty());
            QVERIFY2(ahead.size() <= wanted.size(), qPrintable(QString::number(ahead.size())));
            for (const TileKey &key : ahead) {
                QVERIFY(std::ranges::find(wanted, key) == wanted.end());
                QVERIFY(key.center().x() > camera.center.x());
            }
            /* what is in view half a second later is known by then */
            MapCamera next = camera;
            next.center += velocity * 0.5;
            for (const TileKey &key : select_tiles(next))
                QVERIFY(std::ranges::find(wanted, key) != wanted.end() || std::ranges::find(ahead, key) != ahead.end());
            /* a jump isn't a movement that goes on */
            QVERIFY(select_tiles_ahead(camera, velocity * 100, wanted).size() <= wanted.size());
        }
    }

    void missingTilesAreReplaced() {
        const TileKey key{12, 5, 7};
        const auto replace = [&](const std::vector<TileKey> &available) {
            return replace_missing_tiles({key, {12, 6, 7}}, [&](const TileKey &k) {
                return std::ranges::find(available, k) != available.end();
            });
        };
        const TileKey other{12, 6, 7};
        const TileKey far_parent = key.parent().parent();
        QVERIFY(far_parent.contains(other));
        QVERIFY(replace({}).empty());
        const std::vector<TileKey> both = replace({key, other});
        QCOMPARE(both.size(), size_t(2));
        QVERIFY(std::ranges::count(both, key) == 1 && std::ranges::count(both, other) == 1);
        /* a tile with less details is used for both */
        QVERIFY(replace({far_parent}) == std::vector{far_parent});
        /* but it must not hide a wanted tile that is there, it is drawn below it */
        QVERIFY(replace({far_parent, other}) == (std::vector{far_parent, other}));
        /* the closest one */
        QVERIFY(replace({far_parent, key.parent()}) == (std::vector{far_parent, key.parent()}));
        QVERIFY(replace({far_parent, key.parent(), other.parent()}) == (std::vector{key.parent(), other.parent()}));
        /* tiles with more details are preferred, they were made for a view that is more like the current one */
        const std::vector<TileKey> with_children =
            replace({far_parent, key.child(0), key.child(1), key.child(2), key.child(3), other});
        QCOMPARE(with_children.size(), size_t(5));
        QVERIFY(!overlap(with_children));
        /* what they don't cover is filled by the one with less details */
        const std::vector<TileKey> with_some_children = replace({far_parent, key.child(0), key.child(3).child(1)});
        QVERIFY(with_some_children == (std::vector{far_parent, key.child(0), key.child(3).child(1)}));
        QCOMPARE(replace({key.child(0)}).size(), size_t(1));
    }

    void meshIsCutAtTheBorder() {
        MeshBuffer mesh(100);
        mesh.setPaint(Qt::red);
        mesh.addRectangle(-50, -50, 50, 50);
        QVERIFY(fuzzy(mesh_area(mesh), 2500, 0.01));
        mesh.addTriangle({200, 200}, {300, 200}, {200, 300});
        QVERIFY(fuzzy(mesh_area(mesh), 2500, 0.01));
        /* the corner of the square is inside of this triangle */
        mesh.addTriangle({50, 50}, {250, 50}, {50, 250});
        QVERIFY(fuzzy(mesh_area(mesh), 5000, 0.01));
        for (const MeshBuffer::Vertex &v : mesh.vertices()) {
            QVERIFY(v.x >= 0 && v.x <= 100 && v.z <= 0 && v.z >= -100);
            QCOMPARE(v.color, float(0xff0000));
        }
        QCOMPARE(mesh.vertexData().size(), qsizetype(mesh.vertices().size_bytes()));
    }

    void ribbonHasItsWidth() {
        MeshBuffer mesh;
        mesh.setPaint(Qt::black, 0.5);
        RibbonBuilder(mesh, {.width = 4, .patternLength = 10})
            .addLine(std::array<std::array<double, 2>, 2>{{{0, 0}, {30, 0}}});
        QVERIFY(fuzzy(mesh_area(mesh), 120, 0.01));
        float end = 0;
        for (const MeshBuffer::Vertex &v : mesh.vertices()) {
            QVERIFY(fuzzy(std::abs(v.z), 2, 1e-5));
            end = std::max(end, v.u);
        }
        QVERIFY(fuzzy(end, 3, 1e-5));

        /* a bend doesn't leave a gap */
        MeshBuffer bend;
        bend.setPaint(Qt::black);
        RibbonBuilder(bend, {.width = 4, .roundSegments = 8})
            .addLine(std::array<std::array<double, 2>, 3>{{{0, 0}, {30, 0}, {30, 30}}});
        QVERIFY(mesh_area(bend) > 240);
        for (const MeshBuffer::Vertex &v : bend.vertices()) QVERIFY(v.x >= -2.001 && v.x <= 32.001);
    }

    void tileHasTheItemsOfTheMap() {
        const std::unique_ptr<TileMeshData> tile = build(16);
        QVERIFY(tile);
        QCOMPARE(tile->items, 3); /* the wood is in another tile */
        QVERIFY(!tile->ground.isEmpty());
        const float size = tile->key.size();
        QVERIFY(tile->ground.min.x() >= 0 && tile->ground.max.x() <= size);
        QVERIFY(tile->ground.min.z() >= -size && tile->ground.max.z() <= 0);

        QVERIFY(!tile->buildings.isEmpty());
        const double height = 30 * mercator_scale(tile->key.center().y());
        QVERIFY2(fuzzy(tile->buildings.max.y(), height, 1), qPrintable(QString::number(tile->buildings.max.y())));

        const auto has_label = [&](const QString &text) {
            return std::ranges::any_of(tile->labels, [&](const TileLabel &l) { return l.text == text && l.line; });
        };
        QVERIFY(has_label("First Street"));
        QVERIFY(has_label("Second Street"));
    }

    void linesAreAsWideInAllTiles() {
        const std::atomic<bool> canceled = false;
        const QPointF place = mercator_from_geo({51.4997, -0.0003});
        /* the area of everything on the ground of a part of the map, without the background */
        const auto drawn_area = [&](int lod, int detail) {
            const TileKey first = TileKey::at(place, 13);
            double ret = 0;
            const int count = 1 << (lod - first.lod);
            for (int x = 0; x < count; x++) {
                for (int y = 0; y < count; y++) {
                    const TileKey key{lod, first.x * count + x, first.y * count + y};
                    const std::unique_ptr<TileMeshData> tile = m_builder->build(key, m_style, canceled, detail);
                    if (!tile) return -1.0;
                    if (tile->detail != detail) return -2.0;
                    ret += mesh_area(tile->ground) - key.size() * key.size();
                }
            }
            return ret;
        };
        /* the same streets, however the map is cut in tiles: tiles far away have a lower level than the camera */
        for (int detail : {15, 17}) {
            const double expected = drawn_area(detail, detail);
            QVERIFY(expected > 0);
            for (int lod = detail - TileBuilder::max_extra_detail; lod <= std::min(detail + 1, 18); lod++) {
                const double area = drawn_area(lod, detail);
                const QString message = QString("order %1 level %2: %3, not %4").arg(detail).arg(lod).arg(area);
                QVERIFY2(fuzzy(area, expected, expected * 0.02), qPrintable(message.arg(expected)));
            }
        }
        /* a layout has other widths for every order: wider in the map if less of it is shown */
        QVERIFY(drawn_area(15, 15) > drawn_area(15, 17) * 1.1);
        /* there is nothing above the highest order of the layouts */
        QCOMPARE(m_builder->build(TileKey::at(place, 18), m_style, canceled, 19)->detail, 18);
    }

    void detailFollowsTheZoom() {
        QCOMPARE(MapTileManager::detailForZoom(16.2, -1), 16);
        QCOMPARE(MapTileManager::detailForZoom(16.7, -1), 17);
        QCOMPARE(MapTileManager::detailForZoom(19, -1), 18);
        /* a zoom between two orders doesn't change it back and forth */
        QCOMPARE(MapTileManager::detailForZoom(16.55, 16), 16);
        QCOMPARE(MapTileManager::detailForZoom(16.45, 17), 17);
        QCOMPARE(MapTileManager::detailForZoom(16.7, 16), 17);
        QCOMPARE(MapTileManager::detailForZoom(16.3, 17), 16);
        QCOMPARE(MapTileManager::detailForZoom(12, 17), 12);
    }

    void buildingsAreFlatFromFarAway() {
        const std::unique_ptr<TileMeshData> tile = build(TileBuilder::min_building_lod - 1);
        QVERIFY(tile);
        QVERIFY(!tile->ground.isEmpty());
        QVERIFY(tile->buildings.isEmpty());
    }

    void canceledTileIsNotBuilt() {
        const std::atomic<bool> canceled = true;
        QVERIFY(!m_builder->build(TileKey::at(mercator_from_geo(map_center), 14), m_style, canceled));
    }

    void threadsBuildTheSameTiles() {
        std::vector<std::unique_ptr<TileMeshData>> expected;
        for (int lod = 12; lod < 18; lod++) expected.push_back(build(lod));
        std::atomic<int> different = 0;
        std::vector<std::thread> threads;
        for (int i = 0; i < 4; i++) {
            threads.emplace_back([&] {
                for (int n = 0; n < 60; n++) {
                    const TileMeshData &other = *expected[n % expected.size()];
                    const std::unique_ptr<TileMeshData> tile = build(other.key.lod);
                    if (tile->ground.vertices != other.ground.vertices || tile->labels.size() != other.labels.size())
                        different++;
                }
            });
        }
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(different.load(), 0);
    }

    void labelsDontOverlap() {
        const MapCamera camera = make_camera(14, 0, 0);
        const auto label = [&](double x, double y, const QString &text, bool line = false) {
            TileLabel ret;
            ret.coordinate = *camera.screenToGround({x, y});
            ret.text = text;
            ret.textSize = 14;
            ret.line = line;
            return ret;
        };
        const std::vector<TileLabel> labels = {label(400, 300, "Important"),    label(405, 304, "Hidden"),
                                               label(400, 400, "Below"),        label(-50, 300, "Outside"),
                                               label(100, 100, "Street", true), label(200, 100, "Street", true),
                                               label(600, 100, "Street", true)};
        std::vector<const TileLabel *> pointers;
        for (const TileLabel &l : labels) pointers.push_back(&l);
        using Selected = std::vector<LabelOverlayController::Selected>;
        QVERIFY(
            LabelOverlayController::selectLabels(pointers, camera, 100) ==
            (Selected{{0, false}, {2, false}, {4, false}, {6, false}}));
        QCOMPARE(LabelOverlayController::selectLabels(pointers, camera, 2).size(), size_t(2));
    }

    void pinsWithoutSpaceForTheirNames_data() {
        QTest::addColumn<PlaceRank>("first");
        QTest::addColumn<PlaceRank>("second");
        QTest::addColumn<int>("distance");     /**< Of the pins, to the right */
        QTest::addColumn<QString>("expected"); /**< Each one is "name", "pin" or "nothing" */
        const PlaceRank important = PlaceRank::Important, usual = PlaceRank::Usual, minor = PlaceRank::Minor;
        QTest::newRow("far away") << important << important << 200 << "name name";
        QTest::newRow("the name hides the other pin") << important << important << 40 << "pin name";
        QTest::newRow("two that aren't important") << usual << usual << 40 << "name nothing";
        QTest::newRow("an important one is first") << important << usual << 40 << "name nothing";
        QTest::newRow("the same place") << important << important << 10 << "name nothing";
        QTest::newRow("no space for the name") << important << important << -60 << "name pin";
        QTest::newRow("a usual one, too") << important << usual << -60 << "name pin";
        QTest::newRow("a bench") << important << minor << -60 << "name nothing";
    }
    /** A symbol tells more than an empty place, but there shouldn't be more of them than somebody can read */
    void pinsWithoutSpaceForTheirNames() {
        QFETCH(PlaceRank, first);
        QFETCH(PlaceRank, second);
        QFETCH(int, distance);
        QFETCH(QString, expected);
        const MapCamera camera = make_camera(14, 0, 0);
        const auto label = [&](double x, PlaceRank rank) {
            TileLabel ret;
            ret.coordinate = *camera.screenToGround({x, 300});
            ret.icon = "pin";
            ret.iconSize = 24;
            ret.name = ret.text = "A long name";
            ret.textSize = 14;
            ret.priority = 700;
            ret.poi = true;
            ret.rank = rank;
            return ret;
        };
        const std::array labels{label(400, first), label(400 + distance, second)};
        QStringList shown{"nothing", "nothing"};
        for (const auto &[i, only_icon] : LabelOverlayController::selectLabels({&labels[0], &labels[1]}, camera, 100))
            shown[i] = only_icon ? "pin" : "name";
        QCOMPARE(shown.join(' '), expected);
    }

    void streetsLeaveSpaceForImportantPins_data() {
        QTest::addColumn<ItemType>("type");
        QTest::addColumn<PlaceRank>("rank");
        QTest::addColumn<int>("priority"); /**< Of the name, which is in the same place */
        QTest::addColumn<int>("limit");
        QTest::addColumn<QStringList>("expected");
        const PlaceRank important = PlaceRank::Important, usual = PlaceRank::Usual;
        const QStringList pin{"pin"}, name{"name"};
        QTest::newRow("petrol station") << ItemType(type_poi_fuel) << important << 201 << 100 << pin;
        QTest::newRow("a town") << ItemType(type_poi_fuel) << important << 74 << 100 << name;
        QTest::newRow("a lake") << ItemType(type_poi_hospital) << important << 500 << 100 << pin;
        QTest::newRow("cafe") << ItemType(type_poi_cafe) << usual << 201 << 100 << name;
        QTest::newRow("car park") << ItemType(type_poi_car_parking) << important << 201 << 100 << name;
        QTest::newRow("only one label") << ItemType(type_poi_fuel) << important << 201 << 1 << pin;
    }
    /** At the levels where petrol stations appear there are names of streets everywhere, and the pins have no names */
    void streetsLeaveSpaceForImportantPins() {
        QFETCH(ItemType, type);
        QFETCH(PlaceRank, rank);
        QFETCH(int, priority);
        QFETCH(int, limit);
        QFETCH(QStringList, expected);
        const MapCamera camera = make_camera(12, 0, 0);
        TileLabel street;
        street.coordinate = *camera.screenToGround({400, 300});
        street.text = "A long name";
        street.textSize = 14;
        street.priority = priority;
        street.line = priority >= 200;
        TileLabel pin;
        pin.coordinate = *camera.screenToGround({410, 300});
        pin.icon = "pin";
        pin.iconSize = 24;
        pin.priority = 1150;
        pin.poi = true;
        pin.type = type;
        pin.rank = rank;
        QStringList shown;
        for (const auto &[i, only_icon] : LabelOverlayController::selectLabels({&street, &pin}, camera, limit))
            shown += i ? "pin" : "name";
        QCOMPARE(shown, expected);
    }

    /** In a large town the map would only have pins otherwise */
    void streetsKeepSomeOfTheirNames() {
        const MapCamera camera = make_camera(12, 0, 0);
        std::vector<TileLabel> labels;
        for (int i = 0; i < 40; i++) {
            TileLabel &street = labels.emplace_back();
            street.coordinate = *camera.screenToGround({100. + 150 * (i % 5), 30. + 70 * (i / 5)});
            street.text = QString("Street %1").arg(i);
            street.textSize = 14;
            street.priority = 201;
            street.line = true;
        }
        for (int i = 0; i < 40; i++) {
            TileLabel &pin = labels.emplace_back();
            pin.coordinate = labels[i].coordinate;
            pin.icon = "pin";
            pin.iconSize = 24;
            pin.priority = 1150;
            pin.poi = true;
            pin.type = type_poi_charging_station;
            pin.rank = PlaceRank::Important;
        }
        std::vector<const TileLabel *> pointers;
        for (const TileLabel &label : labels) pointers.push_back(&label);
        int streets = 0, pins = 0;
        for (const auto &selected : LabelOverlayController::selectLabels(pointers, camera, 100))
            (selected.label < 40 ? streets : pins)++;
        QCOMPARE(streets, 20);
        QCOMPARE(pins, 20);
        QCOMPARE(LabelOverlayController::selectLabels(pointers, camera, 25).size(), size_t(25));
    }

    /** A package has the name of a shop for its address if it is no place that the map knows. It would have no pin. */
    void housesShowTheirNumbers() {
        const auto map = std::make_shared<MemoryMap>();
        const Point2i place = *from_geo(projection_mg, map_center);
        map->add({.type = type_house_number, .points = {place}, .label = "Shoe Shop", .house_number = "21-23"});
        map->add({.type = type_house_number, .points = {{place.x + 50, place.y}}, .label = "Rose Cottage"});
        const std::atomic<bool> canceled = false;
        const std::unique_ptr<TileMeshData> tile =
            TileBuilder({Map(map, MapOptions{})}).build(TileKey::at(QPointF(place.x, place.y), 16), m_style, canceled);
        QStringList texts;
        for (const TileLabel &label : tile->labels) texts += label.text;
        texts.sort();
        QCOMPARE(texts, QStringList({"21-23", "Rose Cottage"}));
    }

    void controllerMovesTheMap() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(15);
        const QPointF place = *controller.camera().screenToGround({200, 200});

        controller.grab({200, 200});
        controller.moveGrabbed({500, 450});
        QVERIFY(is_near(*controller.camera().groundToScreen(place), {500, 450}, 1e-3));

        /* the place below the pointer stays where it is, also during the animation */
        controller.zoomBy(2, {500, 450});
        QVERIFY(controller.animating());
        for (int i = 0; i < 300 && controller.animating(); i++) {
            controller.tick(1 / 60.0);
            QVERIFY(is_near(*controller.camera().groundToScreen(place), {500, 450}, 1e-2));
        }
        QVERIFY(!controller.animating());
        QCOMPARE(controller.zoomLevel(), 17.0);

        controller.transformAt({500, 450}, -1, 30);
        QVERIFY(is_near(*controller.camera().groundToScreen(place), {500, 450}, 1e-2));
        QVERIFY(fuzzy(controller.yaw(), 30, 1e-9));

        controller.setPitch(90);
        QCOMPARE(controller.pitch(), MapCamera::max_pitch);
        for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
        QCOMPARE(controller.currentPitch(), MapCamera::max_pitch);
    }

    void sceneCoordinatesStaySmall() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        for (double lng = -170; lng <= 170; lng += 0.7) {
            controller.setCenter({.lat = 60, .lng = lng});
            controller.setZoomLevel(18);
            const QVector3D position = controller.toScene(controller.camera().center);
            QVERIFY(std::abs(position.x()) <= 65536 && std::abs(position.z()) <= 65536);
        }
    }

    /** What is close to the horizon or above it can't be held, the map would fly away */
    void controllerMovesTheMapBelowTheHorizon() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        controller.changePitch(90);
        QVERIFY(!controller.isOnMap(400, 30));
        QVERIFY(controller.isOnMap(400, 500));
        const double view = controller.camera().distance() * 3;
        const auto moved = [&](const auto &function) {
            const QPointF before = controller.camera().center;
            function();
            const QPointF offset = controller.camera().center - before;
            return std::hypot(offset.x(), offset.y());
        };
        QVERIFY(moved([&] {
                    controller.grab({400, 90});
                    controller.moveGrabbed({400, 550});
                }) < view);
        /* a finger that goes on into the sky */
        QVERIFY(moved([&] {
                    controller.grab({400, 550});
                    controller.moveGrabbed({400, 10});
                }) < view);
        QVERIFY(moved([&] {
                    controller.zoomBy(1, {400, 60});
                    for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
                }) < view);
        QVERIFY(moved([&] { controller.transformAt({400, 40}, -1, 10); }) < view);

        /* a place that is opened isn't shown in the sky, and a far one doesn't count as visible at the horizon */
        const QPoint place = (controller.camera().center + QPointF(0, 90000)).toPoint();
        QVERIFY(!controller.positionOf(place).isValid());
        controller.showAt(place, {400, 200});
        QCOMPARE(controller.pitch(), MapCamera::max_orbit);
        QVERIFY(!controller.animating());
        QVERIFY(is_near(controller.positionOf(place).toPointF(), {400, 200}, 1e-2));
        /* the view stays as it is if the map is at this position */
        controller.changePitch(90);
        controller.showAt(place, {400, 500});
        QCOMPARE(controller.pitch(), MapCamera::max_pitch);
        QVERIFY(is_near(controller.positionOf(place).toPointF(), {400, 500}, 1e-2));

        /* the vehicle can still be seen */
        controller.updateVehicle(map_center, 0, 50);
        controller.setFollowVehicle(true);
        for (int i = 0; i < 1000 && controller.animating(); i++) controller.tick(1 / 60.0);
        const QPointF position = *controller.camera().groundToScreen(controller.vehicleCoordinate());
        QVERIFY(position.y() > 450 && position.y() < 540);
    }

    void zoomingKeepsThePlaceBelowThePointer() {
        for (double pitch : {31., 45., 60.}) {
            MapCameraController controller;
            controller.setViewport({800, 600});
            controller.setCenter(map_center);
            controller.setZoomLevel(15);
            controller.changePitch(pitch);
            const QPointF pointer(300, 20), place = *controller.camera().screenToGround(pointer);
            controller.zoomBy(1, pointer);
            for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
            QVERIFY(is_near(*controller.camera().groundToScreen(place), pointer, 1e-2));
            controller.transformAt(pointer, -0.5, 10);
            QVERIFY(is_near(*controller.camera().groundToScreen(place), pointer, 1e-2));
        }
    }

    /** It doesn't send its position any more, and would leave the view at the lower edge */
    void parkedVehicleStaysInViewWhileTheMapIsTilted() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(16);
        controller.updateVehicle(map_center, 0, 0);
        controller.setFollowVehicle(true);
        for (const double step : {15., -15.}) {
            for (int n = 0; n < 6; n++) {
                controller.changePitch(step);
                for (int i = 0; i < 1000 && controller.animating(); i++) controller.tick(1 / 60.0);
                QVERIFY(!controller.animating());
                const QPointF position = *controller.camera().groundToScreen(controller.vehicleCoordinate());
                QVERIFY(position.y() >= 299 && position.y() < 540);
            }
        }
    }

    void controllerFollowsTheVehicle() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(16);
        controller.updateVehicle(map_center, 0, 50);
        controller.setFollowVehicle(true);
        controller.setOrientation(-1);
        controller.changePitch(45);
        const auto settle = [&] {
            for (int i = 0; i < 1000 && controller.animating(); i++) controller.tick(1 / 60.0);
        };
        settle();
        /* close enough to have been driven there */
        const GeoCoord next{.lat = map_center.lat, .lng = 0.001};
        controller.updateVehicle(next, 90, 0);
        settle();
        QVERIFY(!controller.animating());
        const std::optional<QPointF> position = controller.camera().groundToScreen(mercator_from_geo(next));
        QVERIFY(position);
        QVERIFY(fuzzy(position->x(), 400, 0.5));
        QVERIFY2(position->y() > 350 && position->y() < 500, "there is more space ahead of the vehicle");
        QVERIFY(fuzzy(controller.yaw(), 90, 0.1));

        controller.setCenter(map_center);
        QVERIFY(!controller.followVehicle());
    }

    void vehicleIsBesideTheDrawer_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<double>("pitch");
        QTest::addColumn<int>("orientation");
        for (const double speed : {0., 50., 120.}) {
            QTest::addRow("tilted, %.0f km/h", speed) << speed << 45. << -1;
            QTest::addRow("flat, %.0f km/h", speed) << speed << 0. << -1;
            QTest::addRow("north is up, %.0f km/h", speed) << speed << 0. << 0;
        }
    }
    /** Only the place on the screen changes, and it glides there. The road ahead is above the vehicle. */
    void vehicleIsBesideTheDrawer() {
        QFETCH(double, speed);
        QFETCH(double, pitch);
        QFETCH(int, orientation);
        TestCamera controller;
        controller.setViewport({1024, 600});
        controller.setPitch(pitch);
        controller.setOrientation(orientation);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        GeoCoord place = map_center;
        double seconds = 0;
        int fixes = 0;
        const auto position = [&] { return *controller.camera().groundToScreen(controller.vehicleCoordinate()); };
        const auto frame = [&] {
            if (seconds >= fixes) {
                controller.updateVehicle(place, 0, speed);
                place.lat += speed / 3.6 / 111195;
                fixes++;
            }
            seconds += 1 / 60.;
            controller.tick(1 / 60.);
        };
        for (int i = 0; i < 1200; i++) frame();
        const MapCamera usual = controller.camera();
        const QPointF middle = position();
        QVERIFY(is_near(middle, {512, middle.y()}, 0.01));

        const QRectF search(512, 0, 512, 600), menu(0, 0, 512, 600);
        struct Step {
            QRectF free;
            int frames;
            double x; /**< Where it is then, less than 0 if it is still on the way */
        };
        /* the last ones are closed or opened again half way, and one of them replaces the other one */
        double last = middle.x(), step = 0, last_step = 0, jerk = 0;
        for (const Step &next : std::initializer_list<Step>{
                 {search, 60, 768},
                 {{}, 60, 512},
                 {menu, 60, 256},
                 {{}, 7, -1},
                 {menu, 5, -1},
                 {{}, 60, 512},
                 {search, 6, -1},
                 {{}, 60, 512},
                 {menu, 60, 256},
                 {search, 60, 768},
                 {{}, 60, 512}}) {
            controller.setFreeArea(next.free);
            QVERIFY(controller.animating());
            for (int i = 0; i < next.frames; i++) {
                frame();
                const QPointF now = position();
                step = std::max(step, std::abs(now.x() - last));
                jerk = std::max(jerk, std::abs(now.x() - last - last_step));
                last_step = now.x() - last;
                last = now.x();
                QVERIFY(fuzzy(now.y(), middle.y(), 0.5));
                /* what is ahead isn't covered either */
                const double up = controller.yaw() * M_PI / 180, way = 100 * controller.resolution();
                const QPointF ahead = controller.vehicleCoordinate() + QPointF(std::sin(up), std::cos(up)) * way;
                QVERIFY(fuzzy(controller.camera().groundToScreen(ahead)->x(), now.x(), 0.01));
                QVERIFY(fuzzy(controller.zoomLevel(), usual.zoom, 0.01));
                QVERIFY(fuzzy(controller.currentPitch(), usual.pitch, 0.1));
                QVERIFY(std::abs(std::remainder(controller.yaw() - usual.yaw, 360)) < 0.01);
            }
            if (next.x >= 0) QVERIFY2(fuzzy(last, next.x, 0.1), qPrintable(QString::number(last)));
        }
        const QString values = QString("%1 pixels per frame, %2 more than before").arg(step).arg(jerk);
        QVERIFY2(step < 45 && jerk < 25, qPrintable(values));

        /* the drawer covers everything, or there is hardly any space beside it */
        for (const QRectF &free : {QRectF(1024, 0, 0, 600), {924, 0, 100, 600}}) {
            controller.setFreeArea(free);
            frame();
            QCOMPARE(controller.viewShift(), 0.);
            QVERIFY(fuzzy(position().x(), 512, 0.01));
        }
    }

    /** Nothing is drawn as long as nothing changes, also with an open drawer */
    void parkedVehicleRestsBesideADrawer() {
        TestCamera controller;
        controller.setViewport({800, 480});
        controller.updateVehicle(map_center, 0, 0);
        controller.setFollowVehicle(true);
        const auto settle = [&] {
            int frames = 0;
            for (; frames < 1000 && controller.animating(); frames++) controller.tick(1 / 60.);
            return frames;
        };
        settle();
        const QPointF center = controller.camera().center;
        QSignalSpy changes(&controller, SIGNAL(cameraChanged()));
        for (const QRectF &free : {QRectF(400, 0, 400, 480), QRectF()}) {
            controller.setFreeArea(free);
            const int frames = settle();
            QVERIFY2(frames > 15 && frames < 60, qPrintable(QString::number(frames)));
            QCOMPARE(controller.viewShift(), free.isEmpty() ? 0 : 0.25);
            /* the same place, so that no tiles are loaded in advance for it */
            QVERIFY(is_near(controller.camera().center, center, 1e-3));
            changes.clear();
            controller.updateVehicle(map_center, 0, 0);
            settle();
            controller.setFreeArea(free);
            QVERIFY(!controller.animating());
            QCOMPARE(changes.size(), 0);
        }
        /* the picture in which the drawer opens needs a long time */
        controller.setFreeArea({400, 0, 400, 480});
        controller.tick(0.25);
        QVERIFY2(controller.viewShift() < 0.05, qPrintable(QString::number(controller.viewShift())));
        settle();
        /* another size of the window */
        controller.setViewport({1024, 600});
        controller.setFreeArea({512, 0, 512, 600});
        settle();
        QCOMPARE(controller.viewShift(), 0.25);
        QVERIFY(is_near(*controller.camera().groundToScreen(controller.vehicleCoordinate()), {768, 300}, 0.01));
    }

    /** Nobody wants a map to move that was moved by hand. What is chosen there is where it is shown. */
    void drawerDoesNotMoveAFreeMap() {
        TestCamera controller;
        controller.setViewport({1024, 600});
        controller.updateVehicle(map_center, 0, 0);
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        QVERIFY(settle());
        const MapCamera usual = controller.camera();
        const QRectF beside(512, 0, 512, 600);

        controller.grab({500, 400});
        controller.moveGrabbed({600, 450});
        QVERIFY(settle());
        const MapCamera moved = controller.camera();
        controller.setFreeArea(beside);
        QVERIFY(!controller.animating());
        QCOMPARE(controller.camera(), moved);
        /* it goes back to where the vehicle belongs now */
        controller.returnToVehicle();
        QVERIFY(settle());
        QCOMPARE(controller.viewShift(), 0.25);
        const QPointF vehicle = *controller.camera().groundToScreen(controller.vehicleCoordinate());
        QVERIFY(is_near(vehicle, *usual.groundToScreen(controller.vehicleCoordinate()) + QPointF(256, 0), 0.1));

        /* what is touched is what is shown there */
        for (const QPointF p : {vehicle, QPointF(900, 550), {600, 200}}) {
            const QPointF place = controller.coordinateAt(p.x(), p.y());
            QVERIFY(is_near(controller.positionOf(place.toPoint()).toPointF(), p, 12));
            QVERIFY(is_near(*controller.camera().screenToGround(p), place, 1));
        }
        /* buttons and gestures for the zoom don't move the vehicle */
        const double zoom = controller.zoomLevel();
        controller.zoomIn(2);
        QVERIFY(settle());
        QCOMPARE(controller.zoomLevel(), zoom + 1);
        controller.transformAt({700, 300}, -0.5, 0);
        QVERIFY(settle());
        QCOMPARE(controller.zoomLevel(), zoom + 0.5);
        QVERIFY(is_near(*controller.camera().groundToScreen(controller.vehicleCoordinate()), vehicle, 0.1));
        /* a place stays below the pointer, also while the view goes back to the middle after that */
        controller.grab({900, 400});
        const QPointF place = *controller.camera().screenToGround({900, 400});
        for (int i = 1; i <= 20; i++) {
            const QPointF pointer = QPointF(900, 400) + QPointF(-10, 3) * i;
            controller.tick(1 / 60.);
            controller.moveGrabbed(pointer);
            QVERIFY(is_near(*controller.camera().groundToScreen(place), pointer, 0.01));
        }
        QVERIFY(settle());
        QCOMPARE(controller.viewShift(), 0.);
        QVERIFY(is_near(*controller.camera().groundToScreen(place), {700, 460}, 0.01));

        /* a place from the search is shown at once where it has to be */
        controller.setFollowVehicle(true);
        QVERIFY(settle());
        QCOMPARE(controller.viewShift(), 0.25);
        controller.showAt(mercator_from_geo(map_center).toPoint(), {300, 200});
        QCOMPARE(controller.viewShift(), 0.);
        const QPoint shown = mercator_from_geo(map_center).toPoint();
        QVERIFY(is_near(controller.positionOf(shown).toPointF(), {300, 200}, 0.1));
        /* the vehicle is there at once */
        controller.setFollowVehicle(true);
        controller.centerOnPosition();
        QCOMPARE(controller.viewShift(), 0.25);
        QCOMPARE(controller.camera().groundToScreen(controller.vehicleCoordinate())->x(), 768.);

        /* the overview has its own place for the routes */
        const QRectF route(360, 0, 560, 600), area(mercator_from_geo(map_center), QSizeF(4000, 2000));
        controller.setFreeArea(route);
        controller.zoomToRoute();
        controller.zoomToArea(area);
        QCOMPARE(controller.viewShift(), 0.);
        QVERIFY(settle());
        QVERIFY(is_near(*controller.camera().groundToScreen(area.center()), route.center(), 0.5));
        QCOMPARE(controller.viewShift(), 0.);
        controller.setFreeArea({});
        controller.returnToVehicle();
        QVERIFY(settle());
        QVERIFY(is_near(controller.camera().center, usual.center, 0.01));
        QVERIFY(fuzzy(controller.zoomLevel(), usual.zoom, 0.01));
        QCOMPARE(controller.viewShift(), 0.);
    }

    /** The window can get the space for a drawer while it is open, and the program tells both in any order */
    void parkedVehicleRestsBesideADrawerInAnotherWindow_data() {
        QTest::addColumn<bool>("size_first");
        QTest::newRow("size first") << true;
        QTest::newRow("free area first") << false;
    }
    void parkedVehicleRestsBesideADrawerInAnotherWindow() {
        QFETCH(bool, size_first);
        TestCamera controller;
        controller.setViewport({480, 800});
        controller.setPitch(45);
        controller.updateVehicle(map_center, 0, 0);
        controller.setFollowVehicle(true);
        const auto shows_vehicle_at = [&](QSizeF size, QRectF free, QPointF place) {
            if (size_first) controller.setViewport(size);
            controller.setFreeArea(free);
            if (!size_first) controller.setViewport(size);
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            const QPointF vehicle = *controller.camera().groundToScreen(controller.vehicleCoordinate());
            if (is_near(vehicle, place, 0.1) && !controller.animating()) return true;
            qWarning() << vehicle << "instead of" << place;
            return false;
        };
        /* there is hardly any space beside the drawer at first */
        QVERIFY(shows_vehicle_at({480, 800}, {432, 0, 48, 800}, {240, 550}));
        QVERIFY(shows_vehicle_at({800, 480}, {400, 0, 400, 480}, {600, 330}));
        QVERIFY(shows_vehicle_at({480, 800}, {432, 0, 48, 800}, {240, 550}));
        QVERIFY(shows_vehicle_at({1400, 480}, {0, 0, 700, 480}, {350, 330}));
    }

    void overviewEndsWithTheRightZoom_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<bool>("starts");
        QTest::addColumn<bool>("area_first");
        for (const double speed : {0., 50.}) {
            for (const bool starts : {false, true}) {
                for (const bool area_first : {false, true}) {
                    QTest::addRow(
                        "%s at %.0f km/h, %s first", starts ? "start" : "close", speed, area_first ? "area" : "vehicle")
                        << speed << starts << area_first;
                }
            }
        }
    }
    /** The panel beside the routes closes when the map goes back to the vehicle. It doesn't matter for a junction ahead
     * any more, and what is told first doesn't either. */
    void overviewEndsWithTheRightZoom() {
        QFETCH(double, speed);
        QFETCH(bool, starts);
        QFETCH(bool, area_first);
        TestCamera controller;
        controller.setViewport({800, 480});
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        const QPointF start = mercator_from_geo(map_center).toPoint();
        const double meter = mercator_scale(start.y());
        const Point2i first{qRound(start.x()), qRound(start.y() + 90 * meter)};
        const Point2i second{qRound(start.x() + 40 * meter), first.y};
        const Point2i end{second.x, qRound(first.y + 900 * meter)};
        const auto run = [&](int frames) {
            for (int i = 0; i < frames; i++) {
                /* it doesn't get closer, so that the zoom always has to be the same */
                if (i % 6 == 0) {
                    controller.updateVehicle(
                        {.valid = true,
                         .position = {.lng = map_center.lng, .lat = map_center.lat},
                         .speed = speed,
                         .time = controller.now(),
                         .ahead = {first, second, end},
                         .progress = RouteProgress{.route = 1, .remainingDistance = 1030},
                         .maneuvers = {
                             {.position = first, .remainingDistance = 940, .announceDistance = 400},
                             {.position = second, .remainingDistance = 900, .announceDistance = 400}}});
                }
                controller.tick(1 / 60.);
            }
        };
        controller.setCoveredTop(100);
        run(1200);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Approach);
        const double usual = controller.zoomLevel();

        controller.setFreeArea({350, 0, 375, 480});
        controller.setCoveredTop(0);
        controller.zoomToRoute();
        controller.zoomToArea({start, QSizeF(4000, 2000)});
        run(60);
        QVERIFY(controller.zoomLevel() < usual - 1);
        if (area_first) controller.setFreeArea({});
        controller.setFollowVehicle(true);
        controller.setFreeArea({});
        controller.setCoveredTop(100);
        if (starts) controller.centerOnPosition();
        run(121); /* the longest way back */
        QVERIFY2(
            fuzzy(controller.zoomLevel(), usual, 0.01),
            qPrintable(QString("%1 instead of %2").arg(controller.zoomLevel()).arg(usual)));
        QCOMPARE(controller.viewShift(), 0.);
    }

    void dragBeginsWhileTheDrawerCloses_data() {
        QTest::addColumn<QPointF>("position");
        QTest::addColumn<double>("pitch");
        for (const double pitch : {0., 45., 60.}) {
            for (const QPointF p : {QPointF(700, 540), {300, 250}}) {
                QTest::addRow("%.0f, %.0f with pitch %.0f", p.x(), p.y(), pitch) << p << pitch;
            }
        }
    }
    /** The view still goes back to the middle then, but not away from the finger */
    void dragBeginsWhileTheDrawerCloses() {
        QFETCH(QPointF, position);
        QFETCH(double, pitch);
        const auto closing = [&](TestCamera &controller) {
            controller.setViewport({1024, 600});
            controller.updateVehicle(map_center, 0, 0);
            controller.setPitch(pitch);
            controller.setFollowVehicle(true);
            controller.setFreeArea({512, 0, 512, 600});
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            QCOMPARE(controller.viewShift(), 0.25);
            controller.setFreeArea({});
            for (int i = 0; i < 3; i++) controller.tick(1 / 60.);
        };
        const auto rests = [](TestCamera &controller, QPointF ground, QPointF place) {
            for (int i = 0; i < 1200 && controller.animating(); i++) {
                controller.tick(1 / 60.);
                if (!is_near(*controller.camera().groundToScreen(ground), place, 0.01)) return false;
            }
            return !controller.animating() && controller.viewShift() == 0;
        };
        TestCamera dragged;
        closing(dragged);
        QPointF ground = *dragged.camera().screenToGround(position);
        dragged.grab(position);
        for (int i = 1; i <= 3; i++) {
            const QPointF pointer = position + QPointF(8, -5) * i;
            dragged.moveGrabbed(pointer);
            dragged.tick(1 / 60.);
            QVERIFY(is_near(*dragged.camera().groundToScreen(ground), pointer, 0.01));
        }
        QVERIFY(dragged.viewShift() > 0.01);
        QVERIFY(rests(dragged, ground, position + QPointF(24, -15)));

        /* two fingers */
        TestCamera rotated;
        closing(rotated);
        ground = *rotated.camera().screenToGround(position);
        rotated.transformAt(position, 0.1, 5);
        QVERIFY(rotated.viewShift() > 0.01);
        QVERIFY(rests(rotated, ground, position));
    }

    /** The frames are prepared at irregular times, but they are shown at regular ones */
    void vehicleDoesNotJerk() {
        MapCameraController controller;
        double now = 1000;
        controller.setClock([&] {
            return VehicleMotion::Time(
                std::chrono::duration_cast<VehicleMotion::Time::duration>(std::chrono::duration<double>(now)));
        });
        controller.updateVehicle(map_center, 0, 108);
        const QPointF start = controller.vehicleCoordinate();
        const double speed = 30 * mercator_scale(start.y()), interval = 1 / 60.0;
        QPointF before = start;
        for (int frame = 1; frame < 110; frame++) {
            now = 1000 + (frame + (frame % 3 - 1) * 0.3) * interval;
            controller.tick(interval);
            const QPointF place = controller.vehicleCoordinate();
            if (frame > 40) {
                const double step = (place.y() - before.y()) / (speed * interval);
                QVERIFY2(step > 0.8 && step < 1.2, qPrintable(QString("%1: %2").arg(frame).arg(step)));
                QVERIFY(fuzzy(place.y() - start.y(), speed * frame * interval, speed * interval));
            }
            before = place;
        }
        /* it doesn't get ahead of the time if a frame is prepared again */
        const QPointF place = controller.vehicleCoordinate();
        for (int i = 0; i < 5; i++) controller.tick(0);
        QCOMPARE(controller.vehicleCoordinate(), place);
        /* some frames were left out, it is at the right place at once */
        now += 0.15;
        controller.tick(interval);
        QVERIFY(fuzzy(controller.vehicleCoordinate().y() - start.y(), speed * (now - 1000), 0.01));
    }

    /** It still sends its position each second, but nothing has to be drawn for that */
    void parkedVehicleDoesNotMoveAnything() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(16);
        controller.changePitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        QSignalSpy vehicle_spy(&controller, SIGNAL(vehicleChanged()));
        const GeoCoord place{.lat = map_center.lat + 0.0003, .lng = map_center.lng + 0.0007};
        const auto settle = [&] {
            for (int i = 0; i < 1000 && controller.animating(); i++) controller.tick(1 / 60.0);
        };
        controller.updateVehicle(map_center, 0, 30);
        QCOMPARE(vehicle_spy.size(), 1);
        settle();
        controller.updateVehicle(place, 33.3, 0);
        settle();
        QCOMPARE(controller.vehicleCoordinate(), mercator_from_geo(place));
        QCOMPARE(controller.vehicleHeading(), 33.3);

        vehicle_spy.clear();
        QSignalSpy camera_spy(&controller, SIGNAL(cameraChanged()));
        for (int i = 0; i < 10; i++) {
            controller.updateVehicle(place, 33.3, 0);
            QVERIFY(!controller.animating());
        }
        QCOMPARE(vehicle_spy.size(), 0);
        QCOMPARE(camera_spy.size(), 0);

        /* it stays at its place on the screen if the size of the view changes */
        controller.setViewport({600, 800});
        controller.updateVehicle(place, 33.3, 0);
        settle();
        const std::optional<QPointF> position = controller.camera().groundToScreen(controller.vehicleCoordinate());
        QVERIFY(position && fuzzy(position->x(), 300, 0.5) && position->y() > 450);

        controller.updateVehicle(map_center, 33.3, 30);
        QVERIFY(controller.animating());
    }

    void automaticZoomIgnoresTheNoiseOfTheSpeed() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(17);
        GeoCoord place = map_center;
        controller.updateVehicle(place, 90, 0);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        /* a position per second, like the demo vehicle: its speed is another one each time */
        double lowest = 0, highest = 0, fastest = 0;
        const auto drive = [&](double speed, int seconds) {
            for (int i = 0; i < seconds; i++) {
                place.lng += 0.0001;
                controller.updateVehicle(place, 90, speed + (i % 2 ? 5 : -5));
                if (i == seconds / 2) lowest = highest = controller.zoomLevel();
                for (int frame = 0; frame < 60; frame++) {
                    const double before = controller.zoomLevel();
                    controller.tick(1 / 60.0);
                    fastest = std::max(fastest, std::abs(controller.zoomLevel() - before) * 60);
                    lowest = std::min(lowest, controller.zoomLevel());
                    highest = std::max(highest, controller.zoomLevel());
                }
            }
        };
        drive(40, 40);
        /* the second half of the time, it had to get there first */
        QVERIFY2(highest - lowest < 0.01, qPrintable(QString("%1 to %2").arg(lowest).arg(highest)));
        QVERIFY(fuzzy(controller.zoomLevel(), CameraDirector::viewForSpeed(40).zoom, 0.25));

        /* it does follow the speed, without a jump of the view */
        drive(100, 40);
        QVERIFY2(highest - lowest < 0.01, qPrintable(QString("%1 to %2").arg(lowest).arg(highest)));
        QVERIFY(fuzzy(controller.zoomLevel(), CameraDirector::viewForSpeed(100).zoom, 0.25));
        QVERIFY2(fastest < 1, qPrintable(QString::number(fastest)));

        /* what the user asks for is done at once, and it stays */
        const double before = controller.zoomLevel();
        controller.zoomIn(2);
        for (int frame = 0; frame < 30; frame++) controller.tick(1 / 60.0);
        QVERIFY2(controller.zoomLevel() > before + 0.9, qPrintable(QString::number(controller.zoomLevel() - before)));
        QVERIFY(controller.autoZoom() && controller.isAway() && controller.followVehicle());
        drive(40, 40);
        QVERIFY(fuzzy(controller.zoomLevel(), before + 1, 0.01));
        /* the automatic zoom was only paused, unless the user wants to keep this one */
        fastest = 0;
        controller.returnToVehicle();
        QVERIFY(controller.followVehicle() && !controller.isAway());
        drive(40, 10);
        QVERIFY(fuzzy(controller.zoomLevel(), CameraDirector::viewForSpeed(40).zoom, 0.25));
        QVERIFY2(fastest < 4, qPrintable(QString::number(fastest)));
        controller.zoomBy(-1, {400, 300});
        controller.setAutoZoom(false);
        QVERIFY(!controller.isAway());
        drive(40, 10);
        const double own = controller.zoomLevel();
        controller.transformAt({400, 300}, -1, 0);
        QVERIFY(!controller.autoZoom() && !controller.isAway());
        controller.returnToVehicle();
        drive(100, 40);
        QVERIFY(fuzzy(controller.zoomLevel(), own - 1, 0.01));
    }

    void speedDecidesThePitchUnlessTheUserDoes() {
        TestCamera controller;
        controller.setViewport({800, 600});
        GeoCoord place = map_center;
        /* everything has settled at the end */
        const auto drive = [&](double speed) {
            for (int i = 0; i < 60; i++) {
                place.lat += speed / 3.6 / 111320;
                controller.updateVehicle(place, 0, speed);
                for (int frame = 0; frame < 20; frame++) controller.tick(1 / 20.0);
            }
        };
        const auto vehicle_row = [&] {
            return controller.camera().groundToScreen(controller.vehicleCoordinate())->y() / 600;
        };
        const auto shows = [&](double speed, double pitch) {
            const bool ret = fuzzy(controller.zoomLevel(), CameraDirector::viewForSpeed(speed).zoom, 0.01) &&
                             fuzzy(controller.currentPitch(), pitch, 0.1);
            if (!ret) qWarning() << controller.zoomLevel() << controller.currentPitch();
            return ret;
        };
        /* like the start of the navigation */
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Cruise);
        drive(20);
        QVERIFY(shows(20, 45));
        const double city_row = vehicle_row();
        QSignalSpy settings(&controller, SIGNAL(settingsChanged()));
        drive(120);
        QVERIFY(shows(120, 65));
        QCOMPARE_GT(vehicle_row(), city_row + 0.05);
        /* this is what was asked for, the buttons don't change with each frame */
        QCOMPARE(controller.pitch(), 45.);
        QCOMPARE(settings.size(), 0);

        /* a map that was moved stays as it is */
        controller.grab({400, 400});
        controller.moveGrabbed({450, 450});
        QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
        drive(20);
        QVERIFY(shows(120, 65));
        /* zooming there isn't for the time after it */
        controller.zoomIn(2);
        QVERIFY(controller.autoZoom());
        controller.setFollowVehicle(true);
        controller.centerOnPosition();
        drive(20);
        QVERIFY(shows(25, 45));
        controller.zoomToArea({0, 0, 50000, 50000});
        QCOMPARE(controller.mode(), CameraDirector::Mode::Overview);
        QVERIFY(!controller.followVehicle());
        controller.moveGrabbed({460, 460});
        QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
        controller.setFollowVehicle(true);

        /* the 2D map stays flat, but there is more space ahead */
        controller.setPitch(0);
        drive(20);
        QVERIFY(shows(25, 0));
        QVERIFY(fuzzy(vehicle_row(), 0.5, 0.01));
        drive(120);
        QVERIFY(shows(120, 0));
        QVERIFY(fuzzy(vehicle_row(), 0.7, 0.01));
        /* it is there at once after looking at another place */
        controller.grab({400, 400});
        controller.moveGrabbed({450, 450});
        drive(120);
        controller.setFollowVehicle(true);
        controller.centerOnPosition();
        QVERIFY(fuzzy(vehicle_row(), 0.7, 0.01));
        /* that isn't at the top if north is */
        controller.setOrientation(0);
        drive(120);
        QVERIFY(fuzzy(vehicle_row(), 0.5, 0.01));
        controller.setOrientation(-1);

        /* tilted by hand */
        controller.changePitch(30);
        drive(120);
        QVERIFY(shows(120, 30));
        QCOMPARE(controller.pitch(), 30.);
        /* the button brings the automatic pitch back */
        controller.setPitch(0);
        controller.setPitch(45);
        drive(120);
        QVERIFY(shows(120, 65));

        /* a gesture that only rotates doesn't tilt it */
        controller.changeYaw(20);
        controller.changePitch(0);
        controller.returnToVehicle();
        drive(20);
        QVERIFY(shows(25, 45));
        drive(120);

        /* nothing changes with a zoom of the user */
        controller.zoomBy(0.5, {400, 300});
        drive(20);
        QVERIFY(fuzzy(controller.zoomLevel(), 14.5, 0.01) && fuzzy(controller.currentPitch(), 65, 0.1));
        controller.setAutoZoom(true);
        drive(20);
        QVERIFY(shows(25, 45));
    }

    /** The camera goes back calmly, and everything is like before */
    void returnsToTheVehicle_data() {
        QTest::addColumn<QPointF>("pan"); /**< In pixels */
        QTest::addColumn<double>("zoom");
        QTest::addColumn<double>("rotation");
        QTest::addColumn<bool>("auto_zoom");
        QTest::addColumn<double>("heading"); /**< Of the vehicle on the way back, it is 0 before */
        QTest::addColumn<bool>("at_once");
        QTest::newRow("moved") << QPointF(300, 200) << 0. << 0. << true << 0. << false;
        QTest::newRow("moved, M") << QPointF(300, 200) << 0. << 0. << false << 0. << false;
        QTest::newRow("rotated") << QPointF(0, 0) << 0. << 170. << true << 0. << false;
        QTest::newRow("rotated while the vehicle turns") << QPointF(0, 0) << 0. << 170. << true << 40. << false;
        QTest::newRow("everything") << QPointF(-400, 300) << -2. << 60. << true << 10. << false;
        QTest::newRow("everything, M") << QPointF(-400, -300) << 1.5 << -60. << false << 10. << false;
        QTest::newRow("far away") << QPointF(3000, 0) << 0. << 0. << true << 0. << true;
        QTest::newRow("the whole country") << QPointF(100, 0) << -6. << 0. << true << 0. << true;
    }
    void returnsToTheVehicle() {
        QFETCH(QPointF, pan);
        QFETCH(double, zoom);
        QFETCH(double, rotation);
        QFETCH(bool, auto_zoom);
        QFETCH(double, heading);
        QFETCH(bool, at_once);
        TestCamera controller;
        controller.setViewport({1280, 720});
        GeoCoord place = map_center;
        const double speed = 50;
        const auto drive = [&](double seconds, double direction, const auto &each_frame) {
            for (int frame = 0; frame < seconds * 60; frame++) {
                if (frame % 60 == 0) {
                    place.lat += speed / 3.6 / 111320;
                    controller.updateVehicle(place, direction, speed);
                }
                controller.tick(1 / 60.);
                each_frame();
            }
        };
        const auto nothing = [] {};
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(auto_zoom);
        drive(40, 0, nothing);
        const MapCamera before = controller.camera();
        const auto vehicle_position = [&] {
            return controller.camera().groundToScreen(controller.vehicleCoordinate()).value_or(QPointF(-1e4, -1e4));
        };
        const QPointF usual = vehicle_position();

        QVERIFY(!controller.isAway());
        for (int i = 1; i <= 10; i++) {
            /* only so much of the map can be moved at once */
            if (!pan.isNull()) {
                controller.grab({640, 360});
                controller.moveGrabbed(QPointF(640, 360) + pan / 10);
            }
            if (rotation != 0) controller.changeYaw(rotation / 10);
        }
        if (zoom != 0) controller.transformAt({640, 360}, zoom, 0);
        controller.changePitch(-10);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
        QVERIFY(controller.isAway());
        QCOMPARE(controller.autoZoom(), auto_zoom);
        const MapCamera moved = controller.camera();
        drive(3, 0, nothing);
        QCOMPARE(controller.camera(), moved);

        QPointF last = vehicle_position();
        double last_yaw = moved.yaw, last_zoom = moved.zoom, step = 0, turn = 0, levels = 0, time = 0;
        controller.returnToVehicle();
        QVERIFY(controller.followVehicle() && !controller.isAway());
        QCOMPARE(controller.orientation(), -1);
        QCOMPARE(controller.pitch(), 45.);
        const auto is_there = [&] {
            const MapCamera &camera = controller.camera();
            return is_near(vehicle_position(), usual, 1) && fuzzy(camera.zoom, before.zoom, 0.05) &&
                   fuzzy(camera.pitch, before.pitch, 0.5) &&
                   std::abs(std::remainder(camera.yaw - controller.vehicleHeading(), 360)) < 0.5;
        };
        drive(4, heading, [&] {
            const QPointF position = vehicle_position(), way = position - last;
            step = std::max(step, std::hypot(way.x(), way.y()));
            turn = std::max(turn, std::abs(std::remainder(controller.camera().yaw - last_yaw, 360)));
            levels = std::max(levels, std::abs(controller.camera().zoom - last_zoom));
            last = position;
            last_yaw = controller.camera().yaw;
            last_zoom = controller.camera().zoom;
            if (!is_there()) time += 1 / 60.;
        });
        QVERIFY(is_there());
        if (at_once) {
            QVERIFY2(time < 0.1, qPrintable(QString::number(time)));
        }
        else {
            const QString values = QString("%1 pixels, %2 degrees, %3 levels, %4 s").arg(step).arg(turn).arg(levels);
            QVERIFY2(time > 0.7 && time < 2.1, qPrintable(values.arg(time)));
            QVERIFY2(step < 40 && turn < 6 && levels < 0.06, qPrintable(values.arg(time)));
        }
    }

    /** Without a receiver, or before it has found the position */
    void returnsWithoutAPosition() {
        TestCamera controller;
        controller.setViewport({1280, 720});
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        for (const int orientation : {0, -1}) {
            for (const bool auto_zoom : {false, true}) {
                controller.setPitch(45);
                controller.setOrientation(orientation);
                controller.setFollowVehicle(true);
                controller.setAutoZoom(auto_zoom);
                QVERIFY(settle());
                const MapCamera before = controller.camera();
                controller.changeYaw(60);
                controller.changePitch(-30);
                controller.zoomOut(4);
                QVERIFY(settle());
                controller.returnToVehicle();
                QVERIFY(!controller.isAway());
                QVERIFY(settle());
                QCOMPARE(controller.orientation(), orientation);
                QCOMPARE(controller.yaw(), before.yaw);
                QCOMPARE(controller.currentPitch(), 45.);
                QCOMPARE(controller.zoomLevel(), before.zoom);
            }
        }
    }

    /** The route is shown from above, and the pitch is the one from before when the vehicle is followed again */
    void overviewIsFlatOnlyForItsTime() {
        TestCamera controller;
        controller.setViewport({1280, 720});
        controller.updateVehicle(map_center, 0, 0);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        const auto look = [&] {
            controller.zoomToRoute();
            controller.zoomToArea({0, 0, 50000, 50000});
            QVERIFY(settle());
            QCOMPARE(controller.mode(), CameraDirector::Mode::Overview);
            QCOMPARE(controller.currentPitch(), 0.);
            QCOMPARE(controller.pitch(), 0.);
        };
        controller.setPitch(45);
        for (const double by_hand : {0., -25.}) {
            controller.changePitch(by_hand);
            QVERIFY(settle());
            for (const bool moves_first : {false, true}) {
                if (moves_first) {
                    controller.grab({640, 360});
                    controller.moveGrabbed({340, 260});
                    controller.changePitch(10);
                }
                look();
                look();
                controller.returnToVehicle();
                QVERIFY(settle());
                QCOMPARE(controller.pitch(), 45 + by_hand);
                QCOMPARE(controller.currentPitch(), 45 + by_hand);
            }
        }
        /* a pitch that was set by hand doesn't depend on the speed */
        controller.updateVehicle(map_center, 0, 120);
        controller.tick(1);
        QCOMPARE(controller.currentPitch(), 20.);
    }

    /** The user looks at something, that isn't disturbed. But the way back leads to where the new one begins. */
    void newRouteDoesNotEndFreeMode() {
        TestCamera controller;
        controller.setViewport({1280, 720});
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        const QPointF start = mercator_from_geo(map_center).toPoint();
        const double meter = mercator_scale(start.y());
        const Point2i corner{qRound(start.x()), qRound(start.y() + 100 * meter)};
        const Point2i end{qRound(start.x() + 1000 * meter), corner.y};
        const auto update = [&](uint64_t route) {
            NavitVehicleState state{
                .valid = true,
                .position = {.lng = map_center.lng, .lat = map_center.lat},
                .speed = 0,
                .time = controller.now(),
                .ahead = {corner, end}};
            if (route) {
                state.progress = RouteProgress{.route = route, .remainingDistance = 1100};
                state.maneuvers = {{.position = corner, .remainingDistance = 1000, .announceDistance = 400}};
            }
            controller.updateVehicle(state);
        };
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        update(0);
        QVERIFY(settle());
        QCOMPARE(controller.mode(), CameraDirector::Mode::Cruise);
        controller.grab({640, 360});
        controller.moveGrabbed({340, 260});
        const MapCamera moved = controller.camera();
        for (const uint64_t route : {1, 2}) {
            update(route);
            for (int i = 0; i < 60; i++) controller.tick(1 / 60.);
            QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
            QCOMPARE(controller.camera(), moved);
        }
        controller.returnToVehicle();
        QVERIFY(settle());
        QCOMPARE(controller.mode(), CameraDirector::Mode::Approach);
        QVERIFY(is_near(*controller.camera().groundToScreen(controller.vehicleCoordinate()), {640, 495}, 1));
    }

    /** What the user does goes first, and what was set meanwhile is kept */
    void returningCanBeInterrupted() {
        TestCamera controller;
        controller.setViewport({1280, 720});
        controller.updateVehicle(map_center, 0, 0);
        controller.setPitch(45);
        controller.setOrientation(-1);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        const auto move_away = [&] {
            controller.grab({640, 360});
            controller.moveGrabbed({340, 260});
        };
        const auto fly_half_way = [&] {
            move_away();
            controller.zoomOut(4);
            settle();
            controller.returnToVehicle();
            for (int i = 0; i < 30; i++) controller.tick(1 / 60.);
        };
        QVERIFY(settle());
        const MapCamera usual = controller.camera();

        /* the map stays below the finger, and it is a new way back afterwards */
        fly_half_way();
        const MapCamera half_way = controller.camera();
        QVERIFY(half_way.zoom < usual.zoom - 0.2);
        move_away();
        QVERIFY(controller.isAway());
        QVERIFY(settle());
        QCOMPARE(controller.zoomLevel(), half_way.zoom);
        controller.returnToVehicle();
        QVERIFY(settle());
        QVERIFY(fuzzy(controller.zoomLevel(), usual.zoom, 0.01));

        /* it still goes to the vehicle if the user only zooms */
        fly_half_way();
        controller.zoomIn(2);
        QVERIFY(controller.followVehicle() && controller.isAway());
        QVERIFY(settle());
        QVERIFY(fuzzy(controller.zoomLevel(), usual.zoom + 1, 0.01));
        QVERIFY(is_near(*controller.camera().groundToScreen(controller.vehicleCoordinate()), {640, 495}, 1));
        controller.returnToVehicle();

        /* the buttons are for all of the time, gestures aren't */
        move_away();
        controller.setPitch(0);
        controller.changeYaw(50);
        controller.changePitch(20);
        controller.returnToVehicle();
        QVERIFY(settle());
        QCOMPARE(controller.pitch(), 0.);
        QCOMPARE(controller.currentPitch(), 0.);
        move_away();
        controller.setAutoZoom(false);
        controller.zoomOut(8);
        controller.returnToVehicle();
        QVERIFY(settle());
        QVERIFY(!controller.autoZoom());
        QVERIFY(fuzzy(controller.zoomLevel(), usual.zoom, 0.01));
        /* another direction than the one of the vehicle can be up */
        controller.setOrientation(0);
        controller.updateVehicle(map_center, 90, 0);
        controller.transformAt({640, 360}, 0, 30);
        QCOMPARE(controller.orientation(), 30);
        controller.returnToVehicle();
        QVERIFY(settle());
        QCOMPARE(controller.orientation(), 0);
        QCOMPARE(controller.yaw(), 0.);
    }

    /** One position per second on a straight road with a turn, as the core sends them */
    void cameraComesCloserBeforeAManeuver_data() {
        QTest::addColumn<QSizeF>("viewport");
        QTest::addColumn<double>("pitch");
        QTest::addColumn<int>("orientation");
        QTest::newRow("tilted") << QSizeF(1280, 720) << 45. << -1;
        QTest::newRow("small") << QSizeF(800, 480) << 45. << -1;
        QTest::newRow("flat") << QSizeF(1280, 720) << 0. << -1;
        QTest::newRow("north is up") << QSizeF(1280, 720) << 0. << 0;
    }
    void cameraComesCloserBeforeAManeuver() {
        QFETCH(QSizeF, viewport);
        QFETCH(double, pitch);
        QFETCH(int, orientation);
        const QPointF start = mercator_from_geo(map_center).toPoint();
        const double meter = mercator_scale(start.y()), covered = 90, turn = 1500, length = 3000;
        const Point2i corner{qRound(start.x()), qRound(start.y() + turn * meter)};
        const Point2i end{qRound(start.x() + (length - turn) * meter), corner.y};
        TestCamera controller;
        controller.setViewport(viewport);
        controller.setCoveredTop(covered);
        controller.setPitch(pitch);
        controller.setOrientation(orientation);
        controller.setFollowVehicle(true);
        controller.setAutoZoom(true);
        uint64_t route = 1;
        const auto state = [&](double distance, double speed) {
            const bool turned = distance > turn;
            const QPointF p =
                turned ? QPointF(corner.x + (distance - turn) * meter, corner.y) : start + QPointF(0, distance * meter);
            const GeoCoord geo = geo_from_mercator(p);
            NavitVehicleState ret{
                .valid = true,
                .position = {.lng = geo.lng, .lat = geo.lat},
                .direction = turned ? 90. : 0.,
                .speed = speed,
                .time = controller.now(),
                .ahead = turned ? PointList{end} : PointList{corner, end}};
            if (route) {
                ret.progress = RouteProgress{.route = route, .remainingDistance = qRound(length - distance)};
                ret.maneuvers = {
                    {.position = corner, .remainingDistance = qRound(length - turn), .announceDistance = 400},
                    {.position = end, .remainingDistance = 0, .announceDistance = 400}};
            }
            return ret;
        };
        double distance = 0, fastest = 0, jerk = 0, change = 0, lowest = 20;
        QSignalSpy settings(&controller, SIGNAL(settingsChanged()));
        /** With 60 frames per second */
        const auto drive = [&](double to, double speed) {
            for (; distance < to; distance += speed / 3.6) {
                controller.updateVehicle(state(distance, speed));
                for (int i = 0; i < 60; i++) {
                    const double before = controller.zoomLevel();
                    controller.tick(1 / 60.);
                    const double next = (controller.zoomLevel() - before) * 60;
                    fastest = std::max(fastest, std::abs(next));
                    jerk = std::max(jerk, std::abs(next - change));
                    change = next;
                    lowest = std::min(lowest, controller.zoomLevel());
                }
            }
        };
        const auto is_visible = [&] {
            const std::optional<QPointF> p = controller.camera().groundToScreen({double(corner.x), double(corner.y)});
            return p && p->y() > covered && QRectF(QPointF(), viewport).contains(*p);
        };
        drive(turn - 420, 72);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Cruise);
        const double cruise = controller.zoomLevel();
        fastest = jerk = change = 0;
        lowest = cruise;
        drive(turn - 200, 72);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Approach);
        QVERIFY(controller.followVehicle());
        /* the same way with another number */
        route = 2;
        drive(turn - 120, 60);
        route = 0;
        drive(turn - 100, 50);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Approach);
        route = 3;
        drive(turn - 70, 40);
        for (; distance < turn - 5; distance += 25 / 3.6) {
            QVERIFY2(is_visible(), qPrintable(QString::number(distance)));
            drive(distance + 1, 25);
        }
        const double close = controller.zoomLevel();
        QVERIFY2(close >= cruise - 0.01, qPrintable(QString("%1 %2").arg(cruise).arg(close)));
        if (pitch > 0) QCOMPARE_GT(close, cruise + 0.3);
        QCOMPARE_GE(lowest, cruise - 0.01);
        /* there is nothing to be seen of the single positions, a difference of 0.002 levels is skipped at once */
        QCOMPARE_LT(fastest, 0.4);
        QCOMPARE_LT(jerk, 0.002 * 60);
        QCOMPARE(settings.size(), 0);

        /* a parked vehicle doesn't draw anything, but it has to fit again after a change */
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        for (int i = 0; i < 5; i++) controller.updateVehicle(state(distance, 0));
        QVERIFY(settle());
        controller.updateVehicle(state(distance, 0));
        QVERIFY(settle());
        QVERIFY(!controller.animating());
        const double parked = controller.zoomLevel();
        controller.setCoveredTop(viewport.height() * 0.6);
        QVERIFY(controller.animating());
        QVERIFY(settle());
        if (pitch > 0) QCOMPARE_LT(controller.zoomLevel(), parked - 0.1);
        controller.setCoveredTop(covered);
        QVERIFY(settle());
        QVERIFY(fuzzy(controller.zoomLevel(), parked, 0.01));

        /* after looking at another place, everything is right at once */
        controller.grab({400, 200});
        controller.moveGrabbed({450, 250});
        QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
        controller.setFollowVehicle(true);
        controller.centerOnPosition();
        QCOMPARE(controller.mode(), CameraDirector::Mode::Approach);
        QVERIFY(settle());
        QVERIFY(fuzzy(controller.zoomLevel(), parked, 0.01));

        /* the zoom of the user stays */
        controller.zoomIn(2);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Cruise);
        QVERIFY(settle());
        const double own = controller.zoomLevel();
        controller.updateVehicle(state(distance, 0));
        QVERIFY(settle());
        QCOMPARE(controller.zoomLevel(), own);
    }

    void routeIsShown() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        MapRoute route;
        route.setCamera(&controller);
        QVERIFY(route.isEmpty() && !route.ribbon());

        const QPointF start(1000, 2000);
        route.setPaths(
            {{start, start + QPointF(5000, 0), start + QPointF(5000, 5000)},
             {{9000, 9000}},
             {{8000, 8000}, {9000, 8500}}});
        QVERIFY(!route.isEmpty() && route.ribbon());
        /* a single point can't be drawn */
        QCOMPARE(visible_corners(*route.ribbon()).size(), size_t((3 * 2 + 2) * 3));

        controller.zoomToRoute();
        for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
        for (const QPointF &p : {start, QPointF(9000, 8500)}) {
            const std::optional<QPointF> position = controller.camera().groundToScreen(p);
            QVERIFY(position && QRectF(0, 0, 800, 600).contains(*position));
        }
        route.setPaths({});
        QVERIFY(route.isEmpty() && !route.ribbon());
        route.setPaths({{start, start}});
        QVERIFY(route.isEmpty());
    }

    /** A part of the route is a range of indices */
    void ribbonIsInTheOrderOfTheRoute() {
        const std::vector<RoutePath> paths = {{{1000, 2000}, {6000, 2000}, {6000, 7000}}, {{8000, 8000}, {9000, 8500}}};
        const RouteRibbon ribbon(paths);
        const auto *vertices = reinterpret_cast<const RouteRibbon::Vertex *>(ribbon.vertices.constData());
        const auto *indices = reinterpret_cast<const quint32 *>(ribbon.indices.constData());
        QCOMPARE(ribbon.parts.size(), size_t(1));
        /* three segments and one bend */
        QCOMPARE(ribbon.vertices.size(), qsizetype((3 * 4 + 4) * sizeof(RouteRibbon::Vertex)));
        QCOMPARE(ribbon.indices.size(), qsizetype((3 * 2 + 2) * 3 * sizeof(quint32)));
        QCOMPARE(ribbon.parts[0].firstIndex, 0u);
        QCOMPARE(ribbon.parts[0].indexCount, 24u);
        const auto has_only = [&](int first_triangle, int count, std::initializer_list<QPointF> points) {
            for (int i = first_triangle * 3; i < (first_triangle + count) * 3; i++) {
                const RouteRibbon::Vertex &v = vertices[indices[i]];
                const QPointF p = ribbon.parts[0].origin + QPointF(v.x, -v.z);
                if (std::ranges::find(points, p) == points.end()) return false;
            }
            return true;
        };
        QVERIFY(has_only(0, 2, {paths[0][0], paths[0][1]}));
        QVERIFY(has_only(2, 2, {paths[0][1]}));
        QVERIFY(has_only(4, 2, {paths[0][1], paths[0][2]}));
        QVERIFY(has_only(6, 2, {paths[1][0], paths[1][1]}));
        QVERIFY(RouteRibbon({}).parts.empty());
        QCOMPARE(RouteRibbon({}).startAt({}).firstIndex, 0u);

        /* the second line begins after the bend */
        const RouteRibbon::Start start = ribbon.startAt({0, 1, {6000, 3000}});
        QCOMPARE(start.firstIndex, 12u);
        QCOMPARE(start.coordinate, QPointF(6000, 3000));
        QCOMPARE(start.direction, QPointF(0, 1));
        /* there is no line at the end of a path, and the next path isn't shortened by a place that isn't on it */
        QCOMPARE(ribbon.startAt({0, 2, {6000, 7000}}), (RouteRibbon::Start{.firstIndex = 18}));
        QCOMPARE(ribbon.startAt({1, 0, {8000, 8000}}).firstIndex, 18u);
        QCOMPARE(ribbon.startAt({1, 1, {9000, 8500}}).firstIndex, 24u);
        QCOMPARE(ribbon.startAt({2, 0, {}}).firstIndex, 24u);
    }

    /** What is left of it is the same as a ribbon of what is still ahead */
    void ribbonStartsAtTheVehicle() {
        /* With a gap, points that are there twice, and segments without a line. The end is in another part. The line
         * after the gap leads towards the end of the one before it. */
        const std::vector<PointList> segments = {
            {{1000, 2000}, {1500, 2000}, {1500, 2000}, {1500, 2700}},
            {{1500, 2700}, {1500, 2700}},
            {},
            {{1500, 2700}, {900, 2900}, {900, 2900}},
            {{5000, 5000}},
            {{7000, 5000}, {6900, 4900}, {200000, 90000}},
            {{200000, 90000}, {200000, 91000}, {199000, 91000}},
        };
        RouteResult route;
        for (const PointList &coords : segments) route.segments.push_back({.coords = coords});
        const RouteLines lines(route);
        const RouteRibbon ribbon(lines.paths);
        QCOMPARE(ribbon.parts.size(), size_t(2));
        int places = 0;
        for (size_t segment = 0; segment < segments.size(); segment++) {
            const PointList &coords = segments[segment];
            for (size_t point = 0; point + 1 < coords.size(); point++) {
                const Point2i p = coords[point], q = coords[point + 1];
                for (const int part : {0, 3, 7}) {
                    const RouteProgress progress{
                        .segment = segment,
                        .point = point,
                        .position = {p.x + (q.x - p.x) / 10 * part, p.y + (q.y - p.y) / 10 * part}};
                    std::vector<RoutePath> ahead;
                    for (const PointList &line : route.geometryAhead(progress)) {
                        ahead.emplace_back();
                        for (const Point2i &c : line) ahead.back().emplace_back(c.x, c.y);
                    }
                    const auto expected = visible_corners(RouteRibbon(ahead));
                    const auto corners = visible_corners(ribbon, ribbon.startAt(lines.placeOf(progress)));
                    const QString place = QString("%1 %2 %3").arg(segment).arg(point).arg(part);
                    QVERIFY2(!expected.empty() && corners.size() == expected.size(), qPrintable(place));
                    for (size_t i = 0; i < corners.size(); i++) {
                        QVERIFY2(is_near(corners[i].first, expected[i].first, 0.02), qPrintable(place));
                        QVERIFY2(is_near(corners[i].second, expected[i].second, 0.02), qPrintable(place));
                    }
                    places++;
                }
            }
        }
        QCOMPARE(places, 3 * 10);
        const RouteProgress end{.segment = 6, .point = 1, .position = {199000, 91000}};
        const auto corners = visible_corners(ribbon, ribbon.startAt(lines.placeOf(end)));
        QVERIFY(std::ranges::all_of(corners, [](const auto &c) { return is_near(c.first, {199000, 91000}, 0.02); }));
        QVERIFY(RouteLines(RouteResult()).paths.empty());
    }

    /** The vehicle that is shown is ahead of its last position in most cases */
    void routeBeginsAtTheVehicleThatIsShown() {
        const QPointF start = mercator_from_geo(map_center).toPoint();
        /* around a block and back on the same street, over a bridge across the way before, and a gap */
        const std::vector<RoutePath> paths = {
            {start, start + QPointF(0, 300), start + QPointF(200, 300), start + QPointF(200, 100),
             start + QPointF(200, 300), start + QPointF(400, 300), start + QPointF(400, 50),
             start + QPointF(-1000, 50)},
            {start + QPointF(-1100, 50), start + QPointF(-3000, 50)}};
        const RouteLines lines(paths);
        const auto progress_after = [&](double distance) {
            for (size_t path = 0;; path++) {
                for (size_t i = 0; i + 1 < paths[path].size(); i++) {
                    const QPointF line = paths[path][i + 1] - paths[path][i];
                    const double length = std::hypot(line.x(), line.y());
                    if (distance < length) {
                        const QPoint p = (paths[path][i] + line * (distance / length)).toPoint();
                        return RouteProgress{.segment = path, .point = i, .position = {p.x(), p.y()}};
                    }
                    distance -= length;
                }
            }
        };
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(16);
        controller.setFollowVehicle(true);
        const auto state = [&](const RouteProgress &progress, double speed) {
            const GeoCoord geo = geo_from_mercator(QPointF(progress.position.x, progress.position.y));
            NavitVehicleState ret{
                .valid = true, .position = {.lng = geo.lng, .lat = geo.lat}, .speed = speed, .time = controller.now()};
            for (size_t path = progress.segment; path < paths.size(); path++) {
                for (size_t i = path == progress.segment ? progress.point + 1 : 0; i < paths[path].size(); i++) {
                    const QPoint p = paths[path][i].toPoint();
                    ret.ahead.push_back({p.x(), p.y()});
                }
            }
            ret.progress = progress;
            return ret;
        };
        MapRoute route;
        route.setCamera(&controller);
        route.setPaths(paths);
        QCOMPARE(route.start(), RouteRibbon::Start());
        const std::shared_ptr<const RouteRibbon> ribbon = route.ribbon();
        QSignalSpy built(&route, SIGNAL(routeChanged())), moved(&route, SIGNAL(startChanged()));

        const double step = 35, speed = step / mercator_scale(start.y()) * 3.6;
        quint32 last_index = 0;
        int frames = 0;
        for (double distance = 10; distance < 2350; distance += step) {
            const RouteProgress progress = progress_after(distance);
            /* the core sends both, but not at the same time */
            const bool route_first = int(distance) % 2;
            if (route_first) route.setProgress(lines.placeOf(progress));
            /* sometimes it is further than expected, or not as far */
            controller.updateVehicle(state(progress, speed * (int(distance) % 3 ? 1.1 : 0.8)));
            if (!route_first) route.setProgress(lines.placeOf(progress));
            for (int i = 0; i < 20; i++) {
                controller.tick(1 / 20.0);
                const QPointF vehicle = controller.vehicleCoordinate(), shown = route.start().coordinate;
                if (vehicle.x() < start.x() - 1000) continue; /* the gap */
                QVERIFY2(
                    is_near(vehicle, shown, 1),
                    qPrintable(QString("%1, frame %2: %3")
                                   .arg(distance)
                                   .arg(i)
                                   .arg(std::hypot(vehicle.x() - shown.x(), vehicle.y() - shown.y()))));
                QVERIFY(route.start().firstIndex >= last_index);
                last_index = route.start().firstIndex;
                frames++;
            }
            QVERIFY(is_near(route.start().coordinate, controller.vehicleCoordinate(), 1));
        }
        /* that is all that has changed */
        QCOMPARE(built.size(), 0);
        QCOMPARE(route.ribbon(), ribbon);
        QVERIFY(moved.size() > frames / 2);
        /* the next line begins behind the gap, it isn't shortened there */
        const auto start_at = [&](double distance) {
            controller.updateVehicle(state(progress_after(distance), 0));
            return route.start();
        };
        const double gap = 300 + 200 + 200 + 200 + 200 + 250 + 1400;

        /* a vehicle that didn't drive there is shown there at once */
        const RouteRibbon::Start far = start_at(gap + 1500);
        QCOMPARE(far.coordinate, start + QPointF(-2600, 50));
        QCOMPARE(far, ribbon->startAt({1, 0, far.coordinate}));

        /* It has left the route, which begins where that was. The other position isn't on it any more. */
        const RouteProgress left = progress_after(20);
        NavitVehicleState off = state(left, 0);
        off.progress.reset();
        off.ahead.clear();
        controller.updateVehicle(off);
        route.setProgress(lines.placeOf(left));
        QCOMPARE(route.start().coordinate, start + QPointF(0, 20));
        /* the vehicle is already on a route that isn't there yet */
        off.progress = progress_after(60);
        off.progress->route = 5;
        controller.updateVehicle(off);
        QCOMPARE(route.start().coordinate, start + QPointF(0, 20));
        /* without a vehicle there is only the position */
        route.setCamera(nullptr);
        route.setPaths(paths, lines.placeOf(progress_after(40)));
        QCOMPARE(route.start().coordinate, start + QPointF(0, 40));
    }

    /** Without tracking the positions stay as far beside the route as the receiver is wrong */
    void routeBeginsBesideAVehicleWithoutAStreet_data() {
        QTest::addColumn<double>("side");
        for (const double side : {0, 4, 8, 15, -15, 25}) QTest::addRow("%d m", int(side)) << side;
    }
    void routeBeginsBesideAVehicleWithoutAStreet() {
        QFETCH(double, side);
        const QPointF origin = mercator_from_geo(map_center);
        const double scale = mercator_scale(origin.y()), speed = 14;
        const auto on_map = [&](double x, double y) {
            const QPoint p = (origin + QPointF(x, y) * scale).toPoint();
            return Point2i{p.x(), p.y()};
        };
        RouteResult result;
        result.number = 1;
        result.segments.push_back({.coords = {on_map(0, 0), on_map(0, 700), on_map(900, 700)}, .length = 1600});
        result.finalize();
        const auto shared = std::make_shared<const RouteResult>(result);
        const auto lines = std::make_shared<const RouteLines>(result);
        RouteFollower follower(std::make_shared<const RouteLocator>(shared), {.point = on_map(side, 0)});

        TestCamera controller;
        controller.setViewport({800, 600});
        MapRoute route;
        route.setCamera(&controller);
        route.setLines(lines, lines->placeOf(follower.progress()));
        for (int second = 0; second < 90; second++) {
            const double distance = speed * second;
            const bool turned = distance > 700;
            const Point2i position = on_map((turned ? distance - 700 : 0) + side, turned ? 700 : distance);
            const double direction = turned ? 90 : 0;
            follower.update({.point = position, .heading = int(direction)});
            const RouteState state{shared, follower.progress(), RouteStatus::Done};
            const WayAhead way = find_way_ahead(position, direction, speed * 3.6, &state, nullptr, {});
            const GeoCoord geo = to_geo(projection_mg, position);
            route.setProgress(lines->placeOf(state.progress));
            controller.updateVehicle(NavitVehicleState{
                .valid = true,
                .position = {.lng = geo.lng, .lat = geo.lat},
                .direction = direction,
                .speed = speed * 3.6,
                .time = controller.now(),
                .ahead = way.line,
                .progress = way.progress,
                .lead = way.lead});
            for (int frame = 0; frame < 20; frame++) {
                controller.tick(1 / 20.0);
                /* the error is beside the first street, and along the second one */
                if (std::abs(distance - 700) < 60 + std::abs(side)) continue;
                const QPointF gap = (controller.vehicleCoordinate() - route.start().coordinate) / scale;
                QVERIFY2(
                    is_near(gap, turned ? QPointF(0, 0) : QPointF(side, 0), 1),
                    qPrintable(QString("%1 s, frame %2: %3, %4").arg(second).arg(frame).arg(gap.x()).arg(gap.y())));
            }
        }
    }

    /** All of the route means what is still ahead */
    void routeAreaIsAhead() {
        MapRoute route;
        const RoutePath path = {{1000, 2000}, {6000, 2000}, {6000, 7000}};
        route.setPaths({path});
        QVERIFY(route.routeArea().contains(QPointF(1000, 2000)));
        route.setProgress({0, 0, {4000, 2000}});
        QVERIFY(!route.routeArea().contains(QPointF(3990, 2000)));
        QVERIFY(route.routeArea().contains(QPointF(4000, 2000)) && route.routeArea().contains(QPointF(6000, 7000)));
        route.setProgress({0, 1, {6000, 5000}});
        QCOMPARE(route.routeArea(), QRectF(6000, 5000, 1, 2001));
    }

    /** The lines of a file are shown instead of the other routes, and the map shows all of them */
    void previewIsShownInsteadOfTheOthers() {
        MapRoute route;
        const RoutePath path = {{1000, 2000}, {6000, 2000}};
        const RoutePath line = {{20000, 3000}, {25000, 4000}};
        route.setPaths({path});
        route.setOthers({{{{{1000, 2000}, {3000, 9000}, {6000, 2000}}}, RouteLines({path})}});
        QSignalSpy spy(&route, SIGNAL(othersChanged()));
        route.setPreview({{{line}, RouteLines()}});
        QCOMPARE(spy.size(), 1);
        QCOMPARE(route.others().size(), 1);
        QCOMPARE(visible_corners(*route.others()[0].ribbon, route.others()[0].start).empty(), false);
        QCOMPARE(route.routeArea(), QRectF(20000, 3000, 5001, 1001));
        QVERIFY(!route.isEmpty()); /* the driver is still on his way */
        route.setPreview({});
        QVERIFY(route.others().empty());
        QCOMPARE(route.routeArea(), QRectF(1000, 2000, 5001, 1));
    }

    /** The driver chooses between them, so that all of them have to be visible */
    void otherRoutesAreShownFromTheirFork() {
        const RoutePath path = {{1000, 2000}, {6000, 2000}, {6000, 7000}};
        MapRoute route;
        route.setPaths({path});
        const RouteLines current({path});
        const std::vector<OtherRoute> others = {
            {{{{1000, 2000}, {6000, 2000}, {9000, 2000}, {6000, 7000}}}, current},
            /* the other way round, and the beginning isn't the same */
            {{{{1000, 2000}, {1000, 7000}, {6000, 7000}}}, current},
            {{{{500, 1000}, {6000, 7000}}}, current},
        };
        QCOMPARE(others[0].area, QRectF(6000, 2000, 3001, 5001));
        QCOMPARE(others[1].area, QRectF(1000, 2000, 5001, 5001));
        /* nothing is drawn before the fork: two corners at each point of a line */
        const auto left_of = [&](double x) {
            return std::ranges::count_if(visible_corners(*others[0].ribbon, others[0].start), [&](const auto &corner) {
                return corner.first.x() < x;
            });
        };
        QCOMPARE(left_of(5999), 0);
        QVERIFY(left_of(9001) > 0);
        QCOMPARE(others[2].start.firstIndex, 0u);

        QSignalSpy spy(&route, SIGNAL(othersChanged()));
        route.setOthers(others);
        QVERIFY(route.others().empty());
        QCOMPARE(spy.size(), 0);
        QCOMPARE(route.routeArea().right(), 6001.);
        route.setShowOthers(true);
        QCOMPARE(route.others().size(), others.size());
        QCOMPARE(spy.size(), 1);
        QCOMPARE(route.routeArea().right(), 9001.);

        /* a route to another destination isn't one of those that can be chosen, but the driver uses it until then */
        route.setOthers({});
        route.setEnds({{20000, 0}, {22000, 0}}, true);
        QVERIFY(route.isEmpty());
        QCOMPARE(route.routeArea(), QRectF(19800, -200, 2400, 400));
        route.setShowOthers(false);
        QVERIFY(!route.isEmpty());
    }

    /** What covers a part of the map doesn't cover the route. Nothing jumps if another one is calculated. */
    void overviewStaysOnTheRoute() {
        TestCamera controller;
        controller.setViewport({800, 480});
        controller.setCenter(map_center);
        controller.setYaw(30);
        MapRoute route;
        route.setShowOthers(true);
        route.setCamera(&controller);
        const RoutePath path = {{1000, 2000}, {6000, 2000}, {6000, 7000}};
        const auto shows = [&](const RoutePath &points, const QRectF &part) {
            return std::ranges::all_of(points, [&](const QPointF &p) {
                const std::optional<QPointF> position = controller.camera().groundToScreen(p);
                return position && part.contains(*position);
            });
        };
        const auto settle = [&] {
            for (int i = 0; i < 1200 && controller.animating(); i++) controller.tick(1 / 60.);
            return !controller.animating();
        };
        route.setPaths({path});
        const QRectF beside(360, 0, 440, 480);
        controller.setFreeArea(beside);
        controller.zoomToRoute();
        QVERIFY(settle());
        QVERIFY(shows(path, beside));
        QCOMPARE(controller.yaw(), 0.);

        /* another one that needs more space, the camera moves there step by step */
        const RoutePath other = {{1000, 2000}, {1000, -20000}, {30000, -20000}, {6000, 7000}};
        route.setOthers({{{other}, RouteLines({path})}});
        QVERIFY(!shows(other, beside));
        const QPointF first = *controller.camera().groundToScreen(path[1]);
        QPointF last = first;
        double longest = 0;
        for (int i = 0; i < 1200 && controller.animating(); i++) {
            controller.tick(1 / 60.);
            const QPointF position = *controller.camera().groundToScreen(path[1]);
            longest = std::max(longest, QLineF(last, position).length());
            last = position;
        }
        QVERIFY(!controller.animating());
        QVERIFY(QLineF(first, last).length() > 200);
        QVERIFY(longest < QLineF(first, last).length() / 3);
        QVERIFY(shows(other, beside) && shows(path, beside));

        /* the panel is below the map in the other orientation */
        controller.setViewport({480, 800});
        controller.setFreeArea({0, 0, 480, 400});
        QVERIFY(settle());
        QVERIFY(shows(other, {0, 0, 480, 400}));

        /* the user looks at something */
        const double zoom = controller.camera().zoom;
        controller.zoomIn(2);
        QCOMPARE(controller.mode(), CameraDirector::Mode::Free);
        QVERIFY(settle());
        QCOMPARE(controller.camera().zoom, zoom + 1);
        const QPointF center = controller.camera().center;
        route.setOthers({});
        QVERIFY(settle());
        QCOMPARE(controller.camera().center, center);
    }

    /** The graphics hardware only has 24 bits for a position */
    void longRouteIsExactAtItsEnd() {
        RoutePath path;
        for (int i = 0; i <= 5000; i++) path.emplace_back(-300000.3 + i * 300.1, 6000000.7 + i * 200.3);
        const RouteRibbon ribbon({path});
        const auto *vertices = reinterpret_cast<const RouteRibbon::Vertex *>(ribbon.vertices.constData());
        const auto *indices = reinterpret_cast<const quint32 *>(ribbon.indices.constData());
        QVERIFY(ribbon.parts.size() > 10 && ribbon.parts.size() < 50);
        size_t point = 0;
        quint32 next_index = 0;
        for (const RouteRibbon::Part &part : ribbon.parts) {
            QCOMPARE(part.firstIndex, next_index);
            next_index += part.indexCount;
            for (quint32 i = part.firstIndex; i < next_index; i++) {
                const RouteRibbon::Vertex &v = vertices[indices[i]];
                const QPointF p = part.origin + QPointF(v.x, -v.z);
                while (point + 1 < path.size() && !is_near(p, path[point], 1)) {
                    if (point > 0 && is_near(p, path[point - 1], 1)) break;
                    point++;
                }
                const QPointF expected = is_near(p, path[point], 1) ? path[point] : path[point - 1];
                QVERIFY2(is_near(p, expected, 0.01), qPrintable(QString("%1 %2").arg(p.x()).arg(p.y())));
            }
        }
        QCOMPARE(point, path.size() - 1);
        QCOMPARE(next_index, quint32(ribbon.indices.size() / sizeof(quint32)));
    }

#ifdef HAVE_QUICK3D
    void geometryIsMadeOfTheRibbon() {
        MapRoute route;
        RouteGeometry geometry;
        geometry.setRoute(&route);
        QVERIFY(geometry.vertexData().isEmpty());
        /* more than one part */
        const QPointF start(1000, 2000);
        route.setPaths({{ start, {200000, 2000}, {200000, 90000} }});
        QCOMPARE(route.ribbon()->parts.size(), size_t(2));
        QCOMPARE(geometry.origin(), start);
        QCOMPARE(geometry.indexData(), route.ribbon()->indices);
        QCOMPARE(geometry.vertexData().size(), qsizetype((2 * 4 + 4) * 6 * sizeof(float)));
        /* the last corner */
        const auto *last = reinterpret_cast<const float *>(geometry.vertexData().constData()) + 11 * 6;
        QCOMPARE(QVector3D(last[0], last[1], last[2]), QVector3D(199000, 0, -88000));
        QCOMPARE(QVector3D(last[3], last[4], last[5]), QVector3D(1, 0, 0));
        QVERIFY(geometry.boundsMax().x() >= 199000 && geometry.boundsMin().z() <= -88000);

        /* what the vehicle has driven isn't part of it */
        const QByteArray all = geometry.vertexData();
        route.setProgress({0, 1, {200000, 50000}});
        QCOMPARE(geometry.indexData().size(), qsizetype(6 * sizeof(quint32)));
        for (int i = 0; i < 6; i++) {
            const quint32 index = reinterpret_cast<const quint32 *>(geometry.indexData().constData())[i];
            const auto *v = reinterpret_cast<const float *>(geometry.vertexData().constData()) + index * 6;
            QCOMPARE(v[0], 199000);
            QVERIFY(v[2] == -48000 || v[2] == -88000);
        }
        route.setProgress({0, 0, start});
        QCOMPARE(geometry.vertexData(), all);
        QCOMPARE(geometry.indexData(), route.ribbon()->indices);
        route.setPaths({});
        QVERIFY(geometry.vertexData().isEmpty());
    }
#endif

    void managerKeepsTheTilesInView() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        QAbstractItemModelTester tester(&manager, QAbstractItemModelTester::FailureReportingMode::QtTest);
        manager.setProperty("maxTiles", 20);
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QCOMPARE(size_t(manager.visibleTiles()), select_tiles(controller.camera()).size());
        QVERIFY(!manager.visibleLabels().empty());
        /* all tiles are drawn with the order of the layout for the zoom, whatever their level is */
        const auto has_one_order = [&] {
            const std::vector<TileKey> keys = manager.visibleKeys();
            return !keys.empty() && std::ranges::all_of(keys, [&](const TileKey &key) {
                return manager.tileDetail(key) == manager.currentDetail();
            });
        };
        QCOMPARE(manager.currentDetail(), 16);
        QVERIFY(has_one_order());
        /* what is further away than the center gets tiles of a lower level */
        controller.setZoomLevel(15.6);
        controller.setPitch(60);
        for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
        QCoreApplication::processEvents(); /* the manager follows the camera with the next event */
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QCOMPARE(manager.currentDetail(), 16);
        const std::vector<TileKey> tilted = manager.visibleKeys();
        const auto [lowest, highest] = std::ranges::minmax(tilted, {}, &TileKey::lod);
        QVERIFY2(lowest.lod < highest.lod, qPrintable(QString("%1 %2").arg(lowest.lod).arg(highest.lod)));
        QVERIFY(has_one_order());
        /* also the ones that were built for another zoom, they are built again */
        controller.setZoomLevel(15.2);
        QCoreApplication::processEvents();
        QVERIFY(manager.pendingTiles() > 0);
        QVERIFY(manager.visibleTiles() > 0);
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QCOMPARE(manager.currentDetail(), 15);
        QVERIFY(has_one_order());
        controller.setZoomLevel(16);
        controller.setPitch(0);
        for (int i = 0; i < 300 && controller.animating(); i++) controller.tick(1 / 60.0);
        QCoreApplication::processEvents();
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QVERIFY(has_one_order());

        /* there is always something to see while other tiles are loaded */
        for (int i = 0; i < 40; i++) {
            controller.setZoomLevel(16 - i % 4);
            QCoreApplication::processEvents();
            QVERIFY(manager.visibleTiles() > 0);
        }
        for (int i = 0; i < 40; i++) {
            controller.setCenter({.lat = map_center.lat, .lng = i * 0.0005});
            QTest::qWait(i % 10);
        }
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QVERIFY(has_one_order());
        QVERIFY2(manager.rowCount() <= 20, qPrintable(QString::number(manager.rowCount())));

        /* a new style replaces all tiles, the old ones are shown until then */
        auto style = std::make_shared<MapStyle>(*m_style);
        std::erase_if(style->groups, [](const MapStyle::Group &group) {
            return std::ranges::any_of(group.elements, [](const auto &e) { return e.type == LayoutElementType::Text; });
        });
        manager.setSource(m_builder, style);
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleLabels().empty(), timeout);
    }

    /** On a fast drive there is always another tile that waits for the next picture */
    void managerForgetsTilesWhileOthersAreWaiting() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        manager.setProperty("maxTiles", 20);
        manager.setProperty("uploadsPerFrame", 1);
        manager.setPaced(true);
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        QTRY_VERIFY_WITH_TIMEOUT(manager.isUploading(), timeout);
        for (int i = 0; i < 60; i++) {
            /* all tiles are other ones, and most of them are ready after this time */
            controller.setCenter({.lat = map_center.lat, .lng = map_center.lng + i * 0.05});
            QCoreApplication::processEvents();
            QTRY_VERIFY_WITH_TIMEOUT(manager.isUploading(), timeout);
            QTest::qWait(30);
            manager.uploadNext();
            const int limit = std::max(20, 2 * static_cast<int>(select_tiles(controller.camera()).size()));
            QVERIFY2(manager.rowCount() <= limit, qPrintable(QString::number(manager.rowCount())));
        }
    }

    /** The driver chooses less details while the vehicle is parked, no other tile is needed then */
    void managerForgetsTilesWithTheLimit() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setZoomLevel(16);
        MapTileManager manager;
        manager.setSource(m_builder, m_style);
        const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
        for (int i = 0; i < 5; i++) {
            controller.setCenter({.lat = map_center.lat, .lng = map_center.lng + i * 0.05});
            if (i == 0) manager.setCamera(&controller);
            QCoreApplication::processEvents();
            QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        }
        const int visible = manager.visibleTiles(),
                  needed = 2 * static_cast<int>(select_tiles(controller.camera()).size());
        QVERIFY2(manager.rowCount() > needed, qPrintable(QString("%1 of %2").arg(manager.rowCount()).arg(needed)));
        QSignalSpy changed(&manager, SIGNAL(tilesChanged()));
        manager.setProperty("maxTiles", 1);
        QVERIFY(manager.rowCount() <= needed);
        QCOMPARE(manager.visibleTiles(), visible);
        /* there has to be another picture, the graphics hardware has them as well */
        QCOMPARE(changed.count(), 1);
        manager.setProperty("maxTiles", 100);
        QCOMPARE(changed.count(), 1);
    }

    /** Nobody sees the map, but it has all tiles as soon as somebody does */
    void managerIsReadyWhileNobodyWatches() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        manager.setPaced(true); /* there are no pictures to wait for */
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        manager.setWatched(false);
        controller.setCenter({.lat = map_center.lat, .lng = map_center.lng + 0.5});
        QCoreApplication::processEvents();
        const std::vector<TileKey> wanted = select_tiles(controller.camera());
        const auto complete = [&] {
            return std::ranges::all_of(wanted, [&](const TileKey &key) { return manager.tileDetail(key) >= 0; });
        };
        QTRY_VERIFY_WITH_TIMEOUT(complete() && !manager.pendingTiles(), timeout);
        manager.setWatched(true);
        QCOMPARE(manager.pendingTiles(), 0);
        QCOMPARE(manager.visibleKeys().size(), wanted.size());
    }

    void labelsKeepTheirOpacity_data() {
        QTest::addColumn<bool>("along_streets");
        QTest::newRow("along the streets") << true;
        QTest::newRow("all of them above the map") << false;
    }
    /** New ones appear, however many pictures there are. The others stay if that changes, for example with a finger on
     * the map. */
    void labelsKeepTheirOpacity() {
        QFETCH(bool, along_streets);
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleTiles() > 0 && manager.pendingTiles() == 0, timeout);
        LabelOverlayController labels;
        double now = 10;
        labels.setClock([&] { return now; });
        labels.setAlongStreets(along_streets);
        labels.setPaced(true);
        QQmlComponent component(&m_navit.engine(), QUrl("qrc:/NavitGUI/LabelOverlay.qml"));
        const std::unique_ptr<QObject> root(component.createWithInitialProperties(
            {{"paced", true}, {"model", QVariant::fromValue(static_cast<QObject *>(&labels))}}));
        const auto *overlay = qobject_cast<QQuickItem *>(root.get());
        QVERIFY2(overlay, qPrintable(component.errorString()));
        /** Of the label with the lowest one, -1 without labels */
        const auto lowest = [&] {
            double ret = -1;
            for (const QQuickItem *child : overlay->childItems()) {
                if (child->property("labelText").isValid())
                    ret = ret < 0 ? child->opacity() : std::min(ret, child->opacity());
            }
            return ret;
        };
        const auto set_paced = [&](bool paced) {
            labels.setPaced(paced);
            root->setProperty("paced", paced);
        };
        labels.setCamera(&controller);
        labels.setTiles(&manager);

        /* they only appear with the pictures of the map */
        QTRY_VERIFY_WITH_TIMEOUT(labels.isChanging(), timeout);
        QCOMPARE(labels.count(), 0);
        /* some stay away for a moment because they had no space at first */
        const auto pass = [&] {
            now += 2;
            labels.tick();
            return labels.count() > 0;
        };
        QVERIFY(QTest::qWaitFor(pass, timeout)); /* QTRY_VERIFY would call it once more */
        QCOMPARE(lowest(), 0.);
        now += 0.075;
        QVERIFY(labels.isChanging());
        labels.tick();
        QVERIFY2(std::abs(lowest() - 0.5) < 0.01, qPrintable(QString::number(lowest())));
        /* somebody touches the map before they are there completely */
        set_paced(false);
        QVERIFY(std::abs(lowest() - 0.5) < 0.01);
        now += 0.2;
        QVERIFY(labels.isChanging());
        labels.tick();
        QCOMPARE(lowest(), 1.);

        /* others can appear in the meantime */
        const QList<QQuickItem *> items = overlay->childItems();
        const QList<QPointer<QQuickItem>> known(items.begin(), items.end());
        const auto are_there = [&] {
            return std::ranges::all_of(known, [](const QPointer<QQuickItem> &item) {
                return !item || !item->property("labelText").isValid() || item->opacity() == 1;
            });
        };
        for (const bool paced : {true, false, true, false}) {
            set_paced(paced);
            QVERIFY(are_there());
            QTest::qWait(30);
            QVERIFY(are_there());
        }
        /* without a limit the user interface does it, these are new ones */
        controller.setCenter({.lat = map_center.lat, .lng = map_center.lng + 0.5});
        QTRY_COMPARE_WITH_TIMEOUT(labels.count(), 0, timeout);
        controller.setCenter(map_center);
        QVERIFY(QTest::qWaitFor(pass, timeout)); /* QTRY_VERIFY would call it once more */
        QTRY_COMPARE_WITH_TIMEOUT(lowest(), 1., timeout);
    }

    /** Nothing changes until the new tiles are there, and then all of it does */
    void managerFadesToAnotherStyle() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        QAbstractItemModelTester tester(&manager, QAbstractItemModelTester::FailureReportingMode::QtTest);
        manager.setProperty("fadeTime", 400);
        manager.setProperty("maxWait", timeout);
        const auto make_style = [this](const QColor &background) {
            auto ret = std::make_shared<MapStyle>(*m_style);
            ret->background = background;
            return ret;
        };
        const std::shared_ptr<const MapStyle> day = make_style(Qt::white), night = make_style(Qt::black);
        manager.setSource(m_builder, day);
        manager.setCamera(&controller);
        QSignalSpy started(&manager, SIGNAL(fadeStarted())), changed(&manager, SIGNAL(styleChanged()));
        const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
        const auto all_have = [&](const MapStyle *style) {
            const std::vector<TileKey> wanted = select_tiles(controller.camera());
            return std::ranges::all_of(wanted, [&](const TileKey &key) { return manager.tileStyle(key) == style; });
        };
        const auto finish_fading = [&] {
            for (int i = 0; i < 100 && manager.isFading(); i++) manager.tick(1 / 60.0);
            return !manager.isFading();
        };
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QVERIFY(all_have(day.get()));

        manager.setStyle(night);
        QCOMPARE(manager.night(), 0.);
        QCOMPARE(manager.nextStyle(), night.get());
        /* the map is moved to where no tiles are yet: there are no holes, and no colours of the night */
        controller.setCenter({.lat = map_center.lat, .lng = 0.02});
        controller.setZoomLevel(15.2);
        QCoreApplication::processEvents();
        QVERIFY(manager.pendingTiles() > 0);
        const auto has_no_holes = [&] {
            const std::vector<TileKey> keys = manager.visibleKeys();
            return std::ranges::all_of(select_tiles(controller.camera()), [&](const TileKey &wanted) {
                return std::ranges::any_of(keys, [&](const TileKey &key) { return key.contains(wanted); });
            });
        };
        /* the last tile and the start of the fading can come at once if the PC is busy, but this is told in between */
        bool complete = false;
        QObject checking;
        connect(&manager, &QAbstractItemModel::dataChanged, &checking, [&] {
            if (!manager.isFading()) complete |= has_no_holes();
        });
        QElapsedTimer timer;
        timer.start();
        while (started.isEmpty() && !timer.hasExpired(timeout)) {
            for (const TileKey &key : manager.visibleKeys()) QCOMPARE(manager.tileStyle(key), day.get());
            QTest::qWait(1);
        }
        QVERIFY(complete);
        QVERIFY(changed.isEmpty());
        QVERIFY(manager.isFading());
        QCOMPARE(manager.background(), QColor(Qt::white));

        /* about 400 ms, without a jump if a frame takes long */
        manager.tick(5);
        QVERIFY(manager.night() > 0 && manager.night() < 0.2);
        double last = manager.night();
        int frames = 0;
        for (; manager.isFading() && frames < 100; frames++) {
            manager.tick(1 / 60.0);
            QVERIFY(manager.night() > last);
            last = manager.night();
        }
        QVERIFY2(frames >= 20 && frames <= 22, qPrintable(QString::number(frames)));
        QCOMPARE(manager.night(), 1.);
        QCOMPARE(manager.background(), QColor(Qt::black));
        QVERIFY(!manager.nextStyle());
        QVERIFY(manager.nextMeshes().empty());
        QCOMPARE(changed.size(), 1);
        QVERIFY(loaded());
        QVERIFY(all_have(night.get()));
        /* nothing of the day is left */
        for (const TileMeshes &tile : manager.meshes()) QCOMPARE(manager.tileStyle(tile.key), night.get());

        /* back and forth before it is there: nothing has to be done */
        started.clear();
        manager.setStyle(day);
        QCoreApplication::processEvents();
        QVERIFY(manager.pendingTiles() > 0);
        manager.setStyle(make_style(Qt::black));
        QVERIFY(!manager.nextStyle());
        QCoreApplication::processEvents();
        QCOMPARE(manager.pendingTiles(), 0);
        QVERIFY(loaded());

        /* while it fades, the other one has to wait for its end. Only the last one counts. */
        manager.setStyle(day);
        QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
        manager.tick(0.05);
        manager.setStyle(make_style(Qt::red));
        manager.setStyle(night);
        QVERIFY(manager.isFading());
        QCOMPARE(manager.nextStyle(), day.get());
        QVERIFY(finish_fading());
        QCOMPARE(manager.night(), 0.);
        QCOMPARE(manager.nextStyle(), night.get());
        QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
        /* exactly 400 ms, also if the numbers are rounded */
        for (int i = 0; i < 24; i++) {
            QVERIFY(manager.isFading() && manager.night() < 0.99);
            manager.tick(1 / 60.0);
        }
        QVERIFY(!manager.isFading());
        QCOMPARE(manager.night(), 1.);
        QVERIFY(!manager.nextStyle());

        /* other tiles come into view while it fades */
        manager.setStyle(day);
        QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
        manager.tick(0.05);
        controller.setCenter(map_center);
        controller.setZoomLevel(17);
        QCoreApplication::processEvents();
        QVERIFY(finish_fading());
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QVERIFY(all_have(day.get()));

        /* the maps are replaced */
        manager.setStyle(night);
        manager.setSource(m_builder, day);
        QVERIFY(!manager.nextStyle());
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QVERIFY(all_have(day.get()));
    }

    /** Both pictures together would need too much memory, or nobody wants to wait */
    void managerCanChangeTheStyleWithoutFading() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        const auto night = std::make_shared<MapStyle>(*m_style);
        night->background = Qt::black;
        for (const bool low_memory : {true, false}) {
            MapTileManager manager;
            QAbstractItemModelTester tester(&manager, QAbstractItemModelTester::FailureReportingMode::QtTest);
            manager.setProperty("fadeTime", low_memory ? 400 : 0);
            manager.setSource(m_builder, m_style);
            manager.setCamera(&controller);
            QSignalSpy started(&manager, SIGNAL(fadeStarted()));
            const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
            QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
            const int tiles = manager.visibleTiles();
            const double megabytes = manager.megabytes();
            if (low_memory) manager.setProperty("maxMegabytes", 0);
            manager.setStyle(night);
            QCOMPARE(manager.nextStyle() != nullptr, low_memory);
            QCoreApplication::processEvents(); /* the tiles are only requested with the next event */
            QVERIFY(manager.pendingTiles() > 0);
            double most = 0;
            QTRY_VERIFY_WITH_TIMEOUT(
                [&] {
                    most = std::max(most, manager.megabytes());
                    /* the old tiles are shown until they are replaced */
                    if (manager.visibleTiles() < tiles) return true;
                    return manager.night() == 1 && loaded();
                }(),
                timeout);
            QCOMPARE(manager.visibleTiles(), tiles);
            QVERIFY(started.isEmpty());
            QVERIFY(!manager.nextStyle());
            for (const TileKey &key : manager.visibleKeys()) QCOMPARE(manager.tileStyle(key), night.get());
            /* not two pictures at once, only the first tiles of the next one */
            QVERIFY2(most < megabytes * 1.8, qPrintable(QString("%1 %2").arg(most).arg(megabytes)));
        }
    }

    /** The map is never empty in between, and nothing is left of the old one afterwards */
    void managerReplacesTheMaps() {
        const Map &original = m_builder->maps().front();
        const auto counts = std::make_shared<WatchedMap::Counts>();
        const auto open = [&] { return std::vector{Map(std::make_shared<WatchedMap>(original, counts), {})}; };
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        QAbstractItemModelTester tester(&manager, QAbstractItemModelTester::FailureReportingMode::QtTest);
        manager.setProperty("fadeTime", 400);
        manager.setSource(std::make_shared<TileBuilder>(open()), m_style);
        manager.setCamera(&controller);
        const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
        const auto last_id = [&] {
            quint64 ret = 0;
            for (const TileMeshes &tile : manager.meshes()) ret = std::max(ret, tile.id);
            return ret;
        };
        const auto oldest_id = [&] {
            quint64 ret = std::numeric_limits<quint64>::max();
            for (const TileMeshes &tile : manager.meshes()) ret = std::min(ret, tile.id);
            return ret;
        };
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        const int tiles = manager.visibleTiles(), meshes = manager.visibleMeshes();
        const auto labels = [&] {
            QStringList ret;
            for (const TileLabel *label : manager.visibleLabels()) ret << label->text;
            ret.sort();
            return ret;
        };
        const QStringList texts = labels();
        QVERIFY(!texts.isEmpty());

        /* The old picture stays as long as the new one is built. Only what is in view is kept. */
        const QVariant uploads = manager.property("uploadsPerFrame");
        manager.setProperty("uploadsPerFrame", 0);
        quint64 before = last_id();
        std::vector<Map> maps = open();
        manager.setMaps(maps);
        QTRY_VERIFY(manager.pendingTiles() > 0);
        QTest::qWait(50);
        QCOMPARE(manager.visibleTiles(), tiles);
        QCOMPARE(manager.rowCount(), tiles);
        QCOMPARE(labels(), texts);
        QCOMPARE(last_id(), before);
        QTRY_COMPARE(counts->open(), 1);
        /* the same maps, for example because one of them was enabled that isn't drawn */
        QSignalSpy changed(&manager, SIGNAL(tilesChanged()));
        manager.setMaps(std::move(maps));
        QCoreApplication::processEvents();
        QCOMPARE(changed.size(), 0);

        manager.setProperty("uploadsPerFrame", uploads);
        bool complete = true;
        QTRY_VERIFY_WITH_TIMEOUT((complete &= manager.visibleTiles() >= tiles, loaded()), timeout);
        QVERIFY(complete);
        QVERIFY(oldest_id() > before);
        QCOMPARE(labels(), texts);
        QCOMPARE(manager.visibleMeshes(), meshes);

        /* it is moved before there are new tiles, and back again */
        before = last_id();
        manager.setProperty("uploadsPerFrame", 0);
        manager.setMaps(open());
        controller.setCenter({.lat = 51.5, .lng = 1});
        QTRY_COMPARE(manager.rowCount(), 0);
        controller.setCenter(map_center);
        manager.setProperty("uploadsPerFrame", uploads);
        QTRY_VERIFY_WITH_TIMEOUT(loaded() && labels() == texts, timeout);
        QVERIFY(oldest_id() > before);

        /* together with other colours, before and while the picture changes */
        const auto night = std::make_shared<MapStyle>(*m_style);
        night->background = Qt::black;
        before = last_id();
        manager.setStyle(night);
        manager.setMaps(open());
        QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
        manager.setMaps(open());
        for (int i = 0; i < 100 && manager.isFading(); i++) manager.tick(0.05);
        QVERIFY(!manager.isFading());
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        QCOMPARE(manager.night(), 1.);
        QCOMPARE(labels(), texts);
        QCOMPARE(manager.visibleTiles(), tiles);
        QTRY_COMPARE(counts->open(), 1);

        /* several times, the last one counts */
        for (int i = 0; i < 20; i++) {
            manager.setMaps(i % 3 ? open() : std::vector<Map>());
            QTest::qWait(i % 7);
            QCOMPARE(manager.visibleTiles(), tiles);
        }
        before = last_id();
        manager.setMaps(open());
        QTRY_VERIFY_WITH_TIMEOUT(loaded() && oldest_id() > before, timeout);
        QCOMPARE(labels(), texts);
        QTRY_COMPARE(counts->open(), 1);
        manager.setMaps({});
        QTRY_VERIFY_WITH_TIMEOUT(labels().isEmpty() && loaded(), timeout);
        QTRY_COMPARE(counts->open(), 0);
    }

    /** The next picture may never be complete, for example if the map is always moved to other places */
    void managerDoesNotWaitForever() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        const auto night = std::make_shared<MapStyle>(*m_style);
        night->background = Qt::black;
        MapTileManager manager;
        QAbstractItemModelTester tester(&manager, QAbstractItemModelTester::FailureReportingMode::QtTest);
        constexpr int max_wait = 300;
        manager.setProperty("fadeTime", 400);
        manager.setProperty("maxWait", max_wait);
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        const auto loaded = [&] { return manager.visibleTiles() > 0 && manager.pendingTiles() == 0; };
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);

        QSignalSpy started(&manager, SIGNAL(fadeStarted())), changed(&manager, SIGNAL(styleChanged()));
        const int tiles = manager.visibleTiles();
        const QVariant uploads = manager.property("uploadsPerFrame");
        manager.setProperty("uploadsPerFrame", 0);
        QElapsedTimer timer;
        timer.start();
        manager.setStyle(night);
        while (manager.nextStyle() && !timer.hasExpired(timeout)) {
            QCOMPARE(manager.night(), 0.);
            QTest::qWait(1);
        }
        QVERIFY2(timer.elapsed() >= max_wait * 0.9, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(!manager.nextStyle());
        QCOMPARE(changed.size(), 1);
        QCOMPARE(manager.night(), 1.);
        /* the old tiles are shown until the new ones follow */
        QCOMPARE(manager.visibleTiles(), tiles);
        QVERIFY(manager.pendingTiles() > 0);
        manager.setProperty("uploadsPerFrame", uploads);
        QTRY_VERIFY_WITH_TIMEOUT(loaded(), timeout);
        for (const TileKey &key : select_tiles(controller.camera())) QCOMPARE(manager.tileStyle(key), night.get());
        QVERIFY(started.isEmpty());
        QVERIFY(!manager.isFading());
    }

    /** They keep their places, only the colours change */
    void labelsFadeWithTheMap() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        MapTileManager manager;
        manager.setProperty("fadeTime", 400);
        manager.setProperty("maxWait", timeout);
        const auto make_style = [this](const QColor &background, const QColor &text, const QColor &halo) {
            auto ret = std::make_shared<MapStyle>(*m_style);
            ret->background = background;
            for (MapStyle::Group &group : ret->groups) {
                for (MapStyle::Element &element : group.elements) {
                    if (element.type != LayoutElementType::Text) continue;
                    element.color = text;
                    element.halo = halo;
                }
            }
            return ret;
        };
        manager.setSource(m_builder, make_style(Qt::white, Qt::black, Qt::white));
        manager.setCamera(&controller);
        /* they are chosen from time to time, so that some would be missing if they didn't have to wait for all tiles */
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleTiles() > 0 && manager.pendingTiles() == 0, timeout);
        LabelOverlayController labels;
        QAbstractItemModelTester tester(&labels, QAbstractItemModelTester::FailureReportingMode::QtTest);
        labels.setCamera(&controller);
        labels.setTiles(&manager);
        /** Streets only have a text, the colours of what else there may be are still the same */
        const auto color = [&](int role) {
            for (int row = 0; row < labels.count(); row++) {
                const QModelIndex index = labels.index(row);
                if (labels.data(index, LabelOverlayController::TextRole) == "Second Street")
                    return labels.data(index, role).value<QColor>();
            }
            return QColor();
        };
        QTRY_VERIFY_WITH_TIMEOUT(labels.count() > 0, timeout);
        QCOMPARE(color(LabelOverlayController::ColorRole), QColor(Qt::black));

        const int count = labels.count();
        QSignalSpy removed(&labels, SIGNAL(rowsRemoved(QModelIndex, int, int)));
        manager.setStyle(make_style(Qt::black, Qt::white, Qt::blue));
        QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
        QCOMPARE(color(LabelOverlayController::ColorRole), QColor(Qt::black));
        QCOMPARE(color(LabelOverlayController::HaloRole), QColor(Qt::white));
        for (int i = 0; i < 4; i++) manager.tick(0.05);
        QCOMPARE(qRound(color(LabelOverlayController::ColorRole).lightnessF() * 100), 50);
        QCOMPARE(qRound(color(LabelOverlayController::HaloRole).redF() * 100), 50);
        for (int i = 0; i < 5; i++) manager.tick(0.05);
        QVERIFY(!manager.isFading());
        QCOMPARE(color(LabelOverlayController::ColorRole), QColor(Qt::white));
        QCOMPARE(color(LabelOverlayController::HaloRole), QColor(Qt::blue));
        QCOMPARE(labels.count(), count);
        QVERIFY(removed.isEmpty());
    }

    /** The usual ones are pins, but a layout can still name a file */
    void symbolsOfLayouts() {
        QTemporaryDir dir;
        const QString picture = dir.filePath("own.svg");
        QFile file(picture);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("<svg/>") > 0);
        file.close();
        const std::atomic<bool> canceled = false;
        for (const bool is_own : {false, true}) {
            QFile config(dir.filePath("layout.json"));
            QVERIFY(config.open(QIODevice::WriteOnly));
            const QString src = is_own ? QString(R"(, "src": "%1", "w": 30)").arg(picture) : QString();
            const QString json =
                R"({"name": "a", "color": "#ffffff", "icon_w": 22, "layers": [{"itemgraphs": [{"order": "0-",
                "item_types": "poi_rail_station", "elements": [{"type": "icon"%1}, {"type": "circle", "radius": 0, "text_size": 8}
                ]}]}]})";
            config.write(json.arg(src).toUtf8());
            config.close();
            Layout layout;
            QString error;
            QVERIFY2(ConfigLoader::loadLayout(config.fileName(), layout, &error), qPrintable(error));
            const std::unique_ptr<TileMeshData> tile = m_builder->build(
                TileKey::at(mercator_from_geo({51.5004, 0.0008}), 16), MapStyle::fromLayout(layout), canceled);
            QVERIFY(tile);
            const auto label = std::ranges::find(tile->labels, "Station", &TileLabel::text);
            QVERIFY(label != tile->labels.end());
            if (is_own) {
                QCOMPARE(label->icon, picture);
                QCOMPARE(label->iconSize, 30);
                continue;
            }
            const PlaceIcons &icons = PlaceIcons::instance();
            const std::optional<PlacePin> pin = icons.pin(type_poi_rail_station, icons.colors(layout));
            QVERIFY(pin);
            QCOMPARE(label->icon, pin->url());
            QCOMPARE(label->iconSize, 24);
        }
    }

    void placesWithNamesAreFirst_data() {
        QTest::addColumn<ItemType>("first");
        QTest::addColumn<QString>("first_name");
        QTest::addColumn<ItemType>("later");
        QTest::addColumn<QString>("later_name");
        QTest::addColumn<bool>("changes");
        const auto row = [](const char *name, ItemType a, const char *a_name, ItemType b, const char *b_name, bool c) {
            QTest::newRow(name) << a << a_name << b << b_name << c;
        };
        row("church and grave", type_poi_cemetery, "", type_poi_church, "St. John", true);
        row("church and hospital", type_poi_hospital, "", type_poi_church, "St. John", true);
        row("car park and bench", type_poi_bench, "", type_poi_car_parking, "", true);
        row("named car park and bench", type_poi_bench, "Best View", type_poi_car_parking, "North", true);
        row("named bench and car park", type_poi_car_parking, "", type_poi_bench, "Best View", true);
        /* they are different by the rank, "Owain" would come before "St." otherwise */
        row("named church and pub", type_poi_pub, "Owain", type_poi_church, "St. John", true);
        row("pub later", type_poi_church, "St. John", type_poi_pub, "Owain", false);
        row("two churches", type_poi_church, "St. Mary", type_poi_church, "St. John", false);
        row("two graves", type_poi_cemetery, "", type_poi_cemetery, "", false);
        row("grave later", type_poi_church, "St. John", type_poi_cemetery, "", false);
    }
    /** Two places with space for one of them, and the second one comes when the first one is already shown. That is so
     * if the layout has it at a higher zoom level, or if it is in another tile. */
    void placesWithNamesAreFirst() {
        QFETCH(ItemType, first);
        QFETCH(QString, first_name);
        QFETCH(ItemType, later);
        QFETCH(QString, later_name);
        QFETCH(bool, changes);
        const auto map_with = [](const std::vector<MemoryMap::Item> &items) {
            const auto map = std::make_shared<MemoryMap>();
            for (const MemoryMap::Item &item : items) map->add(item);
            return Map(map, MapOptions{});
        };
        const Point2i place = *from_geo(projection_mg, map_center), beside{place.x + 1, place.y + 1};
        const MemoryMap::Item a{.type = first, .points = {place}, .label = first_name.toStdString()};
        const MemoryMap::Item b{.type = later, .points = {beside}, .label = later_name.toStdString()};
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(17);
        MapTileManager manager;
        manager.setSource(std::make_shared<TileBuilder>(std::vector{map_with({a})}), m_style);
        manager.setCamera(&controller);
        LabelOverlayController labels;
        labels.setCamera(&controller);
        labels.setTiles(&manager);
        /** Whether it is the only one */
        const auto shows = [&](Point2i p) {
            if (labels.count() != 1) return false;
            const QModelIndex row = labels.index(0);
            const QPointF position(
                labels.data(row, LabelOverlayController::XRole).toDouble(),
                labels.data(row, LabelOverlayController::YRole).toDouble());
            return is_near(position, *controller.camera().groundToScreen(QPointF(p.x, p.y)), 0.1);
        };
        QTRY_VERIFY_WITH_TIMEOUT(shows(place), timeout);
        manager.setMaps({map_with({a, b})});
        QTRY_COMPARE_WITH_TIMEOUT(manager.visibleLabels().size(), size_t(2), timeout);
        QTest::qWait(300); /* they are chosen from time to time */
        QVERIFY(shows(changes ? beside : place));
    }

    void largeTownsComeFirst_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<ItemType>("type");
        QTest::addColumn<bool>("shown");
        QTest::newRow("smaller") << "Aberdeen" << ItemType(type_town_label_1e5) << false;
        QTest::newRow("smaller, behind it in the alphabet") << "Zwickau" << ItemType(type_town_label_2e5) << false;
        QTest::newRow("larger") << "Zagreb" << ItemType(type_town_label_1e6) << true;
        QTest::newRow("a large district") << "Altona" << ItemType(type_district_label_5e6) << false;
    }
    /** Most layouts have the same size for towns of 100 000 and of 900 000 people. The number decides who stays if
     * there isn't enough space for both, not the order in the map or the alphabet. */
    void largeTownsComeFirst() {
        QFETCH(QString, name);
        QFETCH(ItemType, type);
        QFETCH(bool, shown);
        const Point2i place = *from_geo(projection_mg, map_center), beside{place.x + 10, place.y + 10};
        const auto tile = [&](const std::vector<MemoryMap::Item> &items) {
            const auto map = std::make_shared<MemoryMap>();
            for (const MemoryMap::Item &item : items) map->add(item);
            const std::atomic_bool canceled = false;
            return std::shared_ptr<const TileMeshData>(
                TileBuilder({Map(map, MapOptions{})})
                    .build(TileKey::at(QPointF(place.x, place.y), 8), m_style, canceled));
        };
        const MemoryMap::Item town{.type = type_town_label_5e5, .points = {place}, .label = "Glasgow"};
        const MemoryMap::Item other{.type = type, .points = {beside}, .label = name.toStdString()};
        const QString expected = shown ? name : "Glasgow";
        const auto one = tile({other, town}), first = tile({other}), second = tile({town});
        QCOMPARE(one->labels.size(), size_t(2));
        QCOMPARE(one->labels[0].text, expected);
        /* also from two tiles */
        for (const auto &tiles : {std::array{first, second}, std::array{second, first}}) {
            LabelRequest request{.camera = make_camera(8, 0, 0)};
            for (const auto &data : tiles) request.source.tiles.push_back({.data = data});
            const std::vector<const TileLabel *> labels = sort_labels(request);
            QCOMPARE(labels.size(), size_t(2));
            QCOMPARE(labels[0]->text, expected);
            /* what is there already stays, the map would flicker otherwise */
            request.labels = {{.text = name, .coordinate = QPointF(beside.x, beside.y)}};
            if (type != type_district_label_5e6) QCOMPARE(sort_labels(request)[0]->text, name);
        }
    }

    void labelsCanBeDifferentInTheNextPicture_data() {
        QTest::addColumn<bool>("fading");
        QTest::newRow("fading") << true;
        QTest::newRow("at once") << false;
    }
    /** The layouts can have other sizes, and texts for other things */
    void labelsCanBeDifferentInTheNextPicture() {
        QFETCH(bool, fading);
        using Labels = LabelOverlayController;
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(16);
        const auto make_style = [](const QColor &background, item_type type, int size, int radius) {
            auto ret = std::make_shared<MapStyle>();
            ret->background = background;
            const QColor color = background == QColor(Qt::white) ? Qt::black : Qt::white;
            for (const item_type shown : {type, type_poi_rail_station}) {
                ret->groups.push_back(
                    {.orderMin = 0,
                     .orderMax = 18,
                     .types = {shown},
                     .elements = {
                         {.type = LayoutElementType::Text,
                          .color = color,
                          .halo = background,
                          .textSize = size,
                          .radius = radius}}});
            }
            return ret;
        };
        MapTileManager manager;
        manager.setProperty("fadeTime", fading ? 400 : 0);
        manager.setProperty("maxWait", timeout);
        manager.setSource(m_builder, make_style(Qt::white, type_street_1_city, 10, 6));
        manager.setCamera(&controller);
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleTiles() > 0 && manager.pendingTiles() == 0, timeout);
        Labels labels;
        QAbstractItemModelTester tester(&labels, QAbstractItemModelTester::FailureReportingMode::QtTest);
        labels.setCamera(&controller);
        labels.setTiles(&manager);
        const auto find = [&](const char *text) {
            for (int row = 0; row < labels.count(); row++) {
                if (labels.data(labels.index(row), Labels::TextRole) == text) return labels.index(row);
            }
            return QModelIndex();
        };
        const auto opacity = [&](const char *text) { return labels.data(find(text), Labels::OpacityRole).toDouble(); };
        const auto color = [&](const char *text) { return labels.data(find(text), Labels::ColorRole).value<QColor>(); };
        /** The station is in both pictures, but only the first one has a circle for it, with the text beside it */
        const auto station = [&] {
            const QModelIndex row = find("Station");
            const QPointF position(
                labels.data(row, Labels::XRole).toDouble(), labels.data(row, Labels::YRole).toDouble());
            const int size = labels.data(row, Labels::TextSizeRole).toInt();
            const bool centered = labels.data(row, Labels::CenteredRole).toBool();
            const int radius = labels.data(row, Labels::RadiusRole).toInt();
            const double left = position.x() - Labels::textSize("Station", 20).width() / 2 + 1;
            const bool is_text_left = !labels.poiAt(left, position.y()).isEmpty();
            return std::tuple(size, radius, centered, is_text_left);
        };
        const std::tuple first(10, 6, false, false), next(20, 0, true, true);
        QTRY_VERIFY_WITH_TIMEOUT(find("Station").isValid(), timeout);
        QVERIFY(find("Second Street").isValid());
        QVERIFY(!find("Town").isValid());
        QVERIFY(station() == first);

        manager.setStyle(make_style(Qt::black, type_town_label_1e4, 20, 0));
        if (fading) {
            QTRY_VERIFY_WITH_TIMEOUT(manager.isFading(), timeout);
            /* nothing that is only in one of the pictures appears or disappears before the map changes */
            QVERIFY(station() == next);
            QCOMPARE(opacity("Station"), 1.);
            QCOMPARE(color("Station"), QColor(Qt::black));
            QCOMPARE(opacity("Second Street"), 1.);
            QVERIFY(find("Town").isValid());
            QCOMPARE(opacity("Town"), 0.);
            for (int i = 0; i < 4; i++) manager.tick(0.05);
            /* also if they are selected again in the meantime */
            controller.setCenter({.lat = map_center.lat, .lng = 0.0001});
            QTest::qWait(300);
            QCOMPARE(opacity("Station"), 1.);
            QCOMPARE(qRound(color("Station").lightnessF() * 100), 50);
            QCOMPARE(opacity("Second Street"), 0.5);
            QCOMPARE(opacity("Town"), 0.5);
            QCOMPARE(color("Second Street"), QColor(Qt::black));
            QCOMPARE(color("Town"), QColor(Qt::white));
            for (int i = 0; i < 5; i++) manager.tick(0.05);
            QVERIFY(!manager.isFading());
            QVERIFY(!find("Second Street").isValid() || opacity("Second Street") == 0);
            QCOMPARE(opacity("Town"), 1.);
        }
        QTRY_VERIFY_WITH_TIMEOUT(find("Town").isValid() && !find("Second Street").isValid(), timeout);
        QTRY_VERIFY_WITH_TIMEOUT(station() == next, timeout);
        QCOMPARE(labels.count(), 2);
        for (const char *text : {"Station", "Town"}) {
            QCOMPARE(opacity(text), 1.);
            QCOMPARE(color(text), QColor(Qt::white));
        }
    }

    void managerCanBeDestroyedWhileLoading() {
        for (int i = 0; i < 20; i++) {
            MapCameraController controller;
            controller.setViewport({800, 600});
            controller.setCenter(map_center);
            MapTileManager manager;
            manager.setSource(m_builder, m_style);
            manager.setCamera(&controller);
            QTest::qWait(i % 5);
        }
    }

    void followsChangesOfNavit() {
        auto *navit = m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
        QVERIFY(navit);
        MapCameraController controller;
        controller.setNavit(navit);
        MapTileManager manager;
        manager.setNavit(navit);
        /* the addresses of the signals are different in the plugin on Windows */
        QSignalSpy style_spy(&manager, SIGNAL(styleChanged()));

        NavitSignals &navit_signals = navit->getNavit().getSignals();
        CoreThread::run([&] { emit navit_signals.layoutChanged(); });
        QTRY_COMPARE_WITH_TIMEOUT(style_spy.size(), 1, timeout);

        RouteReader reader(navit->getNavit());
        auto route = std::make_unique<MapRoute>();
        route->setNavit(navit);
        QSignalSpy route_spy(&reader, SIGNAL(routeRead(std::shared_ptr<const RouteLines>, RoutePlace)));
        QSignalSpy progress_spy(&reader, SIGNAL(progressRead(RoutePlace)));
        CoreThread::run([&] { emit navit_signals.routeChanged(); });
        QTRY_COMPARE_WITH_TIMEOUT(route_spy.size(), 1, timeout);
        /* all of the route is only read when there is another one */
        CoreThread::run([&] { emit navit_signals.routeProgressChanged(); });
        QTRY_COMPARE_WITH_TIMEOUT(progress_spy.size(), 1, timeout);
        QCOMPARE(route_spy.size(), 1);
        for (int i = 0; i < 100; i++) {
            CoreThread::run([&] { emit navit_signals.routeChanged(); });
            route = std::make_unique<MapRoute>();
            route->setNavit(navit);
        }
    }

    /** The next start begins there. The search for places does that, too, but it can't wait until the core knows it. */
    void coreKnowsTheCenter() {
        auto *navit = m_navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
        QVERIFY(navit);
        const auto center = [&] {
            Point2i ret;
            CoreThread::run([&] { ret = navit->getNavit().get_trans()->center(); }, true);
            return QPoint(ret.x, ret.y);
        };
        MapCameraController controller;
        controller.setNavit(navit);
        for (const GeoCoord &geo : {GeoCoord{51.52, 0.03}, {51.48, -0.02}}) {
            /* the last position counts, not only the first one of a movement */
            for (int i = 10; i >= 0; i--) controller.setCenter({geo.lat + i * 0.001, geo.lng});
            const QPoint shown = controller.camera().center.toPoint();
            QCOMPARE(navit->mapCenter(), (MapCoord{{shown.x(), shown.y()}, projection_mg}));
            QTRY_COMPARE_WITH_TIMEOUT(center(), mercator_from_geo(geo).toPoint(), timeout);
        }
        /* and whether the user looks at something else than the vehicle or the route */
        controller.setFollowVehicle(true);
        QVERIFY(!navit->isMapMoved());
        controller.grab({100, 100});
        controller.moveGrabbed({150, 100});
        QVERIFY(navit->isMapMoved());
        controller.zoomToRoute();
        QVERIFY(!navit->isMapMoved());
        controller.zoomIn(2);
        QVERIFY(navit->isMapMoved());
        controller.setFollowVehicle(true);
        QVERIFY(!navit->isMapMoved());
        controller.setCenter({51.48, -0.02});
        /* another view of the map begins at the same place */
        MapCameraController other;
        other.setNavit(navit);
        QVERIFY(is_near(other.camera().center, mercator_from_geo({51.48, -0.02}), 1));
    }

#ifdef HAVE_GPU_RENDERER
    /** Nothing else changes, so that it has to ask for the next frames itself */
    void itemDrawsUntilAllTilesAreUploaded() {
        TestCamera controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(15.6);
        controller.changePitch(60);
        MapTileManager manager;
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleTiles() > 4 && manager.pendingTiles() == 0, timeout);

        const auto show = [&](int uploads) {
            manager.setProperty("uploadsPerFrame", uploads);
            auto window = std::make_unique<QQuickWindow>();
            window->setColor(Qt::black);
            window->resize(800, 600);
            auto *item = new MapRhiItem(window->contentItem());
            item->setSize({800, 600});
            item->setCamera(&controller);
            item->setTiles(&manager);
            window->show();
            return window;
        };
        const std::unique_ptr<QQuickWindow> all = show(1000), one_by_one = show(1);
        if (all->grabWindow().isNull() || !QSGRendererInterface::isApiRhiBased(all->rendererInterface()->graphicsApi()))
            QSKIP("There is no graphics hardware");
        QImage expected;
        const auto has_street = [&] {
            expected = all->grabWindow();
            const QPoint center = expected.rect().center();
            return expected.pixelColor(center) != expected.pixelColor(expected.width() / 4, center.y() / 2 * 3);
        };
        QTRY_VERIFY_WITH_TIMEOUT(has_street(), timeout);
        QTRY_COMPARE_WITH_TIMEOUT(one_by_one->grabWindow(), expected, timeout);

        /* and not longer, also if a parked vehicle sends its position */
        controller.updateVehicle(map_center, 0, 0);
        while (controller.animating()) controller.tick(1);
        std::atomic<int> frames = 0;
        connect(all.get(), &QQuickWindow::afterRendering, this, [&] { frames++; }, Qt::DirectConnection);
        const auto count_frames = [&] {
            frames = 0;
            QTest::qWait(300);
            return frames.load();
        };
        /* the last ones are still on their way, one can take longer than the time that is waited */
        QTRY_COMPARE_WITH_TIMEOUT(count_frames(), 0, timeout);
        controller.updateVehicle(map_center, 0, 0);
        const int drawn = count_frames();
        disconnect(all.get(), &QQuickWindow::afterRendering, this, nullptr);
        QCOMPARE(drawn, 0);
    }

    /** The buffers are lost with the window that they were made for */
    void itemCanLoseItsWindow() {
        MapCameraController controller;
        controller.setViewport({800, 600});
        controller.setCenter(map_center);
        controller.setZoomLevel(15.6);
        MapTileManager manager;
        manager.setSource(m_builder, m_style);
        manager.setCamera(&controller);
        /* the first picture has everything. A few pictures later there would be more than in the expected one. */
        manager.setProperty("uploadsPerFrame", 1000);
        MapRoute route;
        const QPointF center = controller.camera().center;
        route.setPaths({{ center, center + QPointF(100, 0) }});
        QTRY_VERIFY_WITH_TIMEOUT(manager.visibleTiles() > 0 && manager.pendingTiles() == 0, timeout);

        const auto make_window = [] {
            auto window = std::make_unique<QQuickWindow>();
            window->setPersistentSceneGraph(false);
            window->setPersistentGraphics(false);
            window->resize(800, 600);
            return window;
        };
        std::unique_ptr<QQuickWindow> first = make_window(), second = make_window();
        MapRhiItem item;
        item.setProperty("routeColor", QColor(Qt::red));
        item.setSize({800, 600});
        item.setCamera(&controller);
        item.setTiles(&manager);
        item.setRoute(&route);
        item.setParentItem(first->contentItem());
        first->show();
        if (first->grabWindow().isNull() ||
            !QSGRendererInterface::isApiRhiBased(first->rendererInterface()->graphicsApi()))
            QSKIP("There is no graphics hardware");
        const auto shows_route = [&](QQuickWindow *window) {
            const QImage image = window->grabWindow();
            return image.pixelColor(image.rect().center() + QPoint(20, 0)) == QColor(Qt::red);
        };
        QTRY_VERIFY_WITH_TIMEOUT(shows_route(first.get()), timeout);
        /* with Vulkan the format can be another one when the window is on the screen */
        const auto picture = [](QQuickWindow *window) {
            return window->grabWindow().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        };
        const QImage expected = picture(first.get());
        first->hide();
        QTest::qWait(100);
        first->show();
        QTRY_COMPARE_WITH_TIMEOUT(picture(first.get()), expected, timeout);

        second->show();
        item.setParentItem(second->contentItem());
        QTRY_COMPARE_WITH_TIMEOUT(picture(second.get()), expected, timeout);
        first.reset();
        item.setSize({400, 300});
        controller.setViewport({400, 300});
        item.setSampleCount(4);
        QTRY_VERIFY_WITH_TIMEOUT(
            second->grabWindow().pixelColor((QPointF(220, 150) * second->devicePixelRatio()).toPoint()) ==
                QColor(Qt::red),
            timeout);
        item.setParentItem(nullptr);
    }
#endif

    void viewShowsTheMap_data() {
        QTest::addColumn<QString>("file");
#ifdef HAVE_QUICK3D
        QTest::newRow("Qt Quick 3D") << "MapView3D.qml";
#endif
#ifdef HAVE_GPU_RENDERER
        QTest::newRow("MapRenderer") << "MapViewGpu.qml";
#endif
    }
    void viewShowsTheMap() {
        QFETCH(QString, file);
        m_navit.engine().loadData(QString(window_qml).arg(file).toUtf8());
        const std::unique_ptr<QObject> root(m_navit.engine().rootObjects().value(0));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        QObject *loader = window->findChild<QObject *>("loader");
        QVERIFY(loader);
        QObject *item = loader->property("item").value<QObject *>();
        QVERIFY(item);
        auto *controller = item->property("controller").value<MapCameraController *>();
        auto *tiles = item->property("tileManager").value<MapTileManager *>();
        auto *view = item->property("view").value<QQuickItem *>();
        QVERIFY(controller && tiles && view);

        /* the models of the tiles and labels */
        std::vector<std::unique_ptr<QAbstractItemModelTester>> testers;
        const auto models = item->findChildren<QAbstractItemModel *>(Qt::FindDirectChildrenOnly);
        QCOMPARE(models.size(), 2);
        for (QAbstractItemModel *model : models) {
            testers.push_back(std::make_unique<QAbstractItemModelTester>(
                model, QAbstractItemModelTester::FailureReportingMode::QtTest));
        }

        controller->setCenter(map_center);
        controller->setZoomLevel(16);
        controller->changePitch(40);
        controller->setYaw(25);
        QTRY_VERIFY_WITH_TIMEOUT(tiles->visibleTiles() > 0 && tiles->pendingTiles() == 0, timeout);
        /* the only label is the name of a street, one of the renderers draws it along the street */
        auto *labels = item->property("labelController").value<LabelOverlayController *>();
        QVERIFY(labels);
        QCOMPARE(labels->alongStreets(), file == "MapViewGpu.qml");
        QTRY_VERIFY_WITH_TIMEOUT(tiles->rowCount() > 0, timeout);
        QTRY_VERIFY_WITH_TIMEOUT(labels->count() + labels->streetCount() > 0, timeout);
        QCOMPARE(labels->streetCount() > 0, labels->alongStreets());
        /* without graphics hardware Qt changes to its software renderer with the first image */
        if (window->grabWindow().isNull() ||
            !QSGRendererInterface::isApiRhiBased(window->rendererInterface()->graphicsApi()))
            QSKIP("There is no graphics hardware");
        /* the first images can be empty, the tiles are sent to the graphics card with one of the next ones */
        const auto count_colors = [window] {
            const QImage image = window->grabWindow();
            QSet<QRgb> colors;
            for (int y = 0; y < image.height(); y += 3) {
                for (int x = 0; x < image.width(); x += 3) colors.insert(image.pixel(x, y));
            }
            return colors.size();
        };
        QTRY_VERIFY_WITH_TIMEOUT(count_colors() > 4, timeout);

        /* the name of the street fades in, and would cover the vehicle */
        for (QQuickItem *child : qobject_cast<QQuickItem *>(item)->childItems()) {
            if (QByteArray(child->metaObject()->className()).startsWith("LabelOverlay")) child->setVisible(false);
        }
        labels->setAlongStreets(false);

        /* another view, with a street from the north to the south */
        controller->setCenter({.lat = 51.5025, .lng = 0});
        controller->setZoomLevel(13);
        controller->setYaw(0);
        controller->changePitch(-40);
        QTRY_VERIFY_WITH_TIMEOUT(
            !controller->animating() && tiles->visibleTiles() > 0 && tiles->pendingTiles() == 0, timeout);
        /* the street has another colour than the ground at both sides of it, one image has to do: they are slow */
        const auto shows_street = [&] {
            const QImage image = window->grabWindow();
            const auto color_at = [&](double lng) {
                const QPointF place = mercator_from_geo({.lat = 51.5040, .lng = lng});
                const QPointF position = *controller->camera().groundToScreen(place);
                return image.pixelColor((position * image.devicePixelRatio()).toPoint());
            };
            return color_at(-0.0001) != color_at(-0.0008) && color_at(-0.0008) == color_at(0.0006);
        };
        QTRY_VERIFY_WITH_TIMEOUT(shows_street(), timeout);

        /* a route on this street, and the vehicle north of it */
        auto *route = item->property("route").value<MapRoute *>();
        QVERIFY(route);
        const QPointF crossing = mercator_from_geo(map_center);
        route->setPaths({{crossing, mercator_from_geo({.lat = 51.5030, .lng = -0.0001})}});
        controller->updateVehicle({.lat = 51.5036, .lng = 0}, 0, 0);
        const auto shows_route = [&] {
            const QImage image = window->grabWindow();
            const auto color_at = [&](QPointF place) {
                const QPointF position = *controller->camera().groundToScreen(place);
                return image.pixelColor((position * image.devicePixelRatio()).toPoint());
            };
            const double pixel = controller->resolution();
            const QPointF middle = mercator_from_geo({.lat = 51.5012, .lng = -0.00004});
            return color_at(middle) == item->property("routeColor").value<QColor>() &&
                   color_at(middle + QPointF(6.5 * pixel, 0)) == item->property("routeBorderColor").value<QColor>() &&
                   color_at(mercator_from_geo({.lat = 51.5036, .lng = 0}) + QPointF(5 * pixel, 0)) ==
                       QColor(0x1d, 0x5f, 0xd6);
        };
        QTRY_VERIFY_WITH_TIMEOUT(shows_route(), timeout);
        if (file == "MapViewGpu.qml") QCOMPARE(view->property("sampleCount").toInt(), 4);
        item->setProperty("samples", 1);
        QTRY_VERIFY_WITH_TIMEOUT(shows_route(), timeout);
        if (file == "MapViewGpu.qml") {
            QCOMPARE(view->property("sampleCount").toInt(), 1);
            /* another one turns off to the east, it is below the active one */
            const QPointF fork = mercator_from_geo({.lat = 51.5015, .lng = -0.00005});
            const RoutePath east = {crossing, fork, fork + QPointF(300, 0), fork + QPointF(300, 200)};
            route->setPaths({{crossing, fork, mercator_from_geo({.lat = 51.5030, .lng = -0.0001})}});
            route->setOthers({{{east}, RouteLines(route->paths())}});
            const auto color_at = [&](QPointF place) {
                return window->grabWindow().pixelColor(
                    (*controller->camera().groundToScreen(place) * window->effectiveDevicePixelRatio()).toPoint());
            };
            const QPointF on_other = fork + QPointF(150, 0);
            QVERIFY(color_at(on_other) != item->property("otherRouteColor").value<QColor>());
            item->setProperty("showOtherRoutes", true);
            QTRY_COMPARE_WITH_TIMEOUT(color_at(on_other), item->property("otherRouteColor").value<QColor>(), timeout);
            QCOMPARE(color_at(fork), item->property("routeColor").value<QColor>());
        }

        /* a drawer covers the left half, and everything is in the middle of the other one */
        item->setProperty("followVehicle", true);
        QTRY_VERIFY_WITH_TIMEOUT(!controller->animating() && tiles->pendingTiles() == 0, timeout);
        const auto vehicle_x = [&] {
            return controller->camera().groundToScreen(controller->vehicleCoordinate())->x();
        };
        const double width = controller->viewport().width();
        QVERIFY(fuzzy(vehicle_x(), width / 2, 0.1));
        item->setProperty("freeArea", QRectF(width / 2, 0, width / 2, controller->viewport().height()));
        QVERIFY(controller->animating());
        QTRY_VERIFY_WITH_TIMEOUT(!controller->animating() && tiles->pendingTiles() == 0, timeout);
        QVERIFY(fuzzy(vehicle_x(), width * 0.75, 0.1));
        const auto shows_vehicle = [&] {
            const QPointF place = controller->vehicleCoordinate() + QPointF(5 * controller->resolution(), 0);
            const QPointF position = *controller->camera().groundToScreen(place);
            const QImage image = window->grabWindow();
            return image.pixelColor((position * image.devicePixelRatio()).toPoint()) == QColor(0x1d, 0x5f, 0xd6);
        };
        QTRY_VERIFY_WITH_TIMEOUT(shows_vehicle(), timeout);

        /* a tap hits what is shown there */
        const QPoint tapped(qRound(width * 0.75) + 30, 100);
        QSignalSpy taps(item, SIGNAL(rightButtonClicked(QPointF)));
        QTest::mouseClick(window, Qt::RightButton, {}, tapped);
        QTRY_COMPARE(taps.size(), 1);
        const QPointF touched = taps[0][0].toPointF();
        QPoint coordinate;
        QVERIFY(
            QMetaObject::invokeMethod(controller, "coordinateAt", qReturnArg(coordinate), touched.x(), touched.y()));
        QVERIFY(is_near(controller->positionOf(coordinate).toPointF(), tapped, 1.5));

        if (file != "MapView3D.qml") return;
        /* labels are placed without asking the view, both have to agree */
        for (const QPointF p : {QPointF(200, 150), {20, 280}, {390, 200}, {100, 60}}) {
            const QPointF ground = *controller->camera().screenToGround(p);
            QVector3D position;
            QVERIFY(QMetaObject::invokeMethod(
                view, "mapFrom3DScene", Q_RETURN_ARG(QVector3D, position),
                Q_ARG(QVector3D, controller->toScene(ground))));
            QVERIFY2(
                is_near(position.toPointF(), p, 0.5), qPrintable(QString("%1 %2").arg(position.x()).arg(position.y())));
        }
    }

    void gesturesRotateAndTiltTheMap_data() { viewShowsTheMap_data(); }
    /** Rotating doesn't change the pitch, it wouldn't follow the speed any more after that */
    void gesturesRotateAndTiltTheMap() {
        QFETCH(QString, file);
        m_navit.engine().loadData(QString(window_qml).arg(file).toUtf8());
        const std::unique_ptr<QObject> root(m_navit.engine().rootObjects().value(0));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        const auto *item = window->findChild<QObject *>("loader")->property("item").value<QObject *>();
        QVERIFY(item);
        auto *controller = item->property("controller").value<MapCameraController *>();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        controller->setPitch(45);
        QTRY_VERIFY_WITH_TIMEOUT(controller->currentPitch() == 45 && !controller->animating(), timeout);

        /* a quick movement of the hand isn't exactly horizontal */
        const auto drag = [&](QPoint way) {
            const QPoint start(200, 150);
            QTest::mousePress(window, Qt::LeftButton, Qt::ShiftModifier, start);
            for (int i = 1; i <= 20; i++) {
                QMouseEvent move(
                    QEvent::MouseMove, start + way * i / 20, window->mapToGlobal(start + way * i / 20), Qt::NoButton,
                    Qt::LeftButton, Qt::ShiftModifier);
                QCoreApplication::sendEvent(window, &move);
            }
            QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, start + way);
        };
        for (const QPoint way : {QPoint(150, 0), {150, 15}, {-150, -30}}) {
            const double yaw = controller->yaw();
            drag(way);
            QVERIFY(std::abs(std::remainder(controller->yaw() - yaw, 360)) > 20);
            QCOMPARE(controller->pitch(), 45.);
            QCOMPARE(controller->currentPitch(), 45.);
        }
        drag({10, -100});
        QVERIFY2(controller->pitch() > 60, qPrintable(QString::number(controller->pitch())));
        drag({80, 80});
        QVERIFY2(controller->pitch() < 60, qPrintable(QString::number(controller->pitch())));
    }

    void twoFingersMoveTheMap_data() { viewShowsTheMap_data(); }
    /** Moving them apart zooms, turning them rotates, and moving them up or down together tilts. They never do only one
     * of that. */
    void twoFingersMoveTheMap() {
        QFETCH(QString, file);
        m_navit.engine().loadData(QString(window_qml).arg(file).toUtf8());
        const std::unique_ptr<QObject> root(m_navit.engine().rootObjects().value(0));
        auto *window = qobject_cast<QQuickWindow *>(root.get());
        QVERIFY(window);
        const auto *item = window->findChild<QObject *>("loader")->property("item").value<QObject *>();
        QVERIFY(item);
        auto *controller = item->property("controller").value<MapCameraController *>();
        QVERIFY(QTest::qWaitForWindowExposed(window));

        const std::unique_ptr<QPointingDevice> screen(QTest::createTouchDevice());
        struct Fingers {
            double angle = 0; /**< From the first to the second one in degrees */
            QPointF way;      /**< Of both together */
            double turn = 0;
            double scale = 1;
            double shaking = 0; /**< In pixels, each finger in its own direction */
            int steps = 20;     /**< There are only a few if the pictures take long */
        };
        const auto finger = [&](const Fingers &fingers, int i, double part) {
            const double angle = qDegreesToRadians(fingers.angle + fingers.turn * part);
            const double distance = 60 * std::pow(fingers.scale, part);
            const QPointF offset(distance * std::cos(angle), distance * std::sin(angle));
            const QPointF shake = QPointF(std::sin(part * 17 + i * 2), std::cos(part * 23 + i)) * fingers.shaking;
            return (QPointF(200, 150) + fingers.way * part + (i ? offset : -offset) + shake).toPoint();
        };
        double pitch = 0, yaw = 0, zoom = 0; /* before the gesture */
        QPointF center;
        /** @param lifts whether both fingers are lifted */
        const auto move = [&](const Fingers &fingers, bool lifts = true) {
            controller->setZoomLevel(14); /* there is nothing left to zoom otherwise */
            controller->changePitch(45 - controller->currentPitch());
            pitch = controller->currentPitch();
            yaw = controller->yaw();
            zoom = controller->zoomLevel();
            center = controller->camera().center;
            /* one finger is always there first */
            QTest::touchEvent(window, screen.get()).press(0, finger(fingers, 0, 0));
            QTest::touchEvent(window, screen.get()).move(0, finger(fingers, 0, 0)).press(1, finger(fingers, 1, 0));
            for (int i = 1; i <= fingers.steps; i++) {
                const double part = double(i) / fingers.steps;
                QTest::touchEvent(window, screen.get())
                    .move(0, finger(fingers, 0, part))
                    .move(1, finger(fingers, 1, part));
            }
            if (lifts)
                QTest::touchEvent(window, screen.get())
                    .release(0, finger(fingers, 0, 1))
                    .release(1, finger(fingers, 1, 1));
        };
        const auto tilted = [&] { return controller->currentPitch() - pitch; };
        const auto turned = [&] { return std::remainder(controller->yaw() - yaw, 360); };
        const auto zoomed = [&] { return controller->zoomLevel() - zoom; };

        for (const QPointF way : {QPointF(0, 0), {30, 0}, {5, 12}, {0, -40}}) {
            move({.way = way, .turn = 70, .scale = 1.6});
            QVERIFY(std::abs(turned()) > 20);
            QVERIFY(zoomed() > 0.2);
            QCOMPARE(tilted(), 0.);
        }

        for (const double angle : {0., 30., 90.}) {
            move({.angle = angle, .way = {8, -80}, .turn = 4, .scale = 1.05, .shaking = 2});
            QVERIFY2(tilted() > 8 && tilted() < 20, qPrintable(QString::number(tilted())));
            QCOMPARE(turned(), 0.);
            QCOMPARE(zoomed(), 0.);
            QCOMPARE(controller->pitch(), controller->currentPitch());
            move({.angle = angle, .way = {-8, 80}, .shaking = 2});
            QVERIFY2(tilted() < -8 && tilted() > -20, qPrintable(QString::number(tilted())));
            QCOMPARE(turned(), 0.);
            QCOMPARE(zoomed(), 0.);
            move({.angle = angle, .way = {8, -80}, .turn = 4, .scale = 1.05, .shaking = 2, .steps = 5});
            QVERIFY2(tilted() > 8 && tilted() < 20, qPrintable(QString::number(tilted())));
            QCOMPARE(turned(), 0.);
            QCOMPARE(zoomed(), 0.);

            /* only zooming, also if the thumb stays where it is or the hand moves up a bit */
            for (const Fingers &fingers :
                 {Fingers{.angle = angle, .turn = 5, .scale = 2, .shaking = 2},
                  Fingers{.angle = angle, .way = {0, -25}, .scale = 2, .shaking = 1},
                  Fingers{.angle = angle, .way = {0, 25}, .turn = -5, .scale = 0.5, .shaking = 1},
                  Fingers{.angle = angle, .way = {0, -25}, .scale = 2, .shaking = 1, .steps = 4},
                  Fingers{.angle = angle, .way = {0, 30}, .scale = 2, .steps = 2}}) {
                move(fingers);
                const double expected = std::log2(fingers.scale);
                QVERIFY2(
                    /* the first step only begins the gesture */
                    fingers.steps < 20 ? zoomed() / expected > 0.4 : std::abs(zoomed() / expected - 0.8) < 0.25,
                    qPrintable(QString("%1 of %2").arg(zoomed()).arg(expected)));
                QCOMPARE(turned(), 0.);
                QCOMPARE(tilted(), 0.);
            }
        }

        /* the first finger may already have moved the map when the second one comes */
        for (const QPoint before :
             {QPoint(-6, 0), {-12, 0}, {-24, 0}, {-40, 0}, {30, 0}, {0, -16}, {0, -40}, {0, 16}}) {
            for (const Fingers &fingers : {Fingers{.way = {0, -80}}, Fingers{.way = {0, 80}}, Fingers{.scale = 2}}) {
                controller->setZoomLevel(14);
                controller->changePitch(45 - controller->currentPitch());
                const QPoint pressed = finger(fingers, 0, 0);
                QTest::touchEvent(window, screen.get()).press(0, pressed - before);
                for (int i = 1; i <= 10; i++)
                    QTest::touchEvent(window, screen.get()).move(0, pressed - before + before * i / 10);
                yaw = controller->yaw();
                zoom = controller->zoomLevel();
                pitch = controller->currentPitch();
                QTest::touchEvent(window, screen.get()).move(0, pressed).press(1, finger(fingers, 1, 0));
                for (int i = 1; i <= 20; i++) {
                    QTest::touchEvent(window, screen.get())
                        .move(0, finger(fingers, 0, i / 20.0))
                        .move(1, finger(fingers, 1, i / 20.0));
                }
                QTest::touchEvent(window, screen.get())
                    .release(0, finger(fingers, 0, 1))
                    .release(1, finger(fingers, 1, 1));
                const QString values =
                    QString("%1 %2: %3 degrees, %4 levels").arg(before.x()).arg(before.y()).arg(tilted()).arg(zoomed());
                const bool zooms = fingers.scale != 1;
                QVERIFY2(zooms ? zoomed() > 0.5 : zoomed() == 0, qPrintable(values));
                QVERIFY2(
                    zooms ? tilted() == 0 : tilted() * -fingers.way.y() > 0 && std::abs(tilted()) > 10,
                    qPrintable(values));
                QCOMPARE(turned(), 0.);
            }
        }

        /* nothing is tilted if the thumb stays where it is */
        for (const int moving : {0, 1}) {
            const Fingers fingers;
            controller->changePitch(45 - controller->currentPitch());
            pitch = controller->currentPitch();
            const QPoint thumb = finger(fingers, 1 - moving, 0), other = finger(fingers, moving, 0);
            QTest::touchEvent(window, screen.get()).press(1 - moving, thumb).press(moving, other);
            for (int i = 1; i <= 20; i++)
                QTest::touchEvent(window, screen.get()).move(1 - moving, thumb).move(moving, other - QPoint(0, 4 * i));
            QTest::touchEvent(window, screen.get()).release(1 - moving, thumb).release(moving, other - QPoint(0, 80));
            QCOMPARE(tilted(), 0.);
        }

        /* the last finger moves a bit before it is lifted, that isn't a way to move the map */
        for (const int last : {0, 1}) {
            const Fingers fingers{.scale = 2};
            move(fingers, false);
            const QPoint position = finger(fingers, last, 1);
            QTest::touchEvent(window, screen.get())
                .move(last, position)
                .release(1 - last, finger(fingers, 1 - last, 1));
            const QPointF after = controller->camera().center;
            for (int i = 1; i <= 3; i++) QTest::touchEvent(window, screen.get()).move(last, position + QPoint(i, 0));
            QTest::touchEvent(window, screen.get()).release(last, position + QPoint(3, 0));
            QCOMPARE(controller->camera().center, after);
            /* the next one is */
            QTest::touchEvent(window, screen.get()).press(0, QPoint(200, 150));
            for (int i = 1; i <= 10; i++) QTest::touchEvent(window, screen.get()).move(0, QPoint(200 + 5 * i, 150));
            QTest::touchEvent(window, screen.get()).release(0, QPoint(250, 150));
            QVERIFY(controller->camera().center != after);
        }
    }

    void cleanupTestCase() {
        m_builder.reset();
        m_navit.stop();
    }
};

QTEST_MAIN(TestRenderer3d)
#include "testRenderer3d.moc"
