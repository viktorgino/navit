#include "map_renderer.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <limits>
#include <unordered_set>

#include <QDebug>
#include <QFile>

#include "mesh_buffer.h"
#include "tile_selection.h"
#include "vehicle_marker.h"

/** Values for the shaders that are the same for all meshes, with the layout std140 */
struct FrameValues {
    float fogColor[4];
    float fogNear;
    float fogFar;
    float fogStrength;
    float padding;
};

/** The same for the shader of the labels */
struct LabelValues {
    float matrix[16];
    float pixelRatio;
    float padding[3];
};

/* sizes on the screen in pixels */
static constexpr double route_half_width = 5;
static constexpr double route_border_half_width = 8;
static constexpr double vehicle_size = 44;

static QShader load_shader(const QString &name) {
    QFile file(":/NavitGUI/shaders/" + name);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QShader::fromSerialized(file.readAll());
}

static void copy_color(const QColor &color, float (&target)[4]) {
    target[0] = color.redF();
    target[1] = color.greenF();
    target[2] = color.blueF();
    target[3] = color.alphaF();
}

static void copy_matrix(const QMatrix4x4 &matrix, float (&target)[16]) {
    std::copy_n(matrix.constData(), std::size(target), target);
}

static QColor mix(const QColor &a, const QColor &b, float part) {
    const auto channel = [&](float from, float to) { return from + (to - from) * part; };
    return QColor::fromRgbF(
        channel(a.redF(), b.redF()), channel(a.greenF(), b.greenF()), channel(a.blueF(), b.blueF()));
}

float MapRenderer::buildingRise(double pitch) {
    const double rise = std::min(1.0, pitch / 25);
    return rise > 0.02 ? static_cast<float>(rise) : 0;
}

float MapRenderer::fogStrength(double pitch) { return static_cast<float>(std::clamp((pitch - 20) / 20, 0.0, 1.0)); }

MapRenderer::~MapRenderer() { setRhi(nullptr); }

/** The buffers have to be released before their QRhi is destroyed, which can be earlier than this */
void MapRenderer::setRhi(QRhi *rhi) {
    if (m_rhi == rhi) return;
    if (m_rhi) m_rhi->removeCleanupCallback(this);
    releaseResources();
    m_rhi = rhi;
    if (!rhi) return;
    rhi->addCleanupCallback(this, [this](QRhi *) {
        releaseResources();
        m_rhi = nullptr;
    });
}

void MapRenderer::releaseResources() {
    m_tiles.clear();
    m_next_tiles.clear();
    m_fade.reset();
    m_labels = {};
    m_routes.clear();
    m_vehicle = {};
    m_ground_pipeline.reset();
    m_route_pipeline.reset();
    m_building_pipeline.reset();
    m_vehicle_pipeline.reset();
    m_bindings.reset();
    m_uniforms.reset();
    m_target_format.clear();
    m_target_samples = 0;
}

/** Make sure that the uniform buffer has a size, its content is lost if it gets larger */
bool MapRenderer::resizeUniforms(quint32 size) {
    if (m_uniforms && m_uniforms->size() >= size) return true;
    if (!m_uniforms) {
        m_uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, size));
        m_bindings.reset(m_rhi->newShaderResourceBindings());
        /* All shaders of a stage have to use the same buffers. Otherwise Direct3D 11 gives them other registers, and
         * QRhi only finds out which ones for the first pipeline. */
        m_bindings->setBindings(
            {QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                 0, QRhiShaderResourceBinding::VertexStage, m_uniforms.get(), sizeof(DrawValues)),
             QRhiShaderResourceBinding::uniformBuffer(
                 1, QRhiShaderResourceBinding::FragmentStage, m_uniforms.get(), 0, sizeof(FrameValues))});
        if (m_uniforms->create() && m_bindings->create()) return true;
    }
    else {
        m_uniforms->setSize(size);
        if (m_uniforms->create()) return true;
    }
    m_uniforms.reset();
    m_bindings.reset();
    return false;
}

