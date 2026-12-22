#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QTest>
#if QT_CONFIG(vulkan)
#include <QVulkanInstance>
#endif
#include <QtMath>
#include <array>
#include <cmath>
#include <memory>

#include "renderer3d/map_renderer.h"
#include "renderer3d/mesh_buffer.h"

static constexpr QSize image_size(800, 600);
static const QPointF map_center(10000, 6000000);

/** Graphics hardware with a texture to draw to */
class Gpu {
   public:
    /** @return `nullptr` if the interface isn't available */
    static std::unique_ptr<Gpu> create(const QByteArray &api) {
        auto ret = std::make_unique<Gpu>();
        if (api == "null") {
            QRhiInitParams params;
            ret->m_rhi.reset(QRhi::create(QRhi::Null, &params));
        }
#if QT_CONFIG(opengl)
        if (api == "opengl") {
            ret->m_surface.reset(QRhiGles2InitParams::newFallbackSurface());
            QRhiGles2InitParams params;
            params.fallbackSurface = ret->m_surface.get();
            ret->m_rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
        }
#endif
#if QT_CONFIG(vulkan)
        if (api == "vulkan") {
            ret->m_instance = std::make_unique<QVulkanInstance>();
            /* reports mistakes if it is installed */
            ret->m_instance->setLayers({"VK_LAYER_KHRONOS_validation"});
            ret->m_instance->setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
            if (!ret->m_instance->create()) return nullptr;
            QRhiVulkanInitParams params;
            params.inst = ret->m_instance.get();
            ret->m_rhi.reset(QRhi::create(QRhi::Vulkan, &params));
        }
#endif
#ifdef Q_OS_WIN
        if (api == "d3d11") {
            QRhiD3D11InitParams params;
            ret->m_rhi.reset(QRhi::create(QRhi::D3D11, &params));
        }
#endif
        if (!ret->m_rhi || !ret->setSamples(1)) return nullptr;
        return ret;
    }

    ~Gpu() { releaseTarget(); }

    /** Make another target, which has a different format if the number of samples is another one */
    bool setSamples(int samples) {
        releaseTarget();
        m_texture.reset(m_rhi->newTexture(
            QRhiTexture::RGBA8, image_size, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        m_depth.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, image_size, samples));
        if (!m_texture->create() || !m_depth->create()) return false;
        QRhiColorAttachment color(m_texture.get());
        if (samples > 1) {
            m_color.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::Color, image_size, samples));
            if (!m_color->create()) return false;
            color = QRhiColorAttachment(m_color.get());
            color.setResolveTexture(m_texture.get());
        }
        m_target.reset(m_rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(color, m_depth.get())));
        m_pass.reset(m_target->newCompatibleRenderPassDescriptor());
        m_target->setRenderPassDescriptor(m_pass.get());
        return m_target->create();
    }

    QRhi *rhi() const { return m_rhi.get(); }

    /** @return The image, or an empty one if it couldn't be drawn */
    QImage draw(MapRenderer &renderer) {
        QRhiCommandBuffer *commands = nullptr;
        if (m_rhi->beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess) return {};
        renderer.render(m_rhi.get(), commands, m_target.get());
        QRhiReadbackResult result;
        QRhiResourceUpdateBatch *updates = m_rhi->nextResourceUpdateBatch();
        updates->readBackTexture(QRhiReadbackDescription(m_texture.get()), &result);
        commands->resourceUpdate(updates);
        if (m_rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) return {};
        const QImage image(
            reinterpret_cast<const uchar *>(result.data.constData()), result.pixelSize.width(),
            result.pixelSize.height(), QImage::Format_RGBA8888);
        return m_rhi->isYUpInFramebuffer() ? image.mirrored() : image.copy();
    }

   private:
    /* released in the opposite order */
#if QT_CONFIG(vulkan)
    std::unique_ptr<QVulkanInstance> m_instance;
#endif
    std::unique_ptr<QOffscreenSurface> m_surface;
    std::unique_ptr<QRhi> m_rhi;
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiRenderBuffer> m_depth;
    std::unique_ptr<QRhiRenderBuffer> m_color;
    std::unique_ptr<QRhiRenderPassDescriptor> m_pass;
    std::unique_ptr<QRhiTextureRenderTarget> m_target;

    void releaseTarget() {
        m_target.reset();
        m_pass.reset();
        m_color.reset();
        m_depth.reset();
        m_texture.reset();
    }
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

