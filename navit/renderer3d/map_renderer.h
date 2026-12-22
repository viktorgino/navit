#pragma once

#include <rhi/qrhi.h>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QColor>
#include <QPointF>

#include "map_camera.h"
#include "route_ribbon.h"
#include "tile_builder.h"

/**
 * @brief Draws the map with the graphics hardware: the tiles, routes and the vehicle
 *
 * Only records the commands. It doesn't know where the image is shown, so that it can be used by an item of Qt Quick as
 * well as by a test. Belongs to the thread that renders: everything it needs is copied by setFrame(), and its buffers
 * are released by the same thread.
 */
class MapRenderer {
   public:
    struct Route {
        std::shared_ptr<const RouteRibbon> ribbon; /**< It keeps its buffers for as long as it is in each frame */
        QColor color;
        QColor borderColor;
        RouteRibbon::Start start{}; /**< What is before it is hidden. It can be another one in each frame. */
    };
    struct Vehicle {
        QPointF coordinate;
        double heading = 0; /**< In degrees clockwise from north */
    };
    /** What to draw */
    struct Frame {
        MapCamera camera;
        QColor background{};
        QColor horizon{}; /**< Colour of what is far away if the map is tilted, there is no fog if it is invalid */
        bool showBuildings = true; /**< Buildings with their height, if the map is tilted */
        /** All tiles in memory. The buffers of the ones that are missing are released. */
        std::vector<TileMeshes> tiles{};
        /** Tiles that get their buffers in this frame at most, see isWaiting() */
        int uploads = 3;
        std::vector<Route> routes{}; /**< The last one is on top */
        std::optional<Vehicle> vehicle{};
    };

    MapRenderer() = default;
    ~MapRenderer();
    MapRenderer(const MapRenderer &) = delete;
    MapRenderer &operator=(const MapRenderer &) = delete;

    void setFrame(Frame frame) { m_frame = std::move(frame); }

    /** Record the pass that draws the frame. The target may be another one each time. */
    void render(QRhi *rhi, QRhiCommandBuffer *commands, QRhiRenderTarget *target);

    /**
     * @brief Whether there were too many new tiles for one frame
     *
     * What was there before is shown instead of the others. The frame has to be drawn again until this is false.
     */
    bool isWaiting() const { return m_waiting; }

    /** Number of tiles that have buffers */
    size_t tileCount() const { return m_tiles.size(); }
    /** Number of buffers that were filled since this was created */
    quint64 uploadCount() const { return m_upload_count; }

    /**
     * @brief Get the part of their height that the buildings are drawn with
     *
     * They rise when the map is tilted. From above only their roofs would be seen, which hide the streets.
     *
     * @return 0 if they aren't drawn
     */
    static float buildingRise(double pitch);

    /** Get how much of what is far away disappears in the colour of the horizon, 0 if the map is hardly tilted */
    static float fogStrength(double pitch);

   private:
    struct Mesh {
        std::unique_ptr<QRhiBuffer> vertices;
        std::unique_ptr<QRhiBuffer> indices;
        quint32 indexCount = 0; /**< 0 if there is nothing to draw */
    };
    struct Tile {
        quint64 id = 0; /**< TileMeshes::id of what is in the buffers, the tile may have been built again */
        Mesh ground;
        Mesh buildings;
    };
    /** Values of a mesh for the shaders, with the layout std140 */
    struct DrawValues {
        float matrix[16];
        float color[4];     /**< Of a route */
        float flatGround;   /**< 1 if the height is the part of a dash pattern, see MeshBuffer::Vertex */
        float halfWidth;    /**< Of a route */
        float start[2];     /**< Of a route, a vertex that is behind it is moved to it */
        float direction[2]; /**< Of the route at the start, 0 if nothing has to be moved */
        float padding[2];
    };
    struct Draw {
        const Mesh *mesh = nullptr;
        quint32 firstIndex = 0;
        quint32 indexCount = 0;
        DrawValues values{};
    };
    /** In the order they are drawn */
    struct Draws {
        std::vector<Draw> ground;
        std::vector<Draw> routes; /**< On the ground, below the buildings */
        std::vector<Draw> solids; /**< They hide each other, whatever their order is */
    };

    Frame m_frame;
    bool m_waiting = false;
    quint64 m_upload_count = 0;
    QRhi *m_rhi = nullptr; /**< What the buffers belong to, `nullptr` once it is gone */
    std::unordered_map<TileKey, Tile> m_tiles;
    std::unordered_map<std::shared_ptr<const RouteRibbon>, Mesh> m_routes;
    Mesh m_vehicle;

    std::unique_ptr<QRhiBuffer> m_uniforms; /**< The values of the frame, followed by the ones of each mesh */
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_ground_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_route_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_solid_pipeline;
    QList<quint32> m_target_format; /**< Of the target that the pipelines were made for */
    int m_target_samples = 0;

    void setRhi(QRhi *rhi);
    void releaseResources();
    bool resizeUniforms(quint32 size);
    void updatePipelines(QRhiRenderTarget *target);
    std::unique_ptr<QRhiGraphicsPipeline> createPipeline(
        QRhiRenderTarget *target, const QString &shader, const QRhiVertexInputLayout &layout, bool use_depth) const;

    Mesh uploadMesh(const QByteArray &vertices, const QByteArray &indices, QRhiResourceUpdateBatch *updates);
    void updateTiles(QRhiResourceUpdateBatch *updates);
    void updateRoutes(QRhiResourceUpdateBatch *updates);

    Draws collectDraws() const;
    void addTiles(Draws &draws) const;
    void addRoutes(Draws &draws) const;
    void addVehicle(Draws &draws) const;
    float currentFog() const { return m_frame.horizon.isValid() ? fogStrength(m_frame.camera.pitch) : 0; }
    quint32 uniformStride() const;
    bool updateUniforms(const Draws &draws, QRhiResourceUpdateBatch *updates);
    void draw(
        QRhiCommandBuffer *commands, QSize size, QRhiGraphicsPipeline *pipeline, std::span<const Draw> draws,
        quint32 first_uniform) const;
};