std::unique_ptr<QRhiGraphicsPipeline> MapRenderer::createPipeline(
    QRhiRenderTarget *target, const QString &shader, const QRhiVertexInputLayout &layout, bool use_depth,
    QRhiShaderResourceBindings *bindings, const QRhiGraphicsPipeline::TargetBlend *blend) const {
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(m_rhi->newGraphicsPipeline());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, load_shader(shader + ".vert.qsb")},
         {QRhiShaderStage::Fragment, load_shader(shader + ".frag.qsb")}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setDepthTest(use_depth);
    pipeline->setDepthWrite(use_depth);
    pipeline->setSampleCount(target->sampleCount());
    if (blend) {
        pipeline->setTargetBlends({*blend});
        if (blend->srcColor == QRhiGraphicsPipeline::ConstantColor)
            pipeline->setFlags(QRhiGraphicsPipeline::UsesBlendConstants);
    }
    pipeline->setShaderResourceBindings(bindings);
    pipeline->setRenderPassDescriptor(target->renderPassDescriptor());
    if (!pipeline->create()) {
        qWarning() << "The map can't be drawn, the graphics hardware doesn't accept the shaders" << shader;
        return nullptr;
    }
    return pipeline;
}

/** A pipeline can only be used for targets with the same format */
void MapRenderer::updatePipelines(QRhiRenderTarget *target) {
    const QList<quint32> format = target->renderPassDescriptor()->serializedFormat();
    if (m_target_samples == target->sampleCount() && m_target_format == format) return;
    /* also remembered if it fails, it would fail for each frame */
    m_target_format = format;
    m_fade.reset();
    m_labels.pipeline.reset();
    m_labels.is_failed = false;
    m_target_samples = target->sampleCount();

    QRhiVertexInputLayout mesh;
    mesh.setBindings({{sizeof(MeshBuffer::Vertex)}});
    mesh.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, offsetof(MeshBuffer::Vertex, x)},
         {0, 1, QRhiVertexInputAttribute::Float2, offsetof(MeshBuffer::Vertex, u)}});
    QRhiVertexInputLayout ribbon;
    ribbon.setBindings({{sizeof(RouteRibbon::Vertex)}});
    ribbon.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, offsetof(RouteRibbon::Vertex, x)},
         {0, 1, QRhiVertexInputAttribute::Float2, offsetof(RouteRibbon::Vertex, nx)}});

    /* the ground is flat, it is drawn in the order of the layout, and the routes on top of it */
    m_ground_pipeline = createPipeline(target, "tile", mesh, false, m_bindings.get());
    m_route_pipeline = createPipeline(target, "ribbon", ribbon, false, m_bindings.get());
    m_building_pipeline = createPipeline(target, "building", mesh, true, m_bindings.get());
    m_vehicle_pipeline = createPipeline(target, "tile", mesh, true, m_bindings.get());
}

MapRenderer::Mesh MapRenderer::uploadMesh(
    const QByteArray &vertices, const QByteArray &indices, QRhiResourceUpdateBatch *updates) {
    Mesh ret;
    if (indices.isEmpty()) return ret;
    ret.vertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, vertices.size()));
    ret.indices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, indices.size()));
    if (!ret.vertices->create() || !ret.indices->create()) return {};
    updates->uploadStaticBuffer(ret.vertices.get(), vertices.constData());
    updates->uploadStaticBuffer(ret.indices.get(), indices.constData());
    ret.indexCount = indices.size() / sizeof(quint32);
    m_upload_count += 2;
    return ret;
}

/**
 * Tiles get buffers when they are shown for the first time, and keep them for as long as they are in memory. One that
 * was built again keeps the old ones until it is its turn.
 */
void MapRenderer::updateTiles(QRhiResourceUpdateBatch *updates) {
    /* the next picture has become the first one */
    for (const TileMeshes &tile : m_frame.tiles) {
        const auto it = m_next_tiles.find(tile.key);
        if (it == m_next_tiles.end() || it->second.id != tile.id) continue;
        m_tiles[tile.key] = std::move(it->second);
        m_next_tiles.erase(it);
    }

    m_waiting = false;
    int limit = std::max(m_frame.uploads, 1);
    /* Nearly all of them are there when the next picture gets visible. The rest can't wait, it would appear later than
     * everything else. */
    if (nextPart() > 0) limit = std::numeric_limits<int>::max();
    limit = uploadTiles(m_tiles, m_frame.tiles, limit, updates);
    uploadTiles(m_next_tiles, m_frame.next ? m_frame.next->tiles : std::vector<TileMeshes>(), limit, updates);
}

