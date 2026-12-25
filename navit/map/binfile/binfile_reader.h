#pragma once

#include <optional>
#include <string>
#include <vector>

#include "core/map_driver.h"
#include "tile_archive.h"

/**
 * @brief Reads the items of a binfile map
 *
 * An item consists of numbers of 32 bits: how many of them follow, the type, the size of the coordinates, the
 * coordinates and then the attributes. An attribute has the number of the ones that follow, its type and its value.
 *
 * Nothing is copied: coordinates and texts are the ones in the tile.
 */
class BinfileReader : public ItemReader {
   public:
    BinfileReader(MapId map, const TileArchive &archive) : ItemReader(map), m_archive(archive) {}

    /** @brief Read the index and the tiles that it refers to, except for the ones that are outside of the selection */
    void start(const std::optional<MapSelection> &selection);
    /** @brief Read the towns of a country. @param first_letters Leave out tiles without such a town. Case folded. */
    void startCountry(int country, const std::string &first_letters);
    /** @brief Read a part of a tile, or everything from an offset if there is no size */
    void startTile(int tile, int offset = 0, std::optional<int> size = std::nullopt);
    /** @brief Read a single item. This does the same as find(), but next() returns it. */
    void startItem(ItemId id);

    Step next() override;
    bool find(ItemId id) override;
    std::span<const Point2i> coords() override;
    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override;

    /** The first attribute of a type */
    std::optional<Attribute> first(enum attr_type type);
    /** @brief Whether the map has an index of towns. Only reads the index. Afterwards something has to be started. */
    bool hasTowns();
    /** Whether the current item is in a tile that another tile refers to */
    bool isInSubTile() const { return m_tiles.size() > 1; }

   private:
    /** A part of a tile that is being read. The offsets count numbers, not bytes. */
    struct Level {
        Tile tile;
        std::size_t next;
        std::size_t end;
    };
    struct Country {
        int id;
        std::string first_letters;
    };

    const TileArchive &m_archive;
    std::optional<MapSelection> m_selection;
    std::optional<Country> m_country;
    std::vector<Level> m_tiles;

    /* the current item in the tile of the last level */
    const std::int32_t *m_words = nullptr; /**< The tile */
    std::size_t m_coords = 0;
    std::size_t m_attributes = 0;
    std::size_t m_end = 0;

    std::vector<Attribute> m_group;
    PointList m_converted, m_converted_hole; /**< Only for computers with another byte order */

    void clear();
    bool openTile(int number, std::size_t offset = 0, std::optional<std::size_t> size = std::nullopt);
    /** @return `false` if the level has no more items, or if the next one is damaged */
    bool readItem(Level &level);
    void enterSubmap();
    void enterCountry();

    int word(std::size_t offset) const { return Tile::word(m_words + offset); }
    /** Of an attribute. The offset is the one of its size, afterwards it is the one of the next attribute. */
    bool readAttribute(std::size_t &offset, enum attr_type &type, std::span<const std::int32_t> &value) const;
    std::optional<Attribute> defaultLabel();
    AttributeValue value(enum attr_type type, std::span<const std::int32_t> data);
    /** @param buffer Is used if the numbers have to be converted */
    static std::span<const Point2i> points(std::span<const std::int32_t> data, PointList &buffer);
};
