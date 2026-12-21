#pragma once

#include <atomic>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector3D>

#include "core/map_set.h"
#include "map_style.h"
#include "tile_key.h"

/**
 * @brief A text or icon that is shown on top of the map
 */
struct TileLabel {
    QPointF coordinate; /**< Mercator */
    QString text;
    QString icon; /**< File of the icon, empty if there is none */
    int iconSize = 0;
    int textSize = 0; /**< In pixels */
    int radius = 0;   /**< Of the circle marking the position, 0 if there is none */
    QColor color;
    QColor halo;
    int priority = 0;  /**< Labels with a lower number are preferred */
    bool line = false; /**< This is the name of a street or similar. There may be more labels with the same text. */
    bool poi = false;  /**< Can be selected */
};

/**
 * @brief Geometry with the layout of MeshBuffer::Vertex and 32 bit indices
 */
struct MeshData {
    QByteArray vertices;
    QByteArray indices;
    QVector3D min;
    QVector3D max;
    bool isEmpty() const { return indices.isEmpty(); }
    qsizetype bytes() const { return vertices.size() + indices.size(); }
};

/**
 * @brief Everything that is needed to show a tile. Positions are relative to the south west corner of the tile.
 */
struct TileMeshData {
    TileKey key;
    std::shared_ptr<const MapStyle> style; /**< The style it was built with */
    int detail = 0;                        /**< Which items are shown, see TileBuilder::build() */
    MeshData ground;
    MeshData buildings;
    std::vector<TileLabel> labels;
    int items = 0; /**< Number of map items in the tile */

    qsizetype bytes() const { return ground.bytes() + buildings.bytes(); }
};

/**
 * @brief Builds tiles from maps
 *
 * Can be used from several threads at the same time. The maps have to exist for as long as this is used.
 */
class TileBuilder {
   public:
    /** Level of detail to show buildings with their height */
    static constexpr int min_building_lod = 15;

    /** @param maps They are used by other threads, see MapSet::files() */
    explicit TileBuilder(std::vector<Map> maps) : m_maps(std::move(maps)) {}

    /**
     * @brief Build a tile
     *
     * @param detail The level of detail that decides which items are shown. It is the same for all tiles that are on
     * the screen at once, otherwise a road that is shown in one tile would end at the border of its neighbour. The
     * size of the tile and of the lines is always the one of its own level. A negative value is the level of the tile.
     * @param canceled Stops building as soon as this is set
     * @return The tile, or `nullptr` if it was canceled
     */
    std::unique_ptr<TileMeshData> build(
        const TileKey &key, std::shared_ptr<const MapStyle> style, const std::atomic<bool> &canceled,
        int detail = -1) const;

   private:
    std::vector<Map> m_maps;
};