/** @return How many more tiles can be uploaded in this frame */
int MapRenderer::uploadTiles(
    Tiles &tiles, const std::vector<TileMeshes> &wanted, int limit, QRhiResourceUpdateBatch *updates) {
    std::unordered_set<TileKey> keys;
    for (const TileMeshes &tile : wanted) keys.insert(tile.key);
    std::erase_if(tiles, [&](const auto &entry) { return !keys.contains(entry.first); });

    for (const TileMeshes &tile : wanted) {
        if (!tile.visible) continue;
        if (const auto it = tiles.find(tile.key); it != tiles.end() && it->second.id == tile.id) continue;
        if (limit <= 0) {
            m_waiting = true;
            return 0;
        }
        limit--;
        tiles[tile.key] = {
            tile.id, uploadMesh(tile.ground.vertices, tile.ground.indices, updates),
            uploadMesh(tile.buildings.vertices, tile.buildings.indices, updates)};
    }
    return limit;
}

void MapRenderer::updateRoutes(QRhiResourceUpdateBatch *updates) {
    std::erase_if(m_routes, [&](const auto &entry) {
        return std::ranges::find(m_frame.routes, entry.first, &Route::ribbon) == m_frame.routes.end();
    });
    for (const Route &route : m_frame.routes) {
        if (!route.ribbon || m_routes.contains(route.ribbon)) continue;
        m_routes[route.ribbon] = uploadMesh(route.ribbon->vertices, route.ribbon->indices, updates);
    }
}

/** The texture that has the picture after a pass, `nullptr` if it can't be copied, for example the one of a window */
static QRhiTexture *finished_picture(QRhiRenderTarget *target) {
    if (target->resourceType() != QRhiResource::TextureRenderTarget) return nullptr;
    const QRhiTextureRenderTargetDescription description =
        static_cast<const QRhiTextureRenderTarget *>(target)->description();
    if (description.cbeginColorAttachments() == description.cendColorAttachments()) return nullptr;
    const QRhiColorAttachment &color = *description.cbeginColorAttachments();
    QRhiTexture *ret = color.resolveTexture() ? color.resolveTexture() : color.texture();
    return ret && ret->flags().testFlag(QRhiTexture::UsedAsTransferSource) ? ret : nullptr;
}

/**
 * @brief Make a texture for a copy of a picture, and what is needed to draw it
 *
 * @return Whether it can be used. If not, that is remembered until the end of the fading, it would fail for each frame.
 */
bool MapRenderer::updateFade(const QRhiTexture *picture, QRhiRenderTarget *target, QRhiResourceUpdateBatch *updates) {
    if (m_fade && m_fade->picture->pixelSize() == picture->pixelSize() &&
        m_fade->picture->format() == picture->format())
        return m_fade->pipeline != nullptr;
    m_fade = Fade();  // Clang refuses emplace(), the default values of a nested class only count after the outer one
    m_fade->picture.reset(m_rhi->newTexture(picture->format(), picture->pixelSize()));
    m_fade->sampler.reset(m_rhi->newSampler(
        QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None, QRhiSampler::ClampToEdge,
        QRhiSampler::ClampToEdge));
    m_fade->bindings.reset(m_rhi->newShaderResourceBindings());
    m_fade->bindings->setBindings({QRhiShaderResourceBinding::sampledTexture(
        0, QRhiShaderResourceBinding::FragmentStage, m_fade->picture.get(), m_fade->sampler.get())});
    if (!m_fade->picture->create() || !m_fade->sampler->create() || !m_fade->bindings->create()) return false;

    QRhiVertexInputLayout layout;
    layout.setBindings({{4 * sizeof(float)}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, 0}, {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)}});
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::ConstantColor;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusConstantColor;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::Zero;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline =
        createPipeline(target, "fade", layout, false, m_fade->bindings.get(), &blend);
    if (!pipeline) return false;

    /* a triangle that is larger than the target, with the place in the texture that is drawn there */
    const bool flipped = m_rhi->isYUpInNDC() != m_rhi->isYUpInFramebuffer();
    const float first = flipped ? 1 : 0, last = flipped ? -1 : 2;
    const float corners[] = {-1, -1, 0, first, 3, -1, 2, first, -1, 3, 0, last};
    const quint32 indices[] = {0, 1, 2};
    m_fade->area = uploadMesh(
        QByteArray(reinterpret_cast<const char *>(corners), sizeof(corners)),
        QByteArray(reinterpret_cast<const char *>(indices), sizeof(indices)), updates);
    if (!m_fade->area.indexCount) return false;
    m_fade->pipeline = std::move(pipeline);
    return true;
}

