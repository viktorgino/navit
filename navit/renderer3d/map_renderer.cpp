#include "map_renderer.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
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
    m_routes.clear();
    m_vehicle = {};
    m_ground_pipeline.reset();
    m_route_pipeline.reset();
    m_solid_pipeline.reset();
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
    QRhiRenderTarget *target, const QString &shader, const QRhiVertexInputLayout &layout, bool use_depth) const {
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(m_rhi->newGraphicsPipeline());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, load_shader(shader + ".vert.qsb")},
         {QRhiShaderStage::Fragment, load_shader(shader + ".frag.qsb")}});
    pipeline->setVertexInputLayout(layout);
    pipeline->setDepthTest(use_depth);
    pipeline->setDepthWrite(use_depth);
    pipeline->setSampleCount(target->sampleCount());
    pipeline->setShaderResourceBindings(m_bindings.get());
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
    m_ground_pipeline = createPipeline(target, "tile", mesh, false);
    m_route_pipeline = createPipeline(target, "ribbon", ribbon, false);
    m_solid_pipeline = createPipeline(target, "tile", mesh, true);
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
    std::unordered_set<TileKey> keys;
    for (const TileMeshes &tile : m_frame.tiles) keys.insert(tile.key);
    std::erase_if(m_tiles, [&](const auto &entry) { return !keys.contains(entry.first); });

    int uploads = 0;
    m_waiting = false;
    for (const TileMeshes &tile : m_frame.tiles) {
        if (!tile.visible) continue;
        if (const auto it = m_tiles.find(tile.key); it != m_tiles.end() && it->second.id == tile.id) continue;
        if (uploads++ >= std::max(m_frame.uploads, 1)) {
            m_waiting = true;
            return;
        }
        m_tiles[tile.key] = {
            tile.id, uploadMesh(tile.ground.vertices, tile.ground.indices, updates),
            uploadMesh(tile.buildings.vertices, tile.buildings.indices, updates)};
    }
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

void MapRenderer::addTiles(Draws &draws) const {
    std::vector<TileKey> wanted;
    for (const TileMeshes &tile : m_frame.tiles) {
        if (tile.visible) wanted.push_back(tile.key);
    }
    const float rise = m_frame.showBuildings ? buildingRise(m_frame.camera.pitch) : 0;
    /* while a tile is loaded, one with less details is shown below its neighbours, it is the first one of them */
    for (const TileKey &key : replace_missing_tiles(wanted, [&](const TileKey &k) { return m_tiles.contains(k); })) {
        const Tile &tile = m_tiles.at(key);
        QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix() * m_frame.camera.viewProjection(key.origin());
        Draw ground{.mesh = &tile.ground, .indexCount = tile.ground.indexCount};
        copy_matrix(matrix, ground.values.matrix);
        ground.values.flatGround = 1;
        draws.ground.push_back(ground);
        if (rise <= 0) continue;
        matrix.scale(1, rise, 1);
        Draw buildings{.mesh = &tile.buildings, .indexCount = tile.buildings.indexCount};
        copy_matrix(matrix, buildings.values.matrix);
        draws.solids.push_back(buildings);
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
    draws.solids.push_back(draw);
}

MapRenderer::Draws MapRenderer::collectDraws() const {
    Draws ret;
    addTiles(ret);
    addRoutes(ret);
    addVehicle(ret);
    for (std::vector<Draw> *draws : {&ret.ground, &ret.routes, &ret.solids})
        std::erase_if(*draws, [](const Draw &draw) { return !draw.indexCount; });
    return ret;
}

/** Distance between the values of two meshes in the uniform buffer */
quint32 MapRenderer::uniformStride() const {
    return m_rhi->ubufAligned(std::max(sizeof(DrawValues), sizeof(FrameValues)));
}

bool MapRenderer::updateUniforms(const Draws &draws, QRhiResourceUpdateBatch *updates) {
    const quint32 stride = uniformStride();
    const size_t count = draws.ground.size() + draws.routes.size() + draws.solids.size();
    if (!count || !resizeUniforms(stride * (count + 1))) return false;

    FrameValues frame{};
    copy_color(m_frame.horizon, frame.fogColor);
    frame.fogNear = static_cast<float>(m_frame.camera.clipFar() * 0.43);
    frame.fogFar = static_cast<float>(m_frame.camera.clipFar() * 0.95);
    frame.fogStrength = currentFog();

    QByteArray data(stride * (count + 1), 0);
    char *position = data.data();
    std::memcpy(position, &frame, sizeof(frame));
    for (const std::vector<Draw> *list : {&draws.ground, &draws.routes, &draws.solids}) {
        for (const Draw &draw : *list) std::memcpy(position += stride, &draw.values, sizeof(draw.values));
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

void MapRenderer::render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target) {
    setRhi(rhi);
    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    updateTiles(updates);
    updateRoutes(updates);
    if (m_frame.vehicle && !m_vehicle.vertices) {
        const MeshData marker = vehicle_marker();
        m_vehicle = uploadMesh(marker.vertices, marker.indices, updates);
    }
    Draws draws = collectDraws();
    if (updateUniforms(draws, updates))
        updatePipelines(target);
    else
        draws = {};

    const QColor clear = mix(m_frame.background, m_frame.horizon, currentFog());
    commands->beginPass(target, clear, {1, 0}, updates);
    /* the first values are the ones of the frame */
    quint32 first_uniform = 1;
    for (const auto &[pipeline, list] :
         {std::pair(m_ground_pipeline.get(), &draws.ground),
          {m_route_pipeline.get(), &draws.routes},
          {m_solid_pipeline.get(), &draws.solids}}) {
        draw(commands, target->pixelSize(), pipeline, *list, first_uniform);
        first_uniform += list->size();
    }
    commands->endPass();
}
