#pragma once

#include <rhi/qrhi.h>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QColor>

#include "map_camera.h"
#include "tile_builder.h"

/**
 * @brief Draws the tiles of the map with the graphics hardware
 *
 * Only records the commands. It doesn't know where the image is shown, so that it can be used by an item of Qt Quick as
 * well as by a test. Belongs to the thread that renders: everything it needs is copied by setFrame(), and its buffers
 * are released by the same thread.
 */
class MapRenderer {
   public:
    /** What to draw */
    struct Frame {
        MapCamera camera;
        QColor background;
        bool showBuildings = true; /**< Buildings with their height, if the map is tilted */
        /** All tiles in memory. The buffers of the ones that are missing are released. */
        std::vector<TileMeshes> tiles;
    };

    void setFrame(Frame frame) { m_frame = std::move(frame); }

    /** Record the pass that draws the frame. The target may be another one each time. */
    void render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target);

    /** Number of tiles that have buffers */
    size_t tileCount() const { return m_tiles.size(); }

    /**
     * @brief Get the part of their height that the buildings are drawn with
     *
     * They rise when the map is tilted. From above only their roofs would be seen, which hide the streets.
     *
     * @return 0 if they aren't drawn
     */
    static float buildingRise(double pitch);

   private:
    struct Mesh {
        std::unique_ptr<QRhiBuffer> vertices;
        std::unique_ptr<QRhiBuffer> indices;
        quint32 indexCount = 0; /**< 0 if there is nothing to draw */
    };
    struct Tile {
        Mesh ground;
        Mesh buildings;
    };
    /** A mesh with the place of its values in the uniform buffer */
    struct Draw {
        const Mesh *mesh;
        quint32 offset;
    };
    struct Draws {
        std::vector<Draw> ground; /**< In the order they are drawn */
        std::vector<Draw> buildings;
    };

    Frame m_frame;
    QRhi *m_rhi = nullptr;
    std::unordered_map<quint64, Tile> m_tiles; /**< By TileMeshes::id */

    std::unique_ptr<QRhiBuffer> m_uniforms;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_ground_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_building_pipeline;
    QList<quint32> m_target_format; /**< Of the target that the pipelines were made for */
    int m_target_samples = 0;

    void releaseResources();
    bool resizeUniforms(quint32 size);
    void updatePipelines(QRhiRenderTarget *target);
    std::unique_ptr<QRhiGraphicsPipeline> createPipeline(QRhiRenderTarget *target, bool use_depth) const;
    Mesh uploadMesh(const MeshData &data, QRhiResourceUpdateBatch *updates) const;
    void updateTiles(QRhiResourceUpdateBatch *updates);
    Draws prepareDraws(QRhiResourceUpdateBatch *updates);
    void draw(
        QRhiCommandBuffer *commands, QSize size, QRhiGraphicsPipeline *pipeline, const std::vector<Draw> &draws) const;
};
