#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QTest>
#if QT_CONFIG(vulkan)
#include <QVulkanInstance>
#endif
#include <array>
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
        for (const char *name : {"tile.vert", "tile.frag"}) {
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
};

QTEST_MAIN(TestMapRenderer)
#include "testMapRenderer.moc"
