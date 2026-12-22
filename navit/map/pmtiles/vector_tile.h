#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "core/attribute_type.h"
#include "core/item_type.h"

/**
 * @brief The items of a vector tile
 *
 * See https://github.com/mapbox/vector-tile-spec/tree/master/2.1. A feature has the attribute `type` with the name of
 * an ItemType, other features are left out. A feature with several lines or areas becomes several items.
 *
 * All coordinates are in the units of the tile, y grows to the south. Tiles overlap a bit, this is how each part of the
 * map gets into one of them:
 *  - Points belong to the tile that they are in.
 *  - Lines end at the border of the tile, where the next tile continues them.
 *  - Areas may reach over the border, so that there is no gap. See VectorTile::isCut().
 *
 * It never changes, so that several threads can read it at the same time.
 */
class VectorTile {
   public:
    /** Coordinates are stored with 16 bits. A tile usually has 4096 units, and the overlap is small. */
    struct Point {
        std::int16_t x = 0;
        std::int16_t y = 0;

        bool operator==(const Point &) const = default;
    };
    struct Box {
        std::int16_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;

        bool intersects(const Box &other) const {
            return x0 <= other.x1 && x1 >= other.x0 && y0 <= other.y1 && y1 >= other.y0;
        }
    };
    struct Item {
        enum item_type type = type_none;
        Box box;
        std::uint32_t part = 0;      /**< The first one, the ones up to the next item belong to it. See part() */
        std::uint32_t attribute = 0; /**< The first one, the ones up to the next item belong to it */
        std::int16_t extent = 0;     /**< How many units the width of the tile has */
    };
    struct TextPlace {
        std::uint32_t offset = 0, size = 0;
    };
    using Value = std::variant<int, TextPlace>;
    struct Property {
        enum attr_type type = attr_none;
        Value value;
    };

    /**
     * @brief Decode the content of a tile
     *
     * @param[out] error Why it can't be used
     * @return `nullptr` if it is damaged
     */
    static std::shared_ptr<const VectorTile> decode(std::span<const unsigned char> data, const char *&error);

    std::size_t size() const { return m_items.size() - 1; }
    const Item &item(std::size_t i) const { return m_items[i]; }
    /** The number of lines of the item. An area has its border and then its holes. */
    std::size_t parts(std::size_t i) const { return m_items[i + 1].part - m_items[i].part; }
    std::span<const Point> part(std::size_t item, std::size_t i) const {
        const std::size_t part = m_items[item].part + i;
        return std::span(m_points).subspan(m_parts[part], m_parts[part + 1] - m_parts[part]);
    }
    std::span<const Property> properties(std::size_t i) const {
        return std::span(m_properties).subspan(m_items[i].attribute, m_items[i + 1].attribute - m_items[i].attribute);
    }
    std::string_view text(TextPlace place) const { return std::string_view(m_texts).substr(place.offset, place.size); }
    /** Whether it is an area that can continue in another tile. Its border outside of the tile is not a real one. */
    bool isCut(std::size_t i) const {
        const Item &item = m_items[i];
        return ItemType(item.type).isArea() &&
               (item.box.x0 <= 0 || item.box.y0 <= 0 || item.box.x1 >= item.extent || item.box.y1 >= item.extent);
    }

    /** What it needs in the memory */
    std::size_t bytes() const;

   private:
    friend class VectorTileDecoder;

    std::vector<Item> m_items;          /**< The last one only marks the end */
    std::vector<std::uint32_t> m_parts; /**< The first point of each part, and the end */
    std::vector<Point> m_points;
    std::vector<Property> m_properties;
    std::string m_texts;
};
