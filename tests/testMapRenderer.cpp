#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QRegularExpression>
#include <QTest>
#include <QtMath>
#include <array>
#include <cmath>
#include <memory>
#include <set>

#include "core/coordinates.h"
#include "gpu_fixture.h"
#include "label_picture.h"
#include "renderer3d/camera_director.h"
#include "renderer3d/map_renderer.h"
#include "renderer3d/mesh_buffer.h"
#include "renderer3d/tile_selection.h"
#include "test_fonts.h"

static constexpr QSize image_size(800, 600);
static const QPointF map_center(10000, 6000000);

/** Graphics hardware with a texture to draw to */
class Canvas {
   public:
    /** @return `nullptr` if the interface isn't available */
    static std::unique_ptr<Canvas> create(const QByteArray &api) {
        auto ret = std::make_unique<Canvas>();
        ret->m_gpu = Gpu::create(api);
        if (!ret->m_gpu || !ret->setSamples(1)) return nullptr;
        return ret;
    }

    /** Make another target, which has a different format if the number of samples is another one */
    bool setSamples(int samples, QSize size = image_size) {
        m_target = TextureTarget::create(rhi(), size, samples);
        return m_target != nullptr;
    }

    QRhi *rhi() const { return m_gpu->rhi(); }

    /** @return The image, or an empty one if it couldn't be drawn */
    QImage draw(MapRenderer &renderer) {
        QRhiCommandBuffer *commands = nullptr;
        if (rhi()->beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess) return {};
        renderer.render(rhi(), commands, m_target->target());
        m_target->read(rhi(), commands);
        if (rhi()->endOffscreenFrame() != QRhi::FrameOpSuccess) return {};
        return m_target->image(rhi());
    }

   private:
    std::unique_ptr<Gpu> m_gpu;
    std::unique_ptr<TextureTarget> m_target; /**< Released first */
};

static MapCamera make_camera(double zoom, double yaw = 0, double pitch = 0) {
    return {.center = map_center, .zoom = zoom, .yaw = yaw, .pitch = pitch, .viewport = QSizeF(image_size)};
}

static MeshData to_mesh_data(const MeshBuffer &mesh) {
    MeshData ret;
    ret.vertices = mesh.vertexData();
    ret.indices = mesh.indexData();
    return ret;
}

/** Add a square on the ground. Its center is a map coordinate. */
static void add_square(MeshBuffer &mesh, const TileKey &key, QPointF center, double size, const QColor &color) {
    const QPointF p = center - key.origin();
    mesh.setPaint(color);
    mesh.addRectangle(p.x() - size / 2, p.y() - size / 2, p.x() + size / 2, p.y() + size / 2);
}

/** The brightest walls have the colour `blue` with these, and the roofs are red */
static const BuildingColors red_and_blue{.roof = Qt::red, .wall = QColor(0, 0, 200)};
static const QColor blue(0, 0, 184);
static constexpr float bright = MeshBuffer::wall(1);

/** Add a square with a height and with one of the shades of buildings */
static void add_roof(
    MeshBuffer &mesh, const TileKey &key, QPointF center, double size, float height, float shade = MeshBuffer::roof) {
    const QPointF p = center - key.origin();
    const float x0 = p.x() - size / 2, x1 = p.x() + size / 2, z0 = -(p.y() - size / 2), z1 = -(p.y() + size / 2);
    mesh.setShade(shade);
    for (const QVector3D &v :
         {QVector3D(x0, height, z0),
          {x1, height, z0},
          {x1, height, z1},
          {x0, height, z0},
          {x1, height, z1},
          {x0, height, z1}})
        mesh.addVertex(v);
}

/** Add a building without a floor. Its roof and the wall in the south are what a camera sees that looks north. */
static void add_building(MeshBuffer &mesh, const TileKey &key, const QRectF &plan, float height) {
    const QPointF p = plan.topLeft() - key.origin(), q = plan.bottomRight() - key.origin();
    const float x0 = p.x(), x1 = q.x(), z0 = -p.y(), z1 = -q.y();
    const std::array<uint32_t, 6> indices = {0, 1, 2, 0, 2, 3};
    mesh.setShade(MeshBuffer::roof);
    mesh.addTriangles(
        std::array<QVector3D, 4>{{{x0, height, z0}, {x1, height, z0}, {x1, height, z1}, {x0, height, z1}}}, indices);
    mesh.setShade(bright);
    for (const float z : {z0, z1})
        mesh.addTriangles(
            std::array<QVector3D, 4>{{{x0, 0, z}, {x1, 0, z}, {x1, height, z}, {x0, height, z}}}, indices);
}

static TileMeshes make_tile(
    quint64 id, const TileKey &key, const MeshBuffer &ground, const MeshBuffer &buildings = MeshBuffer()) {
    return {
        .id = id, .key = key, .visible = true, .ground = to_mesh_data(ground), .buildings = to_mesh_data(buildings)};
}

static std::shared_ptr<const RouteRibbon> make_ribbon(const RoutePath &path) {
    return std::make_shared<const RouteRibbon>(std::vector<RoutePath>{path});
}

/** The colour at a position, or an invalid one outside of the image */
static QColor color_at(const QImage &image, std::optional<QPointF> position) {
    if (!position || !image.rect().contains(position->toPoint())) return {};
    return image.pixelColor(position->toPoint());
}

/** While it exists, the shaders can't be loaded. Pipelines that are already there still work. */
class MissingShaders {
   public:
    MissingShaders() { Q_CLEANUP_RESOURCE(map_shaders); }
    ~MissingShaders() { Q_INIT_RESOURCE(map_shaders); }
    Q_DISABLE_COPY_MOVE(MissingShaders)
};

/**
 * Draws to a texture, without a window and without Qt Quick
 */
class TestMapRenderer : public QObject {
    Q_OBJECT

   private slots:
    void initTestCase() { QVERIFY(load_test_fonts()); }

    void init() { Gpu::checkReleases(); }

    void shadersAreThere() {
        for (const char *name :
             {"building.vert", "building.frag", "tile.vert", "tile.frag", "ribbon.vert", "ribbon.frag", "fade.vert",
              "fade.frag", "label.vert", "label.frag", "free.vert", "free.frag"}) {
            QFile file(QString(":/NavitGUI/shaders/%1.qsb").arg(name));
            QVERIFY2(file.open(QIODevice::ReadOnly), name);
            QVERIFY2(QShader::fromSerialized(file.readAll()).isValid(), name);
        }
    }

    void buildingsRiseWithThePitch() {
        QCOMPARE(MapRenderer::buildingRise(0), 0.f);
        QVERIFY(MapRenderer::buildingRise(10) > 0 && MapRenderer::buildingRise(10) < 1);
        QCOMPARE(MapRenderer::buildingRise(60), 1.f);
    }

    /** Doesn't need graphics hardware */
    void buffersBelongToTheTilesInMemory() {
        const std::unique_ptr<Canvas> gpu = Canvas::create("null");
        QVERIFY(gpu);
        const TileKey key = TileKey::at(map_center, 16);
        MeshBuffer ground;
        add_square(ground, key, map_center, 20, Qt::red);
        std::vector<TileMeshes> tiles = {
            make_tile(1, key, ground), make_tile(2, key.parent(), ground), make_tile(3, key.child(0), MeshBuffer())};
        tiles[1].visible = false;

        MapRenderer renderer;
        const auto draw = [&](const std::vector<TileMeshes> &shown) {
            renderer.setFrame({.camera = make_camera(16), .background = Qt::white, .tiles = shown});
            return !gpu->draw(renderer).isNull();
        };
        QVERIFY(draw({}));
        QCOMPARE(renderer.tileCount(), size_t(0));
        /* one that was never shown doesn't need any */
        QVERIFY(draw(tiles));
        QCOMPARE(renderer.tileCount(), size_t(2));
        /* one that isn't shown any more keeps them */
        tiles[1].visible = true;
        tiles[0].visible = false;
        QVERIFY(draw(tiles));
        QCOMPARE(renderer.tileCount(), size_t(3));
        /* a tile was built again */
        tiles[1].id = 4;
        tiles.pop_back();
        QVERIFY(draw(tiles));
        QCOMPARE(renderer.tileCount(), size_t(2));
        QVERIFY(draw({}));
        QCOMPARE(renderer.tileCount(), size_t(0));
    }