/** Make everything for the labels that doesn't depend on them */
bool MapRenderer::createLabels(QRhiRenderTarget *target) {
    /* more letters than before, see GlyphAtlas */
    if (m_labels.texture && m_labels.texture->pixelSize() != m_frame.labels.glyphs->size) {
        m_labels.texture.reset();
        m_labels.pipeline.reset();
        m_labels.is_failed = false;
    }
    if (m_labels.pipeline || m_labels.is_failed) return m_labels.pipeline != nullptr;
    m_labels.is_failed = true;
    if (!m_labels.texture) {
        /* one byte for each pixel, or four where the hardware doesn't have that */
        const QRhiTexture::Format format =
            m_rhi->isTextureFormatSupported(QRhiTexture::R8) ? QRhiTexture::R8 : QRhiTexture::RGBA8;
        m_labels.texture.reset(m_rhi->newTexture(format, m_frame.labels.glyphs->size));
        m_labels.sampler.reset(m_rhi->newSampler(
            QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None, QRhiSampler::ClampToEdge,
            QRhiSampler::ClampToEdge));
        m_labels.uniforms.reset(
            m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, m_rhi->ubufAligned(sizeof(LabelValues))));
        m_labels.bindings.reset(m_rhi->newShaderResourceBindings());
        m_labels.bindings->setBindings(
            {QRhiShaderResourceBinding::uniformBuffer(
                 0, QRhiShaderResourceBinding::VertexStage, m_labels.uniforms.get()),
             QRhiShaderResourceBinding::sampledTexture(
                 1, QRhiShaderResourceBinding::FragmentStage, m_labels.texture.get(), m_labels.sampler.get())});
        m_labels.lastSerial = 0;
        if (!m_labels.texture->create() || !m_labels.sampler->create() || !m_labels.uniforms->create() ||
            !m_labels.bindings->create()) {
            qWarning() << "The names of the streets can't be drawn, there is no space for the letters";
            m_labels.texture.reset();
            return false;
        }
    }

    QRhiVertexInputLayout layout;
    layout.setBindings({{sizeof(LabelMesh::Vertex)}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float2, offsetof(LabelMesh::Vertex, x)},
         {0, 1, QRhiVertexInputAttribute::Float2, offsetof(LabelMesh::Vertex, u)},
         {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(LabelMesh::Vertex, color)},
         {0, 3, QRhiVertexInputAttribute::Float2, offsetof(LabelMesh::Vertex, scale)}});
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true; /* the default values are the ones for colours that are multiplied by their alpha */
    m_labels.pipeline = createPipeline(target, "label", layout, false, m_labels.bindings.get(), &blend);
    m_labels.is_failed = !m_labels.pipeline;
    return !m_labels.is_failed;
}

/** Copy the new letters into the texture. It keeps the others. */
void MapRenderer::updateGlyphs(const GlyphAtlas::Content &glyphs, QRhiResourceUpdateBatch *updates) {
    const bool has_bytes = m_labels.texture->format() == QRhiTexture::R8;
    std::vector<QRhiTextureUploadEntry> entries;
    for (const GlyphAtlas::Content::Entry &entry : glyphs.entries) {
        if (entry.serial <= m_labels.lastSerial) continue;
        QByteArray pixels = entry.field->pixels;
        if (!has_bytes) {
            pixels.resize(4 * entry.field->pixels.size());
            for (qsizetype i = 0; i < pixels.size(); i++) pixels[i] = entry.field->pixels[i / 4];
        }
        QRhiTextureSubresourceUploadDescription picture(pixels);
        picture.setSourceSize(QSize(entry.field->width, entry.field->height));
        picture.setDataStride(entry.field->width * (has_bytes ? 1 : 4));
        picture.setDestinationTopLeft(entry.position);
        entries.emplace_back(0, 0, picture);
    }
    if (entries.empty()) return;
    QRhiTextureUploadDescription description;
    description.setEntries(entries.begin(), entries.end());
    updates->uploadTexture(m_labels.texture.get(), description);
    m_labels.lastSerial = glyphs.entries.back().serial;
}