/** Add a square with a height, like the roof of a building */
static void add_roof(
    MeshBuffer &mesh, const TileKey &key, QPointF center, double size, float height, const QColor &color) {
    const QPointF p = center - key.origin();
    const float x0 = p.x() - size / 2, x1 = p.x() + size / 2, z0 = -(p.y() - size / 2), z1 = -(p.y() + size / 2);
    mesh.setPaint(color);
    for (const QVector3D &v :
         {QVector3D(x0, height, z0),
          {x1, height, z0},
          {x1, height, z1},
          {x0, height, z0},
          {x1, height, z1},
          {x0, height, z1}})
        mesh.addVertex(v);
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

/**
 * Draws to a texture, without a window and without Qt Quick
 */
class TestMapRenderer : public QObject {
    Q_OBJECT

    static void addApis() {
        QTest::addColumn<QByteArray>("api");
#ifdef Q_OS_WIN
        QTest::newRow("Direct3D 11") << QByteArray("d3d11");
#endif
        QTest::newRow("OpenGL") << QByteArray("opengl");
        QTest::newRow("Vulkan") << QByteArray("vulkan");
    }

   private slots:
    void shadersAreThere() {
        for (const char *name : {"tile.vert", "tile.frag", "ribbon.vert", "ribbon.frag"}) {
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
        const std::unique_ptr<Gpu> gpu = Gpu::create("null");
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

    void placesAreWhereTheCameraShowsThem_data() { addApis(); }
    void placesAreWhereTheCameraShowsThem() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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

    void groundIsDrawnInOrder_data() { addApis(); }
    void groundIsDrawnInOrder() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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

    void dashedLinesHaveGaps_data() { addApis(); }
    void dashedLinesHaveGaps() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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

    void buildingsHaveAHeight_data() { addApis(); }
    void buildingsHaveAHeight() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const TileKey key = TileKey::at(map_center, 16);
        const QPointF far_place = map_center + QPointF(0, 30);
        MapRenderer renderer;
        /* the closer one hides the other one, whichever is drawn first */
        for (const bool closer_first : {true, false}) {
            MeshBuffer ground, buildings;
            add_square(ground, key, map_center, 100, Qt::white);
            if (closer_first) add_roof(buildings, key, map_center, 20, 60, Qt::red);
            add_roof(buildings, key, far_place, 30, 20, Qt::blue);
            if (!closer_first) add_roof(buildings, key, map_center, 20, 60, Qt::red);
            const std::vector<TileMeshes> tiles = {make_tile(closer_first ? 1 : 2, key, ground, buildings)};
            const auto draw = [&](double pitch, bool show) {
                renderer.setFrame(
                    {.camera = make_camera(16, 0, pitch),
                     .background = Qt::gray,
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
                QCOMPARE(
                    color_at(tilted, camera.groundToScreen(far_place + QPointF(13, 0), 20 * rise)), QColor(Qt::blue));
                /* only the ground without them */
                const QImage hidden = draw(pitch, false);
                QCOMPARE(color_at(hidden, camera.groundToScreen(far_place)), QColor(Qt::white));
            }
        }
    }

    void routesHaveAWidthOnTheScreen_data() { addApis(); }
    void routesHaveAWidthOnTheScreen() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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

    void routesAreBetweenTheGroundAndTheBuildings_data() { addApis(); }
    void routesAreBetweenTheGroundAndTheBuildings() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
        if (!gpu) QSKIP("There is no graphics hardware");
        const MapCamera camera = make_camera(16, 0, 50);
        const TileKey key = TileKey::at(map_center, 14);
        const QPointF west(-40, 0), north(0, 40);
        MeshBuffer ground, buildings;
        add_square(ground, key, map_center, 1000, Qt::white);
        add_roof(buildings, key, map_center + west, 20, 10, Qt::red);
        MapRenderer renderer;
        renderer.setFrame(
            {.camera = camera,
             .background = Qt::gray,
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

    void longRouteIsExactAtItsEnd_data() { addApis(); }
    void longRouteIsExactAtItsEnd() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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

    void vehiclePointsToItsHeading_data() { addApis(); }
    void vehiclePointsToItsHeading() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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
            add_roof(buildings, key, position + QPointF(0, hidden ? -12 : 40), 20, 8, Qt::red);
            renderer.setFrame(
                {.camera = camera,
                 .background = Qt::gray,
                 .tiles = {make_tile(hidden ? 1 : 2, key, MeshBuffer(), buildings)},
                 .vehicle = MapRenderer::Vehicle{position, 0}});
            const QColor color =
                color_at(gpu->draw(renderer), camera.groundToScreen(position + QPointF(5 * camera.resolution(), 0)));
            QCOMPARE(color, hidden ? QColor(Qt::red) : right);
        }
    }

    void whatIsFarAwayGetsTheColorOfTheHorizon_data() { addApis(); }
    void whatIsFarAwayGetsTheColorOfTheHorizon() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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
        /* a high view, its upper edge is further away than the fog begins */
        MapCamera camera = make_camera(16, 0, 60);
        const QImage image = draw(camera, Qt::blue);
        QCOMPARE(color_at(image, QPointF(100, 500)), QColor(Qt::black));
        for (const double x : {100., 400.}) {
            const QPointF position(x, 0);
            const double depth = camera.depth(*camera.screenToGround(position + QPointF(0.5, 0.5)));
            const double t = (depth / camera.clipFar() - 0.3) / 0.55, fog = t * t * (3 - 2 * t);
            QVERIFY(fog > 0);
            QCOMPARE(color_at(image, position).red(), qRound(200 * fog));
        }
    }

    /** Doesn't need graphics hardware */
    void newTilesWaitForTheirTurn() {
        const std::unique_ptr<Gpu> gpu = Gpu::create("null");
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

    void thereAreNoHolesWhileTilesWait_data() { addApis(); }
    void thereAreNoHolesWhileTilesWait() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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
    void routeKeepsItsBuffers() {
        const std::unique_ptr<Gpu> gpu = Gpu::create("null");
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

    void targetCanChange_data() { addApis(); }
    void targetCanChange() {
        QFETCH(QByteArray, api);
        const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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
    void hardwareCanChange_data() { addApis(); }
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
            const std::unique_ptr<Gpu> gpu = Gpu::create(api);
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
