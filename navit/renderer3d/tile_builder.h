#pragma once

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

#include <QtQml/qqmlregistration.h>
#include <QByteArray>
#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector3D>

#include "core/map_ground.h"
#include "core/map_set.h"
#include "line_label.h"
#include "map_style.h"
#include "place_pins.h"
#include "tile_key.h"

/**
 * @brief A text or icon that is shown on top of the map
 */
struct TileLabel {
    /** Labels that are already shown count as if their #priority was lower by this, they would flicker otherwise */
    static constexpr int shown_bonus = 30;

    QPointF coordinate; /**< Mercator */
    QString text;
    QString icon; /**< File of the icon or PlacePin::url(), empty if there is none */
    int iconSize = 0;
    int textSize = 0; /**< In pixels */
    int radius = 0;   /**< Of the circle marking the position, 0 if there is none */
    QColor color;
    QColor halo;
    int priority = 0; /**< Labels with a lower number are preferred */
    int size_class =
        0; /**< Of a town, by the number of people: the larger one is preferred if the #priority is the same */
    bool line = false; /**< This is the name of a street or similar. There may be more labels with the same text. */
    /** A renderer can draw this along the street instead, see TileMeshData::streets. There is no other label then. */
    bool along = false;
    bool poi = false; /**< Can be selected, then it also has the next ones */
    ItemType type;
    PlaceRank rank = PlaceRank::Usual;
    QString name; /**< All of it, the #text can be shortened or not be there at all */
    MapId map = MapId::None;
    QString customIcon; /**< What the map says for the #icon, see ItemType::isCustomPoi() */

    bool operator==(const TileLabel &) const = default;
};

/**
 * @brief Geometry with the layout of MeshBuffer::Vertex and 32 bit indices
 */
struct MeshData {
    Q_GADGET
    QML_VALUE_TYPE(meshData)
    Q_PROPERTY(bool empty READ isEmpty CONSTANT)

   public:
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
    int detail = 0;                        /**< The order of the layout it shows, see TileBuilder::build() */
    MeshData ground;
    MeshData buildings;
    std::vector<TileLabel> labels;
    /** The same names, and the numbers of roads, with the lines they belong to. A street ends at the border of the
     * tile, exactly where it goes on in the next one. */
    std::vector<StreetLine> streets;
    int items = 0; /**< Number of map items in the tile */

    qsizetype bytes() const { return ground.bytes() + buildings.bytes(); }
};

/**
 * @brief The geometry of a tile in memory, for a renderer
 *
 * The data is shared and never changed, so that a copy can be given to another thread.
 */
struct TileMeshes {
    quint64 id = 0; /**< A tile that is built again gets another one */
    TileKey key;
    bool visible = false;
    MeshData ground;
    MeshData buildings; /**< Empty if there are none */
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
    /** How many levels a tile may load more than it is made for. Further away the smallest items can't be seen. */
    static constexpr int max_extra_detail = 2;

    /** @param maps They are used by other threads, see MapCollection::maps() */
    explicit TileBuilder(std::vector<Map> maps) : m_maps(std::move(maps)), m_ground(m_maps) {}
    const std::vector<Map> &maps() const { return m_maps; }

    /**
     * @brief Build a tile
     *
     * @param detail The order of the layout to draw the tile with, which is the one of the zoom of the camera and not
     * the level of the tile. It decides what is drawn, with which colours, and how wide lines are in the map: a layout
     * gives widths in pixels for an order, so a road of 21 pixels at order 14 is 21 units wide, and one of 156 pixels
     * at order 18 is 9.75 units wide. All tiles that are on the screen at once need the same order, otherwise a road
     * would end or change its width at the border between two tiles. Only the items that are loaded and the labels
     * depend on the level of the tile, see itemDetail(). A negative value is the level of the tile.
     * @param canceled Stops building as soon as this is set
     * @return The tile, or `nullptr` if it was canceled
     */
    std::unique_ptr<TileMeshData> build(
        const TileKey &key, std::shared_ptr<const MapStyle> style, const std::atomic<bool> &canceled,
        int detail = -1) const;

    /** The order that the items and labels of a tile are chosen with if it is drawn with the order `detail` */
    static int itemDetail(const TileKey &key, int detail) { return std::min(detail, key.lod + max_extra_detail); }

   private:
    std::vector<Map> m_maps;
    MapGround m_ground;
};