void MapRenderer::updateLabels(QRhiRenderTarget *target, QRhiResourceUpdateBatch *updates) {
    const LabelMesh &mesh = m_frame.labels;
    m_labels.rectangles = 0;
    if (!mesh.rectangles || !mesh.glyphs || !createLabels(target)) return;
    updateGlyphs(*mesh.glyphs, updates);

    /* both buffers get larger in steps, they are rarely made again */
    constexpr int step = 1024;
    const int size = (mesh.rectangles + step - 1) / step * step;
    if (!m_labels.vertices || size > m_labels.indexedCount) {
        m_labels.vertices.reset(m_rhi->newBuffer(
            QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, size * 4 * quint32(sizeof(LabelMesh::Vertex))));
        m_labels.indices.reset(
            m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, size * 6 * quint32(sizeof(quint32))));
        m_labels.indexedCount = 0;
        if (!m_labels.vertices->create() || !m_labels.indices->create()) {
            m_labels.vertices.reset();
            return;
        }
        m_labels.indexedCount = size;
        std::vector<quint32> indices;
        indices.reserve(size * 6);
        for (quint32 first = 0; first < quint32(size) * 4; first += 4) {
            for (const quint32 corner : {0, 1, 2, 2, 1, 3}) indices.push_back(first + corner);
        }
        updates->uploadStaticBuffer(m_labels.indices.get(), indices.data());
    }
    updates->updateDynamicBuffer(m_labels.vertices.get(), 0, mesh.vertices.size(), mesh.vertices.constData());

    const QSizeF viewport = m_frame.camera.viewport;
    QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix();
    matrix.ortho(0, viewport.width(), viewport.height(), 0, -1, 1);
    LabelValues values{};
    copy_matrix(matrix, values.matrix);
    values.pixelRatio = static_cast<float>(target->pixelSize().width() / viewport.width());
    updates->updateDynamicBuffer(m_labels.uniforms.get(), 0, sizeof(values), &values);
    m_labels.rectangles = mesh.rectangles;
}

void MapRenderer::drawLabels(QRhiCommandBuffer *commands, QSize size) const {
    if (!m_labels.rectangles) return;
    commands->setGraphicsPipeline(m_labels.pipeline.get());
    commands->setViewport(QRhiViewport(0, 0, size.width(), size.height()));
    commands->setShaderResources(m_labels.bindings.get());
    const QRhiCommandBuffer::VertexInput input(m_labels.vertices.get(), 0);
    commands->setVertexInput(0, 1, &input, m_labels.indices.get(), 0, QRhiCommandBuffer::IndexUInt32);
    commands->drawIndexed(m_labels.rectangles * 6);
}

/** How much of the next picture can be seen */
float MapRenderer::nextPart() const { return m_frame.next ? std::clamp(m_frame.next->part, 0.f, 1.f) : 0; }

void MapRenderer::addTiles(
    Draws &draws, const Tiles &tiles, const std::vector<TileMeshes> &wanted, const BuildingColors &colors) const {
    std::vector<TileKey> keys;
    for (const TileMeshes &tile : wanted) {
        if (tile.visible) keys.push_back(tile.key);
    }
    const float rise = m_frame.showBuildings ? buildingRise(m_frame.camera.pitch) : 0;
    /* while a tile is loaded, one with less details is shown below its neighbours, it is the first one of them */
    for (const TileKey &key : replace_missing_tiles(keys, [&](const TileKey &k) { return tiles.contains(k); })) {
        const Tile &tile = tiles.at(key);
        QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix() * m_frame.camera.viewProjection(key.origin());
        Draw ground{.mesh = &tile.ground, .indexCount = tile.ground.indexCount};
        copy_matrix(matrix, ground.values.matrix);
        ground.values.flatGround = 1;
        draws.ground.push_back(ground);
        if (rise <= 0) continue;
        matrix.scale(1, rise, 1);
        Draw buildings{.mesh = &tile.buildings, .indexCount = tile.buildings.indexCount};
        copy_matrix(matrix, buildings.values.matrix);
        copy_color(colors.roof, buildings.values.color);
        copy_color(colors.wall, buildings.values.wall);
        draws.buildings.push_back(buildings);
    }
}

