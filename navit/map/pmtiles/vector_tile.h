#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/attribute_type.h"
#include "core/cached_file.h"
#include "core/item_type.h"

/**
 * @brief The items of a vector tile
 *
 * See https://github.com/mapbox/vector-tile-spec/tree/master/2.1. A feature has the attribute `type` with the name of
 * an ItemType, other features are left out. A feature with several lines or areas becomes several items.
 *
 * All coordinates are in the units of the tile, y grows to the south. The tiles of a map overlap, what is outside of
 * the border is cut off: points belong to the tile that they are in, and the next tile continues the lines and areas.
 * An area only keeps a bit of the overlap if a part of its real border is along the cut, see Item::cut.
 *
 * It is a view of the result of decode(), which is in the cache of the files, so it must not exist longer than its map.
 */
class VectorTile {
   public:
    struct Point {
        std::int16_t x = 0, y = 0;

        bool operator==(const Point &) const = default;
    };
    struct Box {
        std::int16_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;

        bool intersects(const Box &other) const {
            return x0 <= other.x1 && x1 >= other.x0 && y0 <= other.y1 && y1 >= other.y0;
        }
    };
    enum Side : std::uint8_t { West = 1, North = 2, East = 4, South = 8 };
    struct Item {
        enum item_type type = type_none;
        Box box;
        std::uint32_t part = 0; /**< The first one, the ones up to the next item belong to it. See part() */
        /** The first one and the one after the last. Items from the same feature share them. */
        std::uint32_t property = 0, property_end = 0;
        std::int16_t extent = 0; /**< How many units the width of the tile has */
        /** The sides of the tile at which the area continues in the next one, a combination of Side */
        std::uint8_t cut = 0;
        /** In square units, of a building that is cut: the size of its whole border. 0 if it isn't known. */
        std::uint32_t whole_size = 0;
    };
    /** @brief An attribute with a number or a text */
    struct Property {
        enum attr_type type = attr_none;
        std::int32_t number = 0; /**< Where the text begins if it is one */
        std::int32_t text_size = -1;

        bool isText() const { return text_size >= 0; }
    };

    /**
     * @brief Decode the content of a tile
     *
     * @param[in,out] problem What is wrong with it, not changed if it is right or if there was already a problem when
     * it was read. What isn't damaged can be used in any case, that may be nothing.
     */
    static CachedFile::Made decode(std::span<const unsigned char> data, const char *&problem);

    /** @param decoded From decode(), it has to exist as long as this */
    explicit VectorTile(const unsigned char *decoded);
    /** This keeps the data */
    explicit VectorTile(CachedFile::Data decoded) : VectorTile(decoded.bytes()) { m_data = std::move(decoded); }

    /** Whether decode() has found a problem, so that something can be missing */
    bool isDamaged() const { return m_is_damaged; }
    /** How much memory it needs */
    std::size_t bytes() const { return m_data.size(); }
    std::size_t size() const { return m_items.size() - 1; }
    const Item &item(std::size_t i) const { return m_items[i]; }
    /** The number of lines of the item. An area has its border and then its holes. */
    std::size_t parts(std::size_t i) const { return m_items[i + 1].part - m_items[i].part; }
    std::span<const Point> part(std::size_t item, std::size_t i) const {
        const std::size_t part = m_items[item].part + i;
        return m_points.subspan(m_parts[part], m_parts[part + 1] - m_parts[part]);
    }
    std::span<const Property> properties(std::size_t i) const {
        return m_properties.subspan(m_items[i].property, m_items[i].property_end - m_items[i].property);
    }
    std::string_view text(const Property &property) const {
        return m_texts.substr(static_cast<std::size_t>(property.number), static_cast<std::size_t>(property.text_size));
    }

   private:
    CachedFile::Data m_data;
    std::span<const Item> m_items;          /**< The last one only marks the end */
    std::span<const std::uint32_t> m_parts; /**< The first point of each part, and the end */
    std::span<const Property> m_properties;
    std::span<const Point> m_points;
    std::string_view m_texts;
    bool m_is_damaged = false;
};
