#include "map_renderer.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <unordered_set>

#include <QDebug>
#include <QFile>

#include "mesh_buffer.h"

/** Values of a mesh for the shaders, with the layout std140 */
struct Uniforms {
    float matrix[16];
    float flatGround;
    float padding[3];
};
static_assert(sizeof(Uniforms) == 80);

static QShader load_shader(const QString &name) {
    QFile file(":/NavitGUI/shaders/" + name);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QShader::fromSerialized(file.readAll());
}

float MapRenderer::buildingRise(double pitch) {
    const double rise = std::min(1.0, pitch / 25);
    return rise > 0.02 ? static_cast<float>(rise) : 0;
}

/** The previous QRhi doesn't exist any more, it has released what belonged to it */
void MapRenderer::releaseResources() {
    m_tiles.clear();
    m_ground_pipeline.reset();
    m_building_pipeline.reset();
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
        m_bindings->setBindings({QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::VertexStage, m_uniforms.get(), sizeof(Uniforms))});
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

std::unique_ptr<QRhiGraphicsPipeline> MapRenderer::createPipeline(QRhiRenderTarget *target, bool use_depth) const {
    std::unique_ptr<QRhiGraphicsPipeline> pipeline(m_rhi->newGraphicsPipeline());
    pipeline->setShaderStages(
        {{QRhiShaderStage::Vertex, load_shader("tile.vert.qsb")},
         {QRhiShaderStage::Fragment, load_shader("tile.frag.qsb")}});

    QRhiVertexInputLayout layout;
    layout.setBindings({{sizeof(MeshBuffer::Vertex)}});
    layout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, offsetof(MeshBuffer::Vertex, x)},
         {0, 1, QRhiVertexInputAttribute::Float2, offsetof(MeshBuffer::Vertex, u)}});
    pipeline->setVertexInputLayout(layout);

    pipeline->setDepthTest(use_depth);
    pipeline->setDepthWrite(use_depth);
    pipeline->setSampleCount(target->sampleCount());
    pipeline->setShaderResourceBindings(m_bindings.get());
    pipeline->setRenderPassDescriptor(target->renderPassDescriptor());
    if (!pipeline->create()) {
        qWarning() << "The map can't be drawn, the graphics hardware doesn't accept its shaders";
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
    /* the ground is flat, it is drawn in the order of the layout */
    m_ground_pipeline = createPipeline(target, false);
    m_building_pipeline = createPipeline(target, true);
}

MapRenderer::Mesh MapRenderer::uploadMesh(const MeshData &data, QRhiResourceUpdateBatch *updates) const {
    Mesh ret;
    if (data.isEmpty()) return ret;
    ret.vertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, data.vertices.size()));
    ret.indices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, data.indices.size()));
    if (!ret.vertices->create() || !ret.indices->create()) return {};
    updates->uploadStaticBuffer(ret.vertices.get(), data.vertices.constData());
    updates->uploadStaticBuffer(ret.indices.get(), data.indices.constData());
    ret.indexCount = data.indices.size() / sizeof(quint32);
    return ret;
}

/** Tiles get buffers when they are shown for the first time, and keep them for as long as they are in memory */
void MapRenderer::updateTiles(QRhiResourceUpdateBatch *updates) {
    std::unordered_set<quint64> ids;
    for (const TileMeshes &tile : m_frame.tiles) ids.insert(tile.id);
    std::erase_if(m_tiles, [&](const auto &entry) { return !ids.contains(entry.first); });

    for (const TileMeshes &tile : m_frame.tiles) {
        if (!tile.visible || m_tiles.contains(tile.id)) continue;
        m_tiles[tile.id] = {uploadMesh(tile.ground, updates), uploadMesh(tile.buildings, updates)};
    }
}

MapRenderer::Draws MapRenderer::prepareDraws(QRhiResourceUpdateBatch *updates) {
    std::vector<const TileMeshes *> tiles;
    for (const TileMeshes &tile : m_frame.tiles) {
        if (tile.visible) tiles.push_back(&tile);
    }
    /* while a tile is loaded, one with less details is shown below its neighbours */
    std::ranges::stable_sort(tiles, {}, [](const TileMeshes *tile) { return tile->key.lod; });

    const quint32 stride = m_rhi->ubufAligned(sizeof(Uniforms));
    if (tiles.empty() || !resizeUniforms(stride * 2 * tiles.size())) return {};

    Draws ret;
    quint32 offset = 0;
    const auto add = [&](std::vector<Draw> &draws, const Mesh &mesh, const QMatrix4x4 &matrix, bool flat_ground) {
        if (!mesh.indexCount) return;
        Uniforms uniforms{};
        std::copy_n(matrix.constData(), std::size(uniforms.matrix), uniforms.matrix);
        uniforms.flatGround = flat_ground;
        updates->updateDynamicBuffer(m_uniforms.get(), offset, sizeof(uniforms), &uniforms);
        draws.push_back({&mesh, offset});
        offset += stride;
    };
    const float rise = m_frame.showBuildings ? buildingRise(m_frame.camera.pitch) : 0;
    for (const TileMeshes *tile : tiles) {
        const Tile &buffers = m_tiles.at(tile->id);
        QMatrix4x4 matrix = m_rhi->clipSpaceCorrMatrix() * m_frame.camera.viewProjection(tile->key.origin());
        add(ret.ground, buffers.ground, matrix, true);
        if (rise <= 0) continue;
        matrix.scale(1, rise, 1);
        add(ret.buildings, buffers.buildings, matrix, false);
    }
    return ret;
}

void MapRenderer::draw(
    QRhiCommandBuffer *commands, QSize size, QRhiGraphicsPipeline *pipeline, const std::vector<Draw> &draws) const {
    if (!pipeline || draws.empty()) return;
    commands->setGraphicsPipeline(pipeline);
    /* has to follow the pipeline: with Vulkan it also sets the scissor, but only if there is a pipeline */
    commands->setViewport(QRhiViewport(0, 0, size.width(), size.height()));
    for (const Draw &draw : draws) {
        const QRhiCommandBuffer::DynamicOffset offset(0, draw.offset);
        commands->setShaderResources(m_bindings.get(), 1, &offset);
        const QRhiCommandBuffer::VertexInput input(draw.mesh->vertices.get(), 0);
        commands->setVertexInput(0, 1, &input, draw.mesh->indices.get(), 0, QRhiCommandBuffer::IndexUInt32);
        commands->drawIndexed(draw.mesh->indexCount);
    }
}

void MapRenderer::render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target) {
    if (m_rhi != rhi) {
        releaseResources();
        m_rhi = rhi;
    }
    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    updateTiles(updates);
    const Draws draws = prepareDraws(updates);
    if (m_bindings) updatePipelines(target);

    commands->beginPass(target, m_frame.background, {1, 0}, updates);
    draw(commands, target->pixelSize(), m_ground_pipeline.get(), draws.ground);
    draw(commands, target->pixelSize(), m_building_pipeline.get(), draws.buildings);
    commands->endPass();
}