void MapRenderer::addRoutes(Draws &draws) const {
    const double resolution = m_frame.camera.resolution();
    for (const Route &route : m_frame.routes) {
        if (!route.ribbon) continue;
        const Mesh &mesh = m_routes.at(route.ribbon);
        if (!mesh.indexCount) continue;
        /* all of the border first, a route can cross itself */
        for (const auto &[color, half_width] :
             {std::pair(route.borderColor, route_border_half_width), {route.color, route_half_width}}) {
            const RouteRibbon::Start &start = route.start;
            for (const RouteRibbon::Part &part : route.ribbon->parts) {
                const quint32 end = part.firstIndex + part.indexCount;
                if (end <= start.firstIndex) continue;
                const QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix() * m_frame.camera.viewProjection(part.origin);
                Draw draw{.mesh = &mesh, .firstIndex = std::max(part.firstIndex, start.firstIndex)};
                copy_matrix(matrix, draw.values.matrix);
                copy_color(color, draw.values.color);
                draw.values.halfWidth = static_cast<float>(half_width * resolution);
                if (part.firstIndex <= start.firstIndex && !start.direction.isNull()) {
                    /* only this line is shortened, others may also lead to what is behind the start */
                    Draw line = draw;
                    line.indexCount = RouteRibbon::line_size;
                    const QPointF position = start.coordinate - part.origin;
                    line.values.start[0] = static_cast<float>(position.x());
                    line.values.start[1] = static_cast<float>(-position.y());
                    line.values.direction[0] = static_cast<float>(start.direction.x());
                    line.values.direction[1] = static_cast<float>(-start.direction.y());
                    draws.routes.push_back(line);
                    draw.firstIndex += line.indexCount;
                }
                draw.indexCount = end - draw.firstIndex;
                draws.routes.push_back(draw);
            }
        }
    }
}

void MapRenderer::addVehicle(Draws &draws) const {
    if (!m_frame.vehicle) return;
    QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix() * m_frame.camera.viewProjection(m_frame.vehicle->coordinate);
    matrix.rotate(-m_frame.vehicle->heading, 0, 1, 0);
    matrix.scale(vehicle_size * m_frame.camera.resolution());
    Draw draw{.mesh = &m_vehicle, .indexCount = m_vehicle.indexCount};
    copy_matrix(matrix, draw.values.matrix);
    draws.vehicles.push_back(draw);
}

MapRenderer::Draws MapRenderer::collectDraws(
    const Tiles &tiles, const std::vector<TileMeshes> &wanted, const BuildingColors &buildings) const {
    Draws ret;
    addTiles(ret, tiles, wanted, buildings);
    addRoutes(ret);
    addVehicle(ret);
    for (std::vector<Draw> *draws : {&ret.ground, &ret.routes, &ret.buildings, &ret.vehicles})
        std::erase_if(*draws, [](const Draw &draw) { return !draw.indexCount; });
    return ret;
}

/** Distance between the values of two meshes in the uniform buffer */
quint32 MapRenderer::uniformStride() const {
    return m_rhi->ubufAligned(std::max(sizeof(DrawValues), sizeof(FrameValues)));
}

/** Has to be called once for all pictures, the buffer can't be changed between them */
bool MapRenderer::updateUniforms(std::span<const Picture> pictures, QRhiResourceUpdateBatch *updates) {
    const quint32 stride = uniformStride();
    size_t count = 0;
    for (const Picture &picture : pictures) count += picture.draws.count();
    if (!resizeUniforms(stride * (count + 1))) return false;

    FrameValues frame{};
    copy_color(m_frame.horizon, frame.fogColor);
    frame.fogNear = static_cast<float>(m_frame.camera.clipFar() * 0.43);
    frame.fogFar = static_cast<float>(m_frame.camera.clipFar() * 0.95);
    frame.fogStrength = currentFog();

    QByteArray data(stride * (count + 1), 0);
    char *position = data.data();
    std::memcpy(position, &frame, sizeof(frame));
    for (const auto &[background, draws] : pictures) {
        for (const std::vector<Draw> *list : {&draws.ground, &draws.routes, &draws.buildings, &draws.vehicles}) {
            for (const Draw &draw : *list) std::memcpy(position += stride, &draw.values, sizeof(draw.values));
        }
    }
    updates->updateDynamicBuffer(m_uniforms.get(), 0, data.size(), data.constData());
    return true;
}

