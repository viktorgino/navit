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
#include "street_labels.h"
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
        bool isFree = false;        /**< The buildings in front of it get transparent, see Frame::fadeBuildings */
    };
    struct Vehicle {
        QPointF coordinate;
        double heading = 0;     /**< In degrees clockwise from north */
        bool estimated = false; /**< It is shown paler, see vehicle_marker() */
    };
    /** The same place with another layout. It is blended with the first picture as a whole. */
    struct NextPicture {
        QColor background{};
        BuildingColors buildings{};
        std::vector<TileMeshes> tiles{};
        /** How much of it can be seen, from 0 to 1. It already gets its buffers while this is 0. */
        float part = 0;
    };
    /** What to draw */
    struct Frame {
        MapCamera camera;
        QColor background{};
        QColor horizon{}; /**< Colour of what is far away if the map is tilted, there is no fog if it is invalid */
        BuildingColors buildings{};
        bool showBuildings = true; /**< Buildings with their height, if the map is tilted */
        /**
         * Buildings are transparent where the vehicle or a route is behind them, and disappear right in front of the
         * camera. The ones that are far away get lower, until only their ground plan is left where the tiles have none.
         */
        bool fadeBuildings = false;
        /** All tiles in memory. The buffers of the ones that are missing are released. */
        std::vector<TileMeshes> tiles{};
        /** Replaces the background and the tiles step by step, everything else is a part of both pictures */
        std::optional<NextPicture> next{};
        /** Tiles that get their buffers in this frame at most, see isWaiting() */
        int uploads = 3;
        std::vector<Route> routes{}; /**< The last one is on top */
        std::optional<Vehicle> vehicle{};
        LabelMesh labels{}; /**< On top of everything else */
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

    /** Number of tiles that have buffers, of both pictures */
    size_t tileCount() const { return m_tiles.size() + m_next_tiles.size(); }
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

    /**
     * @brief Get the distance from the camera where the last buildings end with Frame::fadeBuildings
     *
     * It is always closer than the tiles that have none, see select_tiles(), so that nobody sees where these begin.
     */
    static double buildingEnd(const MapCamera &camera);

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
    using Tiles = std::unordered_map<TileKey, Tile>;
    struct FrameValues; /**< The same for all meshes */
    /** Values of a mesh for the shaders, with the layout std140 */
    struct DrawValues {
        float matrix[16];
        float color[4];     /**< Of a route or a roof */
        float flatGround;   /**< 1 if the height is the part of a dash pattern, see MeshBuffer::Vertex */
        float halfWidth;    /**< Of a route */
        float start[2];     /**< Of a route, a vertex that is behind it is moved to it */
        float direction[2]; /**< Of the route at the start, 0 if nothing has to be moved */
        float margin[2];    /**< Around FreeGround, for a target with a size of 2 */
        float wall[4];      /**< The colour of the walls */
        float plan[4];      /**< Of a building without its height */
    };
    struct Draw {
        const Mesh *mesh = nullptr;
        quint32 firstIndex = 0;
        quint32 indexCount = 0;
        DrawValues values{};
    };
    /** In the order they are drawn */
    struct Draws {
        std::vector<Draw> free; /**< What has to be seen behind the buildings, see FreeGround. Not in the picture. */
        std::vector<Draw> ground;
        std::vector<Draw> routes;   /**< On the ground, below the buildings */
        std::vector<Draw> vehicles; /**< There is only one, or none */
        /* they hide each other and the vehicle, whatever their order is */
        std::vector<Draw> buildings;
        size_t count() const {
            return free.size() + ground.size() + routes.size() + vehicles.size() + buildings.size();
        }
    };
    struct Picture {
        QColor background;
        Draws draws;
    };
    /** What is needed to draw a finished picture over another one, only there while two of them are blended */
    struct Fade {
        std::unique_ptr<QRhiTexture> picture; /**< A copy, the target is used again for the other one */
        std::unique_ptr<QRhiSampler> sampler;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        std::unique_ptr<QRhiGraphicsPipeline> pipeline; /**< `nullptr` if the hardware can't do it */
        Mesh area;
    };

    /** Where the ground has to be seen: at the route and the vehicle. Each building reads it to get transparent there.
     */
    struct FreeGround {
        std::unique_ptr<QRhiTexture> texture; /**< Smaller than the target, it only has soft edges */
        std::unique_ptr<QRhiSampler> sampler;
        std::unique_ptr<QRhiTextureRenderTarget> target;
        std::unique_ptr<QRhiRenderPassDescriptor> format;
        std::unique_ptr<QRhiGraphicsPipeline> pipeline;
        std::unique_ptr<QRhiShaderResourceBindings> bindings; /**< Of the buildings */
        Mesh dot;                                             /**< Around the vehicle */
        bool isFailed = false;                                /**< It would fail for each frame */
        bool hasPipelines = false; /**< The ones of the buildings were made for the target, or it isn't possible */
    };

    /** How a pipeline is different from the one of the ground */
    struct PipelineOptions {
        enum class Depth {
            None,
            Test,   /**< Hidden by what is closer, and hides what is behind it */
            Behind, /**< Only for the depth: a bit further away, so that the same mesh can be drawn in front of it */
        };
        QString vertexShader;
        QString fragmentShader;
        QRhiVertexInputLayout layout;
        QRhiShaderResourceBindings *bindings = nullptr;
        Depth depth = Depth::None;
        std::optional<QRhiGraphicsPipeline::TargetBlend> blend{};
    };

    /** The names and numbers along the streets */
    struct Labels {
        std::unique_ptr<QRhiTexture> texture; /**< With the letters */
        std::unique_ptr<QRhiSampler> sampler;
        std::unique_ptr<QRhiBuffer> uniforms, vertices, indices;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        std::unique_ptr<QRhiGraphicsPipeline> pipeline;
        quint64 lastSerial = 0; /**< Of the letters in the texture, see GlyphAtlas::Content */
        int rectangles = 0;     /**< To draw in this frame */
        int indexedCount = 0;   /**< So many rectangles have indices */
        bool is_failed = false; /**< The hardware can't do it, it would fail for each frame */
    };

    Frame m_frame;
    bool m_waiting = false;
    quint64 m_upload_count = 0;
    QRhi *m_rhi = nullptr; /**< What the buffers belong to, `nullptr` once it is gone */
    Tiles m_tiles;
    Tiles m_next_tiles;
    std::unordered_map<std::shared_ptr<const RouteRibbon>, Mesh> m_routes;
    Mesh m_vehicle;
    bool m_vehicle_estimated = false; /**< It is the mesh for that */
    std::optional<Fade> m_fade;
    FreeGround m_free;
    Labels m_labels;

    std::unique_ptr<QRhiBuffer> m_uniforms; /**< The values of the frame, followed by the ones of each mesh */
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_ground_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_route_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_building_pipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_building_depth_pipeline; /**< Drawn first, see drawPicture() */
    std::unique_ptr<QRhiGraphicsPipeline> m_vehicle_pipeline;
    QList<quint32> m_target_format; /**< Of the target that the pipelines were made for */
    int m_target_samples = 0;

    void setRhi(QRhi *rhi);
    void releaseResources();
    bool resizeUniforms(quint32 size);
    void updatePipelines(QRhiRenderTarget *target);
    std::unique_ptr<QRhiGraphicsPipeline> createPipeline(
        QRhiRenderTarget *target, const PipelineOptions &options) const;

    Mesh uploadMesh(const QByteArray &vertices, const QByteArray &indices, QRhiResourceUpdateBatch *updates);
    void updateTiles(QRhiResourceUpdateBatch *updates);
    int uploadTiles(Tiles &tiles, const std::vector<TileMeshes> &wanted, int limit, QRhiResourceUpdateBatch *updates);
    void updateRoutes(QRhiResourceUpdateBatch *updates);

    bool updateFade(const QRhiTexture *picture, QRhiRenderTarget *target, QRhiResourceUpdateBatch *updates);

    bool updateFreeGround(QSize size, QRhiResourceUpdateBatch *updates);
    void createBuildingPipelines(QRhiRenderTarget *target);

    bool createLabels(QRhiRenderTarget *target);
    void updateLabels(QRhiRenderTarget *target, QRhiResourceUpdateBatch *updates);
    void updateGlyphs(const GlyphAtlas::Content &glyphs, QRhiResourceUpdateBatch *updates);
    void drawLabels(QRhiCommandBuffer *commands, QSize size) const;

    float nextPart() const;
    Draws collectDraws(
        const Tiles &tiles, const std::vector<TileMeshes> &wanted, const BuildingColors &buildings) const;
    void addTiles(
        Draws &draws, const Tiles &tiles, const std::vector<TileMeshes> &wanted, const BuildingColors &buildings) const;
    void addRoute(std::vector<Draw> &draws, const Route &route, const QColor &color, double half_width) const;
    void addRoutes(Draws &draws) const;
    void addFreeGround(Draws &draws) const;
    void addVehicle(Draws &draws) const;
    float currentFog() const { return m_frame.horizon.isValid() ? fogStrength(m_frame.camera.pitch) : 0; }
    quint32 uniformStride() const;
    void addBuildingValues(FrameValues &values) const;
    bool updateUniforms(std::span<const Picture> pictures, QSize size, QRhiResourceUpdateBatch *updates);
    void draw(
        QRhiCommandBuffer *commands, QSize size, QRhiGraphicsPipeline *pipeline, std::span<const Draw> draws,
        quint32 first_uniform, QRhiShaderResourceBindings *bindings = nullptr, float farthest = 1) const;
    void drawPicture(QRhiCommandBuffer *commands, QSize size, const Draws &draws, quint32 first_uniform) const;
    void drawFade(QRhiCommandBuffer *commands, QSize size, float part) const;
};