    void placesAreWhereTheCameraShowsThem_data() { Gpu::addApis(); }
    void placesAreWhereTheCameraShowsThem() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        MapRenderer renderer;
        quint64 id = 0;
        for (const double zoom : {12., 16.3, 19.}) {
            for (const double yaw : {0., 77., 250.}) {
                for (const double pitch : {0., 30., 60.}) {
                    const MapCamera camera = make_camera(zoom, yaw, pitch);
                    const TileKey key = TileKey::at(map_center, 14);
                    /* all of them have another colour */
                    const std::array<std::pair<QPointF, QColor>, 4> places = {
                        {{{400, 300}, QColor(255, 0, 0)},
                         {{100, 500}, QColor(1, 2, 3)},
                         {{700, 250}, QColor(17, 230, 99)},
                         {{250, 200}, QColor(0, 0, 255)}}};
                    MeshBuffer ground;
                    for (const auto &[position, color] : places) {
                        /* a few pixels large, also if it is further away */
                        const double size = 16 * camera.resolution();
                        add_square(ground, key, *camera.screenToGround(position), size, color);
                    }
                    renderer.setFrame(
                        {.camera = camera,
                         .background = QColor(200, 210, 220),
                         .tiles = {make_tile(++id, key, ground)}});
                    const QImage image = gpu->draw(renderer);
                    QCOMPARE(image.size(), image_size);
                    for (const auto &[position, color] : places) {
                        const QString message = QString("zoom %1 yaw %2 pitch %3: %4 instead of %5")
                                                    .arg(zoom)
                                                    .arg(yaw)
                                                    .arg(pitch)
                                                    .arg(color_at(image, position).name(), color.name());
                        QVERIFY2(color_at(image, position) == color, qPrintable(message));
                    }
                    QCOMPARE(color_at(image, QPointF(400, 400)), QColor(200, 210, 220));
                }
            }
        }
    }

    void groundIsDrawnInOrder_data() { Gpu::addApis(); }
    void groundIsDrawnInOrder() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 40);
        const TileKey key = TileKey::at(map_center, 16);
        const QPointF left = *camera.screenToGround({300, 300}), right = *camera.screenToGround({500, 300});
        const double size = 40 * camera.resolution();
        /* what is added last is on top */
        MeshBuffer detailed;
        add_square(detailed, key, left, size, Qt::red);
        add_square(detailed, key, left, size / 2, Qt::green);
        /* a tile with less details is below the others, wherever it is in the list */
        MeshBuffer coarse;
        add_square(coarse, key.parent(), left, size, Qt::blue);
        add_square(coarse, key.parent(), right, size, Qt::blue);
        MapRenderer renderer;
        for (const bool detailed_first : {true, false}) {
            std::vector<TileMeshes> tiles = {make_tile(1, key, detailed), make_tile(2, key.parent(), coarse)};
            if (!detailed_first) std::swap(tiles[0], tiles[1]);
            renderer.setFrame({.camera = camera, .background = Qt::white, .tiles = tiles});
            const QImage image = gpu->draw(renderer);
            QCOMPARE(color_at(image, QPointF(300, 300)), QColor(Qt::green));
            QCOMPARE(color_at(image, camera.groundToScreen(left + QPointF(size * 0.4, 0))), QColor(Qt::red));
            QCOMPARE(color_at(image, QPointF(500, 300)), QColor(Qt::blue));
            QCOMPARE(color_at(image, QPointF(400, 300)), QColor(Qt::white));
        }
    }

    void dashedLinesHaveGaps_data() { Gpu::addApis(); }
    void dashedLinesHaveGaps() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16);
        const TileKey key = TileKey::at(map_center, 14);
        const double pixel = camera.resolution();
        const QPointF start = *camera.screenToGround({200, 300}) - key.origin();
        MeshBuffer ground;
        ground.setPaint(Qt::black, 0.5);
        RibbonBuilder(ground, {.width = 10 * pixel, .patternLength = 40 * pixel})
            .addLine(
                std::array<std::array<double, 2>, 2>{{{start.x(), start.y()}, {start.x() + 400 * pixel, start.y()}}});
        MapRenderer renderer;
        renderer.setFrame({.camera = camera, .background = Qt::white, .tiles = {make_tile(1, key, ground)}});
        const QImage image = gpu->draw(renderer);
        for (int x = 200; x < 600; x += 40) {
            QCOMPARE(color_at(image, QPointF(x + 10, 300)), QColor(Qt::black));
            QCOMPARE(color_at(image, QPointF(x + 30, 300)), QColor(Qt::white));
        }
    }

    void buildingsHaveAHeight_data() { Gpu::addApis(); }
    void buildingsHaveAHeight() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 16);
        const QPointF far_place = map_center + QPointF(0, 30);
        MapRenderer renderer;
        /* the closer one hides the other one, whichever is drawn first */
        for (const bool closer_first : {true, false}) {
            MeshBuffer ground, buildings;
            add_square(ground, key, map_center, 100, Qt::white);
            if (closer_first) add_roof(buildings, key, map_center, 20, 60);
            add_roof(buildings, key, far_place, 30, 20, bright);
            if (!closer_first) add_roof(buildings, key, map_center, 20, 60);
            const std::vector<TileMeshes> tiles = {make_tile(closer_first ? 1 : 2, key, ground, buildings)};
            const auto draw = [&](double pitch, bool show) {
                renderer.setFrame(
                    {.camera = make_camera(16, 0, pitch),
                     .background = Qt::gray,
                     .buildings = red_and_blue,
                     .showBuildings = show,
                     .tiles = tiles});
                return gpu->draw(renderer);
            };
            const QImage flat = draw(0, true);
            QCOMPARE(color_at(flat, QPointF(400, 300)), QColor(Qt::white));
            for (const double pitch : {15., 50.}) {
                const MapCamera camera = make_camera(16, 0, pitch);
                const float rise = MapRenderer::buildingRise(pitch);
                const std::optional<QPointF> roof = camera.groundToScreen(map_center, 60 * rise);
                const QImage tilted = draw(pitch, true);
                QCOMPARE(color_at(tilted, roof), QColor(Qt::red));
                QCOMPARE(color_at(tilted, camera.groundToScreen(far_place + QPointF(13, 0), 20 * rise)), blue);
                /* only the ground without them */
                const QImage hidden = draw(pitch, false);
                QCOMPARE(color_at(hidden, camera.groundToScreen(far_place)), QColor(Qt::white));
            }
        }
    }

    void colorsOfBuildingsCanChange_data() { Gpu::addApis(); }
    /** By day and by night with the same tiles */
    void colorsOfBuildingsCanChange() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 16);
        const QPointF roof = map_center + QPointF(-30, 0), wall = map_center + QPointF(30, 0);
        const QPointF dark_wall = map_center + QPointF(0, 40);
        MeshBuffer buildings;
        add_roof(buildings, key, roof, 20, 10);
        add_roof(buildings, key, wall, 20, 10, MeshBuffer::wall(1));
        add_roof(buildings, key, dark_wall, 20, 10, MeshBuffer::wall(0));
        const std::vector<TileMeshes> tiles = {make_tile(1, key, MeshBuffer(), buildings)};
        const MapCamera camera = make_camera(16, 0, 45);
        MapRenderer renderer;
        const auto shows = [&](const BuildingColors &colors) {
            renderer.setFrame({.camera = camera, .background = Qt::gray, .buildings = colors, .tiles = tiles});
            const QImage image = gpu->draw(renderer);
            const auto is_shaded = [&](QPointF place, double light) {
                const QColor color = color_at(image, camera.groundToScreen(place, 10));
                return std::abs(color.red() - colors.wall.red() * light) <= 1 &&
                       std::abs(color.green() - colors.wall.green() * light) <= 1 &&
                       std::abs(color.blue() - colors.wall.blue() * (light + 0.02)) <= 1;
            };
            return color_at(image, camera.groundToScreen(roof, 10)) == colors.roof && is_shaded(wall, 0.9) &&
                   is_shaded(dark_wall, 0.72);
        };
        QVERIFY(shows({.roof = QColor(200, 100, 50), .wall = QColor(100, 200, 250)}));
        const quint64 uploads = renderer.uploadCount();
        QVERIFY(shows({.roof = QColor(20, 10, 5), .wall = QColor(10, 20, 25)}));
        QVERIFY(shows(BuildingColors::usual(true)));
        QCOMPARE(renderer.uploadCount(), uploads);
    }

    void routesHaveAWidthOnTheScreen_data() { Gpu::addApis(); }
    void routesHaveAWidthOnTheScreen() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 14);
        MeshBuffer ground;
        add_square(ground, key, map_center, 4000, Qt::white);
        const QColor line(1, 100, 200), border(9, 8, 77);
        /* from the west to the center, and from there to the north */
        const MapRenderer::Route route{
            make_ribbon({map_center - QPointF(1000, 0), map_center, map_center + QPointF(0, 1000)}), line, border};
        MapRenderer renderer;
        quint64 uploads = 0;
        for (const double zoom : {15., 18.5}) {
            renderer.setFrame(
                {.camera = make_camera(zoom),
                 .background = Qt::gray,
                 .tiles = {make_tile(1, key, ground)},
                 .routes = {route}});
            const QImage image = gpu->draw(renderer);
            for (const int side : {-1, 1}) {
                QCOMPARE(color_at(image, QPointF(200, 300 + side * 4)), line);
                QCOMPARE(color_at(image, QPointF(200, 300 + side * 6.5)), border);
                QCOMPARE(color_at(image, QPointF(200, 300 + side * 9)), QColor(Qt::white));
                QCOMPARE(color_at(image, QPointF(400 + side * 4, 200)), line);
                QCOMPARE(color_at(image, QPointF(400 + side * 6.5, 200)), border);
                QCOMPARE(color_at(image, QPointF(400 + side * 9, 200)), QColor(Qt::white));
            }
            /* the outer side of the bend is round */
            QCOMPARE(color_at(image, QPointF(402, 302)), line);
            QCOMPARE(color_at(image, QPointF(407, 307)), QColor(Qt::white));
            /* nothing has to be built or uploaded again when the map is zoomed */
            if (!uploads) uploads = renderer.uploadCount();
            QCOMPARE(renderer.uploadCount(), uploads);
        }
    }

    void drivenPartIsHidden_data() { Gpu::addApis(); }
    /** The same image as with a ribbon of the part that is still ahead, but without building or uploading one */
    void drivenPartIsHidden() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        /* around a block, and on over the place where it began. The start is far away, in another part. */
        const RoutePath path = {map_center - QPointF(100000, 100), map_center + QPointF(-200, -100),
                                map_center + QPointF(-200, 100),   map_center + QPointF(200, 100),
                                map_center + QPointF(200, 0),      map_center + QPointF(-300, 0)};
        const std::shared_ptr<const RouteRibbon> all = make_ribbon(path);
        QVERIFY(all->parts.size() > 1);
        /* an alternative has its own start */
        const std::shared_ptr<const RouteRibbon> other = make_ribbon({map_center, map_center + QPointF(0, 300)});
        const RouteRibbon::Start other_start = other->startAt({0, 0, map_center + QPointF(0, 150)});
        MapRenderer renderer, expected_renderer;
        for (const double pitch : {0., 60.}) {
            QImage last;
            const auto draw = [&](MapRenderer &r, const MapRenderer::Route &route, const MapRenderer::Route &below) {
                r.setFrame({.camera = make_camera(14.5, 10, pitch), .background = Qt::white, .routes = {below, route}});
                return gpu->draw(r);
            };
            for (size_t point = 0; point + 1 < path.size(); point++) {
                for (const double part : {0., 0.31, 0.9985}) {
                    const QPointF position = path[point] + (path[point + 1] - path[point]) * part;
                    RoutePath ahead(path.begin() + point, path.end());
                    ahead.front() = position;
                    const QImage expected = draw(
                        expected_renderer, {make_ribbon(ahead), Qt::blue, Qt::red},
                        {make_ribbon({map_center + QPointF(0, 150), map_center + QPointF(0, 300)}), Qt::green,
                         Qt::gray});
                    const QImage image = draw(
                        renderer, {all, Qt::blue, Qt::red, all->startAt({0, point, position})},
                        {other, Qt::green, Qt::gray, other_start});
                    int different = 0;
                    for (int y = 0; y < image.height(); y++) {
                        for (int x = 0; x < image.width(); x++) different += image.pixel(x, y) != expected.pixel(x, y);
                    }
                    /* the positions are rounded in another way, they are relative to another origin */
                    QVERIFY2(
                        different <= 30,
                        qPrintable(QString("%1 %2 %3: %4").arg(pitch).arg(point).arg(part).arg(different)));
                    if (point > 0 && part > 0)
                        QVERIFY2(image != last, qPrintable(QString("%1 %2 %3").arg(pitch).arg(point).arg(part)));
                    last = image;
                }
            }
        }
        QCOMPARE(renderer.uploadCount(), quint64(4));
        /* there is nothing left at the end */
        renderer.setFrame(
            {.camera = make_camera(14.5),
             .background = Qt::white,
             .routes = {{all, Qt::blue, Qt::red, all->startAt({0, path.size() - 1, path.back()})}}});
        MapRenderer empty;
        empty.setFrame({.camera = make_camera(14.5), .background = Qt::white});
        QCOMPARE(gpu->draw(renderer), gpu->draw(empty));
    }

    void routesAreBetweenTheGroundAndTheBuildings_data() { Gpu::addApis(); }
    void routesAreBetweenTheGroundAndTheBuildings() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 50);
        const TileKey key = TileKey::at(map_center, 14);
        const QPointF west(-40, 0), north(0, 40);
        MeshBuffer ground, buildings;
        add_square(ground, key, map_center, 1000, Qt::white);
        add_roof(buildings, key, map_center + west, 20, 10);
        MapRenderer renderer;
        renderer.setFrame(
            {.camera = camera,
             .background = Qt::gray,
             .buildings = red_and_blue,
             .tiles = {make_tile(1, key, ground, buildings)},
             /* two routes that cross each other, the last one is on top */
             .routes = {
                 {make_ribbon({map_center - north * 3, map_center + north * 3}), Qt::blue, Qt::darkBlue},
                 {make_ribbon({map_center + west * 3, map_center - west * 3}), Qt::green, Qt::darkGreen}}});
        const QImage image = gpu->draw(renderer);
        QCOMPARE(color_at(image, camera.groundToScreen(map_center)), QColor(Qt::green));
        QCOMPARE(color_at(image, camera.groundToScreen(map_center + north)), QColor(Qt::blue));
        QCOMPARE(color_at(image, camera.groundToScreen(map_center + west * 2.5)), QColor(Qt::green));
        QCOMPARE(color_at(image, camera.groundToScreen(map_center + west, 10)), QColor(Qt::red));
        QCOMPARE(color_at(image, camera.groundToScreen(map_center + west * 2.5 + north)), QColor(Qt::white));
    }

    void longRouteIsExactAtItsEnd_data() { Gpu::addApis(); }
    void longRouteIsExactAtItsEnd() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        /* 1500 km with a street that leads to the center from the south */
        RoutePath path;
        for (int i = 300; i > 0; i--) path.push_back(map_center - QPointF(4000.0 * i, 3000.0 * i));
        path.push_back(map_center - QPointF(0, 100));
        path.push_back(map_center);
        MapRenderer renderer;
        renderer.setFrame(
            {.camera = make_camera(19),
             .background = Qt::white,
             .routes = {{make_ribbon(path), Qt::blue, Qt::darkBlue}}});
        const QImage image = gpu->draw(renderer);
        int line = 0, border = 0;
        for (int x = 0; x < image.width(); x++) {
            line += image.pixelColor(x, 500) == QColor(Qt::blue);
            border += image.pixelColor(x, 500) == QColor(Qt::darkBlue);
        }
        QCOMPARE(line, 10);
        QCOMPARE(border, 6);
        QCOMPARE(color_at(image, QPointF(400 - 4, 302)), QColor(Qt::blue));
        QCOMPARE(color_at(image, QPointF(400 + 4, 302)), QColor(Qt::blue));
        QCOMPARE(color_at(image, QPointF(400, 298)), QColor(Qt::white));
    }

    void buildingsDontHideTheRouteOrTheVehicle_data() { Gpu::addApis(); }
    void buildingsDontHideTheRouteOrTheVehicle() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 65);
        const TileKey key = TileKey::at(map_center, 14);
        /* the route goes to the north, and turns behind the buildings */
        const QPointF turn = map_center + QPointF(0, 60), east(60, 0), vehicle = map_center - QPointF(70, 30);
        const QRectF close(map_center + QPointF(15, 20), QSizeF(70, 14)), second = close.translated(0, 18);
        const QRectF at_vehicle(vehicle + QPointF(-30, -30), QSizeF(60, 16)),
            beside(map_center + QPointF(-90, 60), QSizeF(20, 20));
        MeshBuffer ground;
        add_square(ground, key, map_center, 1000, Qt::white);
        QImage expected;
        MapRenderer renderer;
        quint64 id = 1;
        for (const int samples : {1, 4}) {
            QVERIFY(gpu->setSamples(samples));
            for (const std::vector<QRectF> &plans :
                 {std::vector{close, at_vehicle, beside},
                  {close, second, at_vehicle, beside},
                  {beside, at_vehicle, second, close}}) {
                MeshBuffer buildings;
                for (const QRectF &plan : plans) add_building(buildings, key, plan, 30);
                const TileMeshes tile = make_tile(id++, key, ground, buildings);
                const auto draw = [&](bool fade, bool is_free, bool show = true) {
                    renderer.setFrame(
                        {.camera = camera,
                         .background = Qt::white,
                         .buildings = red_and_blue,
                         .showBuildings = show,
                         .fadeBuildings = fade,
                         .tiles = {tile},
                         .routes =
                             {{make_ribbon({map_center - QPointF(0, 20), turn, turn + east * 2}),
                               Qt::green,
                               Qt::darkGreen,
                               {},
                               is_free}},
                         .vehicle = MapRenderer::Vehicle{vehicle, 0}});
                    return gpu->draw(renderer);
                };
                const QImage before = draw(false, true), after = draw(true, true), nothing = draw(true, true, false);
                const QImage other = draw(true, false);
                for (const QPointF &place : {turn + east * 0.5, turn + east}) {
                    const std::optional<QPointF> position = camera.groundToScreen(place);
                    const QColor there = color_at(nothing, position), hidden = color_at(before, position);
                    /* the wall or the roof, and a fifth of it with the one that is in front */
                    QVERIFY(hidden == QColor(Qt::red) || hidden == blue);
                    const QColor shown = color_at(after, position);
                    const auto is_mixed = [&](int a, int b, int c) { return std::abs(a - (b * 0.2 + c * 0.8)) <= 4; };
                    QVERIFY2(
                        is_mixed(shown.red(), hidden.red(), there.red()) &&
                            is_mixed(shown.green(), hidden.green(), there.green()) &&
                            is_mixed(shown.blue(), hidden.blue(), there.blue()),
                        qPrintable(shown.name() + ", " + hidden.name() + ", " + there.name()));
                    /* only for the route that is driven */
                    QCOMPARE(color_at(other, position), hidden);
                }
                /* nothing is in front of the vehicle, also not where a wall begins */
                for (const QPointF &pixels : {QPointF(2, 14), {5, 0}, {-5, 0}, {13, -14}, {-13, -14}}) {
                    const auto position = camera.groundToScreen(vehicle + pixels * camera.resolution());
                    const QColor there = color_at(nothing, position), hidden = color_at(before, position);
                    QVERIFY(there != QColor(Qt::white) && (hidden == QColor(Qt::red) || hidden == blue));
                    QCOMPARE(color_at(after, position), there);
                }
                /* the others stay as they are */
                const std::optional<QPointF> roof = camera.groundToScreen(beside.center(), 30);
                QCOMPARE(color_at(before, roof), QColor(Qt::red));
                QCOMPARE(color_at(after, roof), QColor(Qt::red));
                /* whichever is drawn first, and however many there are behind the first one */
                if (plans.size() == 4) {
                    if (expected.isNull()) expected = after;
                    /* not every driver draws the same picture twice, but a wall that is missing changes a large part */
                    int different = 0;
                    for (int y = 0; y < after.height(); y++) {
                        for (int x = 0; x < after.width(); x++) {
                            const QColor a = after.pixelColor(x, y), b = expected.pixelColor(x, y);
                            different += std::abs(a.red() - b.red()) + std::abs(a.blue() - b.blue()) > 40;
                        }
                    }
                    QVERIFY2(
                        different <= after.width() * after.height() / 1000, qPrintable(QString::number(different)));
                }
            }
            expected = {};
        }
    }

    void lowHousesDontHideTheNextTurn_data() { Gpu::addApis(); }
    /** Most buildings have no more than two floors, and they are close to the street */
    void lowHousesDontHideTheNextTurn() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        struct View {
            QSize size;
            double zoom, pitch;
            double distance; /**< From the vehicle to the turn, in meters */
        };
        /* tilted by hand, the turn is far away then */
        std::vector<View> views = {
            {{800, 600}, 17, 75, 150},
            {{800, 600}, 17, 75, 200},
            {{1280, 720}, 18, 75, 150},
            {{800, 600}, 16, 60, 250}};
        /* what the program shows by itself */
        for (const double speed : {40., 50., 60., 80.}) {
            const CameraDirector::View view = CameraDirector::viewForSpeed(speed);
            for (const QSize size : {QSize(800, 480), QSize(1280, 720), QSize(1920, 1080)})
                views.push_back({size, view.zoom, view.pitch, 60});
        }
        const double meter = mercator_scale(map_center.y());
        const TileKey key = TileKey::at(map_center, 14);
        const QPointF turn = map_center, last = turn + QPointF(200, 0) * meter;
        MeshBuffer ground, buildings;
        add_square(ground, key, map_center, 2000, Qt::white);
        /* the street has a width of 12 m */
        add_building(buildings, key, QRectF(turn + QPointF(6, -14) * meter, QSizeF(194, 8) * meter), 7 * meter);
        const TileMeshes tile = make_tile(1, key, ground, buildings);
        MapRenderer renderer;
        for (const auto &[size, zoom, pitch, distance] : views) {
            QVERIFY(gpu->setSamples(4, size));
            MapCamera camera{.center = map_center, .zoom = zoom, .pitch = pitch, .viewport = QSizeF(size)};
            /* also while it moves */
            for (double moved = 0; moved < 2; moved += 0.7) {
                const QPointF vehicle = turn - QPointF(0, distance - moved) * meter;
                camera.moveTo(vehicle, {size.width() / 2., size.height() * 0.72});
                const auto draw = [&](bool fade, bool show) {
                    renderer.setFrame(
                        {.camera = camera,
                         .background = Qt::white,
                         .buildings = red_and_blue,
                         .showBuildings = show,
                         .fadeBuildings = fade,
                         .tiles = {tile},
                         .routes =
                             {{make_ribbon({vehicle, turn, last}), QColor(0, 220, 0), QColor(0, 220, 0), {}, true}},
                         .vehicle = MapRenderer::Vehicle{vehicle, 0}});
                    return gpu->draw(renderer);
                };
                const QImage nothing = draw(true, false), before = draw(false, true), after = draw(true, true);
                int places = 0;
                for (double x = 15; x < 100; x += 5) {
                    const std::optional<QPointF> position = camera.groundToScreen(turn + QPointF(x, 0) * meter);
                    if (color_at(nothing, position).green() < 100) continue; /* beside the picture */
                    places++;
                    /* the buildings have no green */
                    QCOMPARE(color_at(before, position).green(), 0);
                    const double part = double(color_at(after, position).green()) / color_at(nothing, position).green();
                    QVERIFY2(
                        part > 0.75, qPrintable(QString("%1 m: %2, zoom %3, pitch %4, height %5")
                                                    .arg(x)
                                                    .arg(part)
                                                    .arg(zoom)
                                                    .arg(pitch)
                                                    .arg(size.height())));
                }
                QVERIFY(places >= 3);
            }
        }
    }

    void longBuildingsKeepTheirShape_data() { Gpu::addApis(); }
    /** Also if some of their corners are far below the picture */
    void longBuildingsKeepTheirShape() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const double meter = mercator_scale(map_center.y());
        const TileKey key = TileKey::at(map_center, 14);
        MapRenderer renderer;
        for (const double moved : {0., 20., 40., 60.}) {
            MeshBuffer buildings;
            add_building(
                buildings, key, QRectF(map_center + QPointF(8, moved - 100) * meter, QSizeF(15, 120) * meter),
                12 * meter);
            const auto draw = [&](bool fade) {
                renderer.setFrame(
                    {.camera = make_camera(17, 0, 45),
                     .background = Qt::white,
                     .buildings = red_and_blue,
                     .fadeBuildings = fade,
                     .tiles = {make_tile(quint64(moved) + 1, key, MeshBuffer(), buildings)}});
                return gpu->draw(renderer);
            };
            const QImage expected = draw(false), image = draw(true);
            QVERIFY(expected.pixelColor(700, 300) == QColor(Qt::red));
            int different = 0;
            for (int y = 0; y < image.height(); y++) {
                for (int x = 0; x < image.width(); x++)
                    different += std::abs(image.pixelColor(x, y).green() - expected.pixelColor(x, y).green()) > 2;
            }
            QCOMPARE(different, 0);
        }
    }

    void buildingsAtTheCameraDisappear_data() { Gpu::addApis(); }
    void buildingsAtTheCameraDisappear() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 14);
        const MapCamera camera = make_camera(17, 0, 75);
        /* all of them are higher than the camera */
        const double height = 2 * camera.scenePosition(camera.center).y();
        MapRenderer renderer;
        quint64 id = 1;
        const auto draw = [&](const std::vector<double> &depths) {
            MeshBuffer buildings;
            for (const double depth : depths) {
                /* so far away from the camera, as a part of the distance to the center */
                const double y = (depth - 1) * camera.distance() / std::sin(qDegreesToRadians(camera.pitch));
                add_building(buildings, key, QRectF(map_center + QPointF(-100, y), QSizeF(200, 0.5)), height);
            }
            renderer.setFrame(
                {.camera = camera,
                 .background = Qt::white,
                 .buildings = red_and_blue,
                 .fadeBuildings = true,
                 .tiles = {make_tile(id++, key, MeshBuffer(), buildings)}});
            return color_at(gpu->draw(renderer), QPointF(400, 250));
        };
        QCOMPARE(draw({1}), blue);
        QCOMPARE(draw({0.12}), QColor(Qt::white));
        /* what is behind it is still there */
        QCOMPARE(draw({0.12, 1}), blue);
        /* it doesn't end suddenly, and only the first of several ones can be seen, although it is drawn last */
        const QColor first = draw({0.24});
        QVERIFY2(first.red() > 30 && first.red() < 225, qPrintable(first.name()));
        QCOMPARE(draw({0.32, 0.28, 0.24}), first);
    }

    void buildingsAppearStepByStep_data() { Gpu::addApis(); }
    /** Nothing may flicker when the route moves on the screen */
    void buildingsAppearStepByStep() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 65);
        const TileKey key = TileKey::at(map_center, 14);
        MeshBuffer buildings;
        add_building(buildings, key, QRectF(map_center + QPointF(-300, -10), QSizeF(600, 20)), 20);
        const std::vector<TileMeshes> tiles = {make_tile(1, key, MeshBuffer(), buildings)};
        MapRenderer renderer;
        int last = 0, first = -1;
        for (double offset = 0; offset < 40; offset += 0.25) {
            const QPointF side(offset, 0), north(0, 200);
            renderer.setFrame(
                {.camera = camera,
                 .background = Qt::black,
                 .buildings = red_and_blue,
                 .fadeBuildings = true,
                 .tiles = tiles,
                 .routes = {
                     {make_ribbon({map_center + side - north, map_center + side + north}),
                      Qt::black,
                      Qt::black,
                      {},
                      true}}});
            const int red = color_at(gpu->draw(renderer), camera.groundToScreen(map_center, 20)).red();
            if (first < 0) last = first = red;
            QVERIFY2(
                red >= last - 1 && red <= last + 12,
                qPrintable(QString("%1: %2 after %3").arg(offset).arg(red).arg(last)));
            last = red;
        }
        QVERIFY2(std::abs(first - 51) <= 2, qPrintable(QString::number(first)));
        QCOMPARE(last, 255);
    }

    void buildingsEndBeforeTheTilesWithoutThem() {
        for (const QSizeF size : {QSizeF(1280, 720), QSizeF(800, 480), QSizeF(480, 800)}) {
            for (double zoom = 14.6; zoom < 18; zoom += 0.17) {
                for (const double pitch : {25., 45., 60., 75.}) {
                    for (double yaw = 0; yaw < 360; yaw += 23) {
                        MapCamera camera = make_camera(zoom, yaw, pitch);
                        camera.viewport = size;
                        const double end = MapRenderer::buildingEnd(camera);
                        for (const TileKey &key : select_tiles(camera)) {
                            if (key.lod >= TileBuilder::min_building_lod) continue;
                            for (int i = 0; i < 4; i++) {
                                const QPointF corner =
                                    key.origin() + QPointF((i & 1) * key.size(), (i >> 1) * key.size());
                                QVERIFY2(
                                    camera.depth(corner) > end - 0.01,
                                    qPrintable(QString("%1 %2 %3").arg(zoom).arg(pitch).arg(yaw)));
                            }
                        }
                    }
                }
            }
        }
    }

    void farBuildingsEndAsTheirGroundPlan_data() { Gpu::addApis(); }
    void farBuildingsEndAsTheirGroundPlan() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 75);
        const TileKey key = TileKey::at(map_center, 12);
        BuildingColors colors = red_and_blue;
        colors.plan = QColor(0, 0, 0);
        MapRenderer renderer;
        int last_height = 1000;
        for (const double part : {0.5, 0.75, 0.85, 0.95, 1.02}) {
            /* so far away from the camera */
            const QPointF place = map_center + QPointF(
                                                   0, (MapRenderer::buildingEnd(camera) * part - camera.distance()) /
                                                          std::sin(qDegreesToRadians(camera.pitch)));
            MeshBuffer buildings;
            add_building(buildings, key, QRectF(place, QSizeF(80, 6)), 20);
            renderer.setFrame(
                {.camera = camera,
                 .background = Qt::white,
                 .buildings = colors,
                 .fadeBuildings = true,
                 .tiles = {make_tile(quint64(part * 100), key, MeshBuffer(), buildings)}});
            const QImage image = gpu->draw(renderer);
            const QPointF foot = *camera.groundToScreen(place + QPointF(40, 0));
            int height = 0;
            while (color_at(image, foot - QPointF(0, height + 4)) != QColor(Qt::white) && height < 600) height++;
            const double full = foot.y() - camera.groundToScreen(place + QPointF(40, 0), 20)->y();
            if (part <= 0.7) QVERIFY2(std::abs(height - full) < 8, qPrintable(QString("%1 %2").arg(height).arg(full)));
            QVERIFY2(
                height < last_height || !last_height,
                qPrintable(QString("%1: %2 of %3, %4 before").arg(part).arg(height).arg(full).arg(last_height)));
            last_height = height;
            if (part > 1) QCOMPARE(color_at(image, foot - QPointF(0, 1)), colors.plan);
        }
        QCOMPARE(last_height, 0);
    }

    void vehiclePointsToItsHeading_data() { Gpu::addApis(); }
    void vehiclePointsToItsHeading() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const QColor left(0x3b, 0x82, 0xf6), right(0x1d, 0x5f, 0xd6);
        MapRenderer renderer;
        for (const double zoom : {15., 18.}) {
            for (const double heading : {0., 90., 200.}) {
                const MapCamera camera = make_camera(zoom);
                const QPointF position = *camera.screenToGround({500, 250});
                renderer.setFrame(
                    {.camera = camera, .background = Qt::gray, .vehicle = MapRenderer::Vehicle{position, heading}});
                const QImage image = gpu->draw(renderer);
                const double angle = qDegreesToRadians(heading), pixel = camera.resolution();
                const QPointF ahead = QPointF(std::sin(angle), std::cos(angle)) * pixel;
                const QPointF aside = QPointF(std::cos(angle), -std::sin(angle)) * pixel;
                const auto at = [&](double forwards, double sideways) {
                    return color_at(image, camera.groundToScreen(position + ahead * forwards + aside * sideways));
                };
                QCOMPARE(at(0, -5), left);
                QCOMPARE(at(0, 5), right);
                QCOMPARE(at(31, 0), QColor(Qt::white));
                QCOMPARE(at(38, 0), QColor(Qt::gray));
                QCOMPARE(at(-22, 0), QColor(Qt::gray));
                QCOMPARE(at(0, 22), QColor(Qt::gray));
            }
        }
        /* a building in front of it hides it */
        const TileKey key = TileKey::at(map_center, 14);
        const MapCamera camera = make_camera(17, 0, 60);
        const QPointF position = map_center;
        for (const bool hidden : {false, true}) {
            MeshBuffer buildings;
            add_roof(buildings, key, position + QPointF(0, hidden ? -12 : 40), 20, 8);
            renderer.setFrame(
                {.camera = camera,
                 .background = Qt::gray,
                 .buildings = red_and_blue,
                 .tiles = {make_tile(hidden ? 1 : 2, key, MeshBuffer(), buildings)},
                 .vehicle = MapRenderer::Vehicle{position, 0}});
            const QColor color =
                color_at(gpu->draw(renderer), camera.groundToScreen(position + QPointF(5 * camera.resolution(), 0)));
            QCOMPARE(color, hidden ? QColor(Qt::red) : right);
        }
        /* in a tunnel it is only estimated where it is, and it is paler until there is a position again */
        for (const bool estimated : {false, true, false}) {
            const QPointF place = position + QPointF(5 * camera.resolution(), 0);
            renderer.setFrame(
                {.camera = camera, .background = Qt::gray, .vehicle = MapRenderer::Vehicle{position, 0, estimated}});
            const QColor color = color_at(gpu->draw(renderer), camera.groundToScreen(place));
            QCOMPARE(color == right, !estimated);
            QVERIFY(!estimated || (color.saturation() < right.saturation() && color.lightness() > right.lightness()));
        }
    }

    void whatIsFarAwayGetsTheColorOfTheHorizon_data() { Gpu::addApis(); }
    void whatIsFarAwayGetsTheColorOfTheHorizon() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        QCOMPARE(MapRenderer::fogStrength(0), 0.f);
        QCOMPARE(MapRenderer::fogStrength(30), 0.5f);
        QCOMPARE(MapRenderer::fogStrength(60), 1.f);

        const TileKey key = TileKey::at(map_center, 8);
        MeshBuffer ground;
        add_square(ground, key, map_center, 20000, Qt::black);
        MapRenderer renderer;
        const auto draw = [&](const MapCamera &camera, const QColor &background) {
            renderer.setFrame(
                {.camera = camera,
                 .background = background,
                 .horizon = QColor(200, 100, 50),
                 .tiles = {make_tile(1, key, ground)},
                 .routes = {{make_ribbon({map_center, map_center + QPointF(0, 9000)}), Qt::black, Qt::black}}});
            return gpu->draw(renderer);
        };
        /* the background has no distance */
        QCOMPARE(draw(make_camera(9, 0, 0), Qt::blue).pixelColor(5, 5), QColor(Qt::blue));
        QCOMPARE(draw(make_camera(9, 0, 60), Qt::blue).pixelColor(5, 5), QColor(200, 100, 50));
        QCOMPARE(draw(make_camera(9, 0, 30), Qt::black).pixelColor(5, 5), QColor(100, 50, 25));
        /* its upper edge is further away than the fog begins, but the horizon isn't in view */
        const MapCamera camera = make_camera(16, 0, 67.5);
        const QImage image = draw(camera, Qt::blue);
        QCOMPARE(color_at(image, QPointF(100, 500)), QColor(Qt::black));
        for (const double x : {100., 400.}) {
            const QPointF position(x, 0);
            const double depth = camera.depth(*camera.screenToGround(position + QPointF(0.5, 0.5)));
            const double t = (depth / camera.clipFar() - 0.43) / 0.52, fog = t * t * (3 - 2 * t);
            QVERIFY(fog > 0.3 && fog < 0.7);
            QCOMPARE(color_at(image, position).red(), qRound(200 * fog));
        }
    }

    /** Doesn't need graphics hardware */
    void newTilesWaitForTheirTurn() {
        const std::unique_ptr<Canvas> gpu = Canvas::create("null");
        QVERIFY(gpu);
        const TileKey key = TileKey::at(map_center, 14);
        MeshBuffer ground;
        add_square(ground, key, map_center, 20, Qt::red);
        std::vector<TileMeshes> tiles;
        for (int i = 0; i < 7; i++) tiles.push_back(make_tile(i + 1, {key.lod, key.x + i, key.y}, ground));
        MapRenderer renderer;
        renderer.setFrame({.camera = make_camera(14), .tiles = tiles});
        for (const size_t count : {3, 6, 7, 7}) {
            QVERIFY(!gpu->draw(renderer).isNull());
            QCOMPARE(renderer.tileCount(), count);
            QCOMPARE(renderer.isWaiting(), count < 7);
        }
        QCOMPARE(renderer.uploadCount(), quint64(7 * 2));
        /* all of them were built again */
        for (TileMeshes &tile : tiles) tile.id += 10;
        renderer.setFrame({.camera = make_camera(14), .tiles = tiles, .uploads = 5});
        for (const int count : {5, 7, 7}) {
            QVERIFY(!gpu->draw(renderer).isNull());
            QCOMPARE(renderer.tileCount(), size_t(7));
            QCOMPARE(renderer.uploadCount(), quint64((7 + count) * 2));
            QCOMPARE(renderer.isWaiting(), count < 7);
        }
    }

    void thereAreNoHolesWhileTilesWait_data() { Gpu::addApis(); }
    void thereAreNoHolesWhileTilesWait() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16);
        const TileKey parent = TileKey::at(map_center, 15);
        const auto square = [&](const TileKey &key, const QColor &color) {
            MeshBuffer ret;
            add_square(ret, key, key.center(), key.size(), color);
            return ret;
        };
        std::vector<TileMeshes> tiles = {make_tile(1, parent, square(parent, Qt::blue))};
        for (int i = 0; i < 4; i++) {
            const TileKey child = parent.child(i);
            tiles.push_back(make_tile(i + 2, child, square(child, Qt::red)));
            tiles.back().visible = false;
        }
        MapRenderer renderer;
        const auto colors = [&] {
            MapCamera view = camera;
            view.center = parent.center();
            renderer.setFrame({.camera = view, .background = Qt::white, .tiles = tiles, .uploads = 3});
            const QImage image = gpu->draw(renderer);
            QList<QColor> ret;
            for (int i = 0; i < 4; i++)
                ret << color_at(image, view.groundToScreen(view.center + QPointF(i & 1 ? 20 : -20, i & 2 ? 20 : -20)));
            return ret;
        };
        const QColor blue = Qt::blue, red = Qt::red, green = Qt::green;
        QCOMPARE(colors(), QList({blue, blue, blue, blue}));
        /* the details are there, but only three of them can be uploaded: the other one is replaced */
        for (TileMeshes &tile : tiles) tile.visible = !tile.visible;
        QCOMPARE(colors(), QList({red, red, red, blue}));
        QCOMPARE(colors(), QList({red, red, red, red}));
        /* with another style, an old tile is better than none */
        for (int i = 0; i < 4; i++)
            tiles[i + 1] = make_tile(i + 10, parent.child(i), square(parent.child(i), Qt::green));
        QCOMPARE(colors(), QList({green, green, green, red}));
        QCOMPARE(colors(), QList({green, green, green, green}));
    }

    /** Doesn't need graphics hardware */
    void nextTilesGetTheirBuffersFirst() {
        const std::unique_ptr<Canvas> gpu = Canvas::create("null");
        QVERIFY(gpu);
        const TileKey key = TileKey::at(map_center, 14);
        MeshBuffer ground;
        add_square(ground, key, map_center, 20, Qt::red);
        std::vector<TileMeshes> tiles, next;
        for (int i = 0; i < 7; i++) {
            tiles.push_back(make_tile(i + 1, {key.lod, key.x + i, key.y}, ground));
            next.push_back(make_tile(i + 11, {key.lod, key.x + i, key.y}, ground));
        }
        MapRenderer renderer;
        const auto draw = [&](const std::vector<TileMeshes> &shown, std::optional<MapRenderer::NextPicture> other) {
            renderer.setFrame({.camera = make_camera(14), .tiles = shown, .next = std::move(other)});
            return !gpu->draw(renderer).isNull();
        };
        while (draw(tiles, {}) && renderer.isWaiting()) {
        }
        QCOMPARE(renderer.uploadCount(), quint64(7 * 2));
        /* a few with each frame while the first picture is shown */
        QVERIFY(draw(tiles, {{.tiles = next}}));
        QCOMPARE(renderer.tileCount(), size_t(10));
        QVERIFY(renderer.isWaiting());
        /* nothing may be missing in what is shown, the triangle for it also has two buffers */
        QVERIFY(draw(tiles, {{.tiles = next, .part = 0.1f}}));
        QCOMPARE(renderer.tileCount(), size_t(14));
        QVERIFY(!renderer.isWaiting());
        QCOMPARE(renderer.uploadCount(), quint64(14 * 2 + 2));
        /* they keep their buffers when they are the only ones that are left */
        QVERIFY(draw(next, {}));
        QCOMPARE(renderer.tileCount(), size_t(7));
        QCOMPARE(renderer.uploadCount(), quint64(14 * 2 + 2));
        /* it can also be given up */
        QVERIFY(draw(next, {{.tiles = tiles}}));
        QCOMPARE(renderer.tileCount(), size_t(10));
        QVERIFY(draw(next, {}));
        QCOMPARE(renderer.tileCount(), size_t(7));
        QVERIFY(!renderer.isWaiting());
    }

    void picturesAreBlendedAsAWhole_data() { Gpu::addApis(); }
    /** Each pixel is a mix of the two finished images, whatever is drawn there */
    void picturesAreBlendedAsAWhole() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 14);
        const auto make = [&](quint64 id, double size, const QColor &land, const QColor &street) {
            MeshBuffer ground, buildings;
            add_square(ground, key, map_center, 700, land);
            /* several layers on top of each other */
            add_square(ground, key, map_center + QPointF(20, 0), 6 * size, street);
            add_square(ground, key, map_center + QPointF(20, 0), 4 * size, land);
            add_square(ground, key, map_center + QPointF(20, 0), 2 * size, street);
            add_roof(buildings, key, map_center + QPointF(-60, 0), size, 25);
            add_roof(buildings, key, map_center + QPointF(-60, 30), 2 * size, 12, bright);
            return make_tile(id, key, ground, buildings);
        };
        const TileMeshes day = make(1, 25, Qt::white, Qt::yellow);
        const TileMeshes night = make(2, 19, Qt::black, Qt::darkBlue);
        const BuildingColors day_colors = red_and_blue, night_colors{.roof = Qt::darkGray, .wall = Qt::darkBlue};
        const std::shared_ptr<const RouteRibbon> ribbon =
            make_ribbon({map_center - QPointF(0, 80), map_center + QPointF(0, 90)});
        MapRenderer renderer;
        const auto frame = [&](const TileMeshes &tile, const QColor &background, const BuildingColors &colors) {
            return MapRenderer::Frame{
                .camera = make_camera(16, 20, 45),
                .background = background,
                .horizon = QColor(100, 150, 200),
                .buildings = colors,
                .tiles = {tile},
                .routes = {{ribbon, Qt::blue, Qt::green}},
                .vehicle = MapRenderer::Vehicle{map_center + QPointF(40, -30), 70}};
        };
        for (const int samples : {1, 4, 1}) {
            if (!gpu->rhi()->supportedSampleCounts().contains(samples)) continue;
            QVERIFY(gpu->setSamples(samples));
            renderer.setFrame(frame(day, Qt::lightGray, day_colors));
            const QImage first = gpu->draw(renderer);
            renderer.setFrame(frame(night, Qt::darkCyan, night_colors));
            const QImage last = gpu->draw(renderer);
            QVERIFY(first != last);
            for (const float part : {0.f, 0.2f, 0.5f, 0.85f, 1.f}) {
                MapRenderer::Frame both = frame(day, Qt::lightGray, day_colors);
                both.next = {.background = Qt::darkCyan, .buildings = night_colors, .tiles = {night}, .part = part};
                renderer.setFrame(both);
                const QImage image = gpu->draw(renderer);
                if (part == 0) QCOMPARE(image, first);
                if (part == 1) QCOMPARE(image, last);
                int largest = 0;
                for (int y = 0; y < image.height(); y++) {
                    for (int x = 0; x < image.width(); x++) {
                        const QRgb a = first.pixel(x, y), b = last.pixel(x, y), c = image.pixel(x, y);
                        QCOMPARE(qAlpha(c), 255);
                        for (const auto &[from, to, mixed] :
                             {std::array{qRed(a), qRed(b), qRed(c)},
                              {qGreen(a), qGreen(b), qGreen(c)},
                              {qBlue(a), qBlue(b), qBlue(c)}})
                            largest = std::max(largest, qCeil(std::abs(from + (to - from) * part - mixed)));
                    }
                }
                QVERIFY2(largest <= 2, qPrintable(QString("%1, %2").arg(part).arg(largest)));
            }
        }
        /* there is only a background if there is no map */
        MapRenderer::Frame empty{.camera = make_camera(16), .background = QColor(200, 100, 0)};
        empty.next = {.background = QColor(100, 200, 50), .part = 0.5f};
        renderer.setFrame(empty);
        const QColor color = gpu->draw(renderer).pixelColor(10, 10);
        QVERIFY2(
            std::abs(color.red() - 150) <= 1 && std::abs(color.green() - 150) <= 1 && std::abs(color.blue() - 25) <= 1,
            qPrintable(color.name()));
    }

    void fadingIsOptional_data() {
        Gpu::addApis();
        QTest::newRow("without hardware") << QByteArray("null");
    }
    /** The next picture is shown at once if the hardware rejects what is only needed for the fading */
    void fadingIsOptional() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 14);
        MeshBuffer red, blue;
        add_square(red, key, map_center, 700, Qt::red);
        add_square(blue, key, map_center, 700, Qt::blue);
        MapRenderer renderer;
        MapRenderer::Frame frame{.camera = make_camera(16), .tiles = {make_tile(1, key, red)}};
        renderer.setFrame(frame);
        const QImage first = gpu->draw(renderer);
        QVERIFY(!first.isNull());
        renderer.setFrame({.camera = make_camera(16), .tiles = {make_tile(2, key, blue)}});
        const QImage last = gpu->draw(renderer);

        frame.next = {.tiles = {make_tile(2, key, blue)}, .part = 0.3f};
        {
            const MissingShaders missing;
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("The map can't be drawn.*fade"));
            /* it is only tried once */
            QTest::failOnWarning(QRegularExpression("The map can't be drawn"));
            for (int i = 0; i < 5; i++) {
                renderer.setFrame(frame);
                QCOMPARE(gpu->draw(renderer), last);
            }
        }
        /* the next change begins again */
        frame.next = {};
        renderer.setFrame(frame);
        QCOMPARE(gpu->draw(renderer), first);
        frame.next = {.tiles = {make_tile(2, key, blue)}, .part = 0.5f};
        renderer.setFrame(frame);
        const QImage mixed = gpu->draw(renderer);
        QVERIFY(!mixed.isNull());
        if (api != "null") QVERIFY(mixed != first && mixed != last);
    }

    /** Doesn't need graphics hardware */
    void routeKeepsItsBuffers() {
        const std::unique_ptr<Canvas> gpu = Canvas::create("null");
        QVERIFY(gpu);
        MapRenderer renderer;
        MapRenderer::Frame frame;
        frame.routes = {{make_ribbon({map_center, map_center + QPointF(100, 0)}), Qt::blue, Qt::red}};
        const auto uploads = [&] {
            renderer.setFrame(frame);
            return gpu->draw(renderer).isNull() ? 0 : renderer.uploadCount();
        };
        QCOMPARE(uploads(), quint64(2));
        /* everything but its positions can change */
        frame.camera = make_camera(16, 20, 30);
        frame.routes[0].color = Qt::green;
        QCOMPARE(uploads(), quint64(2));
        /* another one is added below it, and removed again */
        frame.routes.insert(
            frame.routes.begin(), {make_ribbon({map_center, map_center + QPointF(0, 100)}), Qt::gray, Qt::gray});
        QCOMPARE(uploads(), quint64(4));
        frame.routes.erase(frame.routes.begin());
        QCOMPARE(uploads(), quint64(4));
        frame.vehicle = MapRenderer::Vehicle{map_center, 0};
        QCOMPARE(uploads(), quint64(6));
        frame.vehicle->heading = 90;
        QCOMPARE(uploads(), quint64(6));
    }

    void manyMeshesHaveTheirOwnValues_data() { Gpu::addApis(); }
    /** Direct3D 11 can only use 64 KB of a buffer at once, it has to be told which part */
    void manyMeshesHaveTheirOwnValues() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(12);
        const TileKey first = TileKey::at(*camera.screenToGround({50, 550}), 18);
        constexpr int columns = 19, rows = 14;
        std::vector<TileMeshes> tiles;
        const auto color = [](int x, int y) { return QColor(x * 12, y * 12, 77); };
        for (int x = 0; x < columns; x++) {
            for (int y = 0; y < rows; y++) {
                const TileKey key{first.lod, first.x + x, first.y + y};
                MeshBuffer ground;
                add_square(ground, key, key.center(), key.size() / 2, color(x, y));
                tiles.push_back(make_tile(tiles.size() + 1, key, ground));
            }
        }
        MapRenderer renderer;
        renderer.setFrame({.camera = camera, .background = Qt::white, .tiles = tiles, .uploads = columns * rows});
        const QImage image = gpu->draw(renderer);
        for (int x = 0; x < columns; x++) {
            for (int y = 0; y < rows; y++) {
                const std::optional<QPointF> position = camera.groundToScreen(tiles[x * rows + y].key.center());
                QCOMPARE(color_at(image, position), color(x, y));
            }
        }
    }

    void namesAndShieldsAreDrawn_data() { Gpu::addApis(); }
    /** The letters are sent when they are needed, and all interfaces draw the same picture as a program without any */
    void namesAndShieldsAreDrawn() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(15, 20, 30);
        const auto on_map = [&](const std::vector<QPointF> &points) {
            LinePoints ret;
            for (const QPointF &p : points) ret.push_back(*camera.screenToGround(p));
            return smooth_line(ret, camera.resolution());
        };
        const QColor color(20, 30, 90), halo(250, 240, 200);
        const std::vector<StreetLine> streets = {
            {.name = "Castle Street",
             .textSize = 16,
             .color = color,
             .halo = halo,
             .points = on_map({{100, 200}, {300, 120}, {420, 160}})},
            {.name = "Quay",
             .textSize = 22,
             .color = Qt::red,
             .halo = halo,
             .points = on_map({{600, 550}, {620, 350}, {650, 330}})},
            {.numbers = "M4;A48",
             .networks = "gb:motorway;gb:primary-route",
             .points = on_map({{50, 400}, {450, 450}})}};

        MapRenderer renderer;
        LabelShapes shapes;
        StreetLabels labels(QSize(256, 32)); /* it has to get larger later */
        quint64 last_serial = 0;
        std::set<int> heights;
        for (std::size_t count = 1; count <= streets.size(); count++) {
            LabelRequest request{.camera = camera};
            request.network = StreetNetwork::create(
                {streets.begin(), streets.begin() + count}, camera.resolution(), *RoadShields::instance());
            labels.addTo(request);
            labels.apply(select_labels(request, {}, &shapes), camera, {}, {}, count);
            QCOMPARE(labels.count(), int(count));
            for (int i = 1; i < 9; i++) labels.update(camera, {}, {}, count + i * 0.05);
            QVERIFY(!labels.isChanging());
            const LabelMesh mesh = labels.mesh(1, 0);
            QVERIFY(mesh.glyphs->entries.back().serial > last_serial);
            last_serial = mesh.glyphs->entries.back().serial;
            heights.insert(mesh.glyphs->size.height());

            renderer.setFrame({.camera = camera, .background = Qt::white, .labels = mesh});
            const QImage image = gpu->draw(renderer).convertToFormat(QImage::Format_RGB32);
            QCOMPARE(image.size(), image_size);
            QImage expected(image_size, QImage::Format_RGB32);
            expected.fill(Qt::white);
            paint_labels(expected, mesh);
            int different = 0, drawn = 0;
            for (int y = 0; y < image.height(); y++) {
                for (int x = 0; x < image.width(); x++) {
                    const QRgb a = image.pixel(x, y), b = expected.pixel(x, y);
                    drawn += b != qRgb(255, 255, 255);
                    different += std::max(
                                     {std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                                      std::abs(qBlue(a) - qBlue(b))}) > 16;
                }
            }
            if (different > drawn / 200) {
                image.save(QDir::temp().filePath("navit_labels.png"));
                expected.save(QDir::temp().filePath("navit_labels_expected.png"));
            }
            QVERIFY(drawn > 1000);
            QVERIFY2(
                different <= drawn / 200,
                qPrintable(QString("%1 of %2 pixels are different").arg(different).arg(drawn)));
        }
        QVERIFY(heights.size() > 1);
        /* another card doesn't know any letter */
        const QImage before = gpu->draw(renderer);
        const std::unique_ptr<Canvas> other = Canvas::create(api);
        QVERIFY(other);
        QCOMPARE(other->draw(renderer), before);
        QCOMPARE(gpu->draw(renderer), before);
        /* without any the picture is empty again */
        renderer.setFrame({.camera = camera, .background = Qt::white});
        QCOMPARE(gpu->draw(renderer).pixelColor(300, 120), QColor(Qt::white));
    }

    void targetCanChange_data() { Gpu::addApis(); }
    void targetCanChange() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Canvas> gpu = Canvas::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 16);
        MeshBuffer ground;
        add_square(ground, key, map_center, 50, Qt::red);
        MapRenderer renderer;
        renderer.setFrame(
            {.camera = make_camera(16, 30), .background = Qt::white, .tiles = {make_tile(1, key, ground)}});
        for (const int samples : {1, 4, 1}) {
            if (!gpu->rhi()->supportedSampleCounts().contains(samples)) continue;
            QVERIFY(gpu->setSamples(samples));
            const QImage image = gpu->draw(renderer);
            QCOMPARE(color_at(image, QPointF(400, 300)), QColor(Qt::red));
            QCOMPARE(color_at(image, QPointF(10, 10)), QColor(Qt::white));
            /* only smooth edges have other colours */
            QSet<QRgb> colors;
            for (int y = 0; y < image.height(); y++) {
                for (int x = 0; x < image.width(); x++) colors.insert(image.pixel(x, y));
            }
            QCOMPARE(colors.size() > 2, samples > 1);
        }
    }

    /** The buffers belong to the graphics hardware that is lost, everything has to be there again with the next one */
    void hardwareCanChange_data() { Gpu::addApis(); }
    void hardwareCanChange() {
        QFETCH(QByteArray, api);
        const MapCamera camera = make_camera(16, 0, 40);
        const TileKey key = TileKey::at(map_center, 16);
        const QPointF left = map_center - QPointF(40, 0), right = map_center + QPointF(40, 0);
        MeshBuffer ground;
        add_square(ground, key, left, 20, Qt::red);
        MapRenderer renderer;
        renderer.setFrame(
            {.camera = camera,
             .background = Qt::white,
             .tiles = {make_tile(1, key, ground)},
             .routes = {{make_ribbon({right, right + QPointF(40, 0)}), Qt::blue, Qt::darkBlue}},
             .vehicle = MapRenderer::Vehicle{map_center, 0}});
        /* several times, a new one may get the address of the previous one */
        for (int i = 0; i < 5; i++) {
            const std::unique_ptr<Canvas> gpu = Canvas::create(api);
            if (!gpu) QSKIP("There is no graphics hardware");
            const QImage image = gpu->draw(renderer);
            QCOMPARE(color_at(image, camera.groundToScreen(left)), QColor(Qt::red));
            QCOMPARE(color_at(image, camera.groundToScreen(right + QPointF(20, 0))), QColor(Qt::blue));
            QCOMPARE(
                color_at(image, camera.groundToScreen(map_center + QPointF(5 * camera.resolution(), 0))),
                QColor(0x1d, 0x5f, 0xd6));
        }
    }
};

QTEST_MAIN(TestMapRenderer)
#include "testMapRenderer.moc"