void MapRenderer::draw(
    QRhiCommandBuffer *commands, QSize size, QRhiGraphicsPipeline *pipeline, std::span<const Draw> draws,
    quint32 first_uniform) const {
    if (!pipeline || draws.empty()) return;
    commands->setGraphicsPipeline(pipeline);
    /* has to follow the pipeline: with Vulkan it also sets the scissor, but only if there is a pipeline */
    commands->setViewport(QRhiViewport(0, 0, size.width(), size.height()));
    quint32 uniform = first_uniform;
    for (const Draw &draw : draws) {
        const QRhiCommandBuffer::DynamicOffset offset(0, uniform++ * uniformStride());
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput input(draw.mesh->vertices.get(), 0);
        commands->setVertexInput(0, 1, &input, draw.mesh->indices.get(), 0, QRhiCommandBuffer::IndexUInt32);
        commands->drawIndexed(draw.indexCount, 1, draw.firstIndex);
    }
}

void MapRenderer::drawPicture(
    QRhiCommandBuffer *commands, QSize size, const Draws &draws, quint32 first_uniform) const {
    for (const auto &[pipeline, list] :
         {std::pair(m_ground_pipeline.get(), &draws.ground),
          {m_route_pipeline.get(), &draws.routes},
          {m_building_pipeline.get(), &draws.buildings},
          {m_vehicle_pipeline.get(), &draws.vehicles}}) {
        draw(commands, size, pipeline, *list, first_uniform);
        first_uniform += list->size();
    }
}

/** Draw the copy of the first picture over the next one */
void MapRenderer::drawFade(QRhiCommandBuffer *commands, QSize size, float part) const {
    commands->setGraphicsPipeline(m_fade->pipeline.get());
    commands->setViewport(QRhiViewport(0, 0, size.width(), size.height()));
    const float rest = 1 - part;
    commands->setBlendConstants(QColor::fromRgbF(rest, rest, rest));
    commands->setShaderResources(m_fade->bindings.get());
    const QRhiCommandBuffer::VertexInput input(m_fade->area.vertices.get(), 0);
    commands->setVertexInput(0, 1, &input, m_fade->area.indices.get(), 0, QRhiCommandBuffer::IndexUInt32);
    commands->drawIndexed(m_fade->area.indexCount);
}

void MapRenderer::render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target) {
    setRhi(rhi);
    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    updateTiles(updates);
    updateRoutes(updates);
    if (m_frame.vehicle && (!m_vehicle.vertices || m_frame.vehicle->estimated != m_vehicle_estimated)) {
        m_vehicle_estimated = m_frame.vehicle->estimated;
        const MeshData marker = vehicle_marker(m_vehicle_estimated);
        m_vehicle = uploadMesh(marker.vertices, marker.indices, updates);
    }

    /* There is usually only one picture. Two of them are both drawn completely, so that all that is in them is blended
     * in the same way. The first one is copied for it, another target would need more memory. */
    const float part = nextPart();
    QRhiTexture *finished = part > 0 && part < 1 ? finished_picture(target) : nullptr;
    std::vector<Picture> pictures;
    if (part <= 0 || finished)
        pictures.push_back({m_frame.background, collectDraws(m_tiles, m_frame.tiles, m_frame.buildings)});
    if (part > 0) {
        const NextPicture &next = *m_frame.next;
        pictures.push_back({next.background, collectDraws(m_next_tiles, next.tiles, next.buildings)});
    }
    if (updateUniforms(pictures, updates)) {
        updatePipelines(target);
    }
    else {
        for (Picture &picture : pictures) picture.draws = {};
        finished = nullptr;
    }
    updateLabels(target, updates);
    /* the next picture is shown at once if it isn't possible */
    if (!finished)
        m_fade.reset();
    else if (!updateFade(finished, target, updates))
        finished = nullptr;

    /* the first values are the ones of the frame */
    quint32 first_uniform = 1;
    for (const auto &[background, draws] : pictures) {
        const bool blended = finished && &background != &pictures.front().background;
        if (blended) {
            updates = rhi->nextResourceUpdateBatch();
            updates->copyTexture(m_fade->picture.get(), finished);
        }
        commands->beginPass(target, mix(background, m_frame.horizon, currentFog()), {1, 0}, updates);
        updates = nullptr;
        drawPicture(commands, target->pixelSize(), draws, first_uniform);
        drawLabels(commands, target->pixelSize());
        if (blended) drawFade(commands, target->pixelSize(), part);
        commands->endPass();
        first_uniform += draws.count();
    }
}
