#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

#include <QString>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "point2i.h"

#include "core/attribute_type.h"

/**
 * @file
 * @brief What a plugin for maps has to implement, see NavitMapFactory
 *
 * The rest of Navit uses the classes of core/map_set.h, which are based on these.
 */

/** What maps are needed for. The user can switch a map off for some of it, and not every map has the data for all. */
enum class MapUse {
    Any,
    Display,
    Route,   /**< Our own router makes its graph from it */
    Streets, /**< To find the street of a position, its name and its speed limit, or the one of a traffic jam */
    Search,
};

/** @brief The place of an item in its map. What the numbers mean is up to the driver. */
struct ItemId {
    int hi = 0;
    int lo = 0;

    bool operator==(const ItemId &) const = default;
};

/** @brief A part of a tile, see attr_zipfile_ref_block */
struct TileBlock {
    int tile = 0;
    int offset = 0;
    int size = 0;

    bool operator==(const TileBlock &) const = default;
};

/** @brief The smallest and the largest number that something applies to, see attr_order */
struct AttributeRange {
    short min = 0;
    short max = 0;

    bool operator==(const AttributeRange &) const = default;
};

/** @brief Another item of the same map, see attr_town_streets_item */
struct ItemLink {
    ItemType type;
    ItemId id;

    bool operator==(const ItemLink &) const = default;
};

struct Attribute;

/** @brief Attributes that belong together */
struct AttributeGroup {
    const Attribute *first = nullptr;
    std::size_t count = 0;

    const Attribute *begin() const { return first; }
    inline const Attribute *end() const;
};

/**
 * @brief The value of an attribute
 *
 * Which type it has depends on the type of the attribute, see attr_def.h. There is no value if the type isn't known.
 * Texts (in UTF-8), coordinates and groups belong to the reader, see ItemReader::attribute().
 */
using AttributeValue = std::variant<
    std::monostate, int, std::string_view, long long, double, ItemType, AttributeRange, GeoCoord, ItemId, ItemLink,
    TileBlock, std::span<const Point2i>, AttributeGroup>;

struct Attribute {
    enum attr_type type = attr_none;
    AttributeValue value;

    /** @return Empty if it isn't a text */
    std::string_view text() const {
        const auto *text = std::get_if<std::string_view>(&value);
        return text ? *text : std::string_view();
    }
    std::optional<int> number() const {
        const int *number = std::get_if<int>(&value);
        return number ? std::make_optional(*number) : std::nullopt;
    }
};

const Attribute *AttributeGroup::end() const { return first + count; }

/** @brief Which items of a map to read, in the projection of the map */
struct MapSelection {
    CoordRect area;
    int order = 18; /**< Level of detail, 0 is the whole world */
    /**
     * Whether another map is better for a tile, which is left out then. Only for maps that consist of vector tiles, it
     * gets the number of the tile in a PMTiles archive and its square. Not set if all tiles are needed.
     */
    std::function<bool(std::uint64_t number, const CoordRect &square)> is_elsewhere = {};
};

/**
 * @brief Reads items one after the other, and gives access to the current one
 *
 * It can only be used by one thread at the same time, and not longer than its map.
 */
class ItemReader {
   public:
    enum class Step {
        Item, /**< There is another item */
        Busy, /**< Nothing was found yet. This gives the caller the opportunity to stop, otherwise call it again. */
        End,  /**< There are no more items, or the rest of the map can't be read */
    };

    explicit ItemReader(MapId map) { m_item.map = map; }
    virtual ~ItemReader() = default;
    ItemReader(const ItemReader &) = delete;
    ItemReader &operator=(const ItemReader &) = delete;

    virtual Step next() = 0;
    /**
     * @brief Go to an item that has been read from the same map
     *
     * What next() returns afterwards isn't defined.
     *
     * @return `false` if there is no such item, or if the reader can't do this because it is the one of a search
     */
    virtual bool find(ItemId id) = 0;

    /** The current item. It is only valid after next() or find() was successful, like everything below. */
    const ItemRef &item() const { return m_item; }

    /** All coordinates in the projection of the map, they are valid until the next item is read */
    virtual std::span<const Point2i> coords() = 0;

    /**
     * @brief Get the next attribute
     *
     * @param type `attr_any` for all of them
     * @param[in,out] position Where to continue. It has to be 0 for the first attribute, and is only valid for the same
     * type and item afterwards.
     * @param[out] result Valid until the next call
     * @return `false` if there are no more
     */
    virtual bool attribute(enum attr_type type, std::size_t &position, Attribute &result) = 0;

    /**
     * @brief Where the current item was cut off, if it is a part of an area that continues in other items
     *
     * Maps that consist of tiles do this. What is on the border of the part, or outside of this rectangle, is only
     * there because of that: it is filled like the rest of the area, but gets no outline and no name.
     *
     * A side at which this area wasn't cut has to be further away (up to the largest number). Otherwise the outline
     * would be missing where the area really ends on that side, or one unit beside it.
     *
     * It is better if the parts overlap, so that they go more than one unit further than the sides where they were cut.
     * Then a border along such a side can be told from the cut, and is kept by one of the two neighbours. For that both
     * need the same coordinates for it, and this has to be the rectangle without the overlap.
     *
     * @return In the projection of the map like coords(), nothing if the item is a whole area
     */
    virtual std::optional<CoordRect> cutAt() const { return std::nullopt; }

   protected:
    ItemRef m_item;
};

/** What is searched for. Each one needs a result of the level before. */
enum class SearchLevel { Country, Town, Street, HouseNumber };

class PlaceIndex;

/** @brief A search in one map */
struct MapSearchQuery {
    SearchLevel level = SearchLevel::Town; /**< The countries are not searched in the maps, see core/countries.h */
    /** The town of the street, or the street of the house number. For towns `lo` is the id of the country. */
    ItemId parent;
    std::string text;
    bool partial = true; /**< The text may be just the beginning of a name */
};

/**
 * @brief An open map
 *
 * All functions can be called by several threads at the same time.
 */
class MapDriver {
   public:
    MapDriver() : m_id(nextId()) {}
    MapDriver(const MapDriver &) = delete;
    MapDriver &operator=(const MapDriver &) = delete;
    virtual ~MapDriver() = default;

    /** The one of its items, see ItemRef */
    MapId id() const { return m_id; }

    /** Of all coordinates of the map */
    virtual enum projection projection() const { return projection_mg; }

    /**
     * @brief Whether the map has the data for a use
     *
     * A map that says no is never asked for it. It would be in the way of the others: a route could begin on one of its
     * streets, which isn't connected with anything, although another map has the same street.
     *
     * @param use Not `Any`
     */
    virtual bool supports([[maybe_unused]] MapUse use) const { return true; }

    /**
     * Whether the map has squares of sea (`type_poly_water_tiled`) everywhere outside of its region, like maptool makes
     * them. If there are several of these maps their sea has to be merged, see SeaMerger.
     */
    virtual bool hasTiledSea() const { return false; }

    /**
     * @brief Whether the map is one of a region, where a place without any item is land
     *
     * It isn't known where the region ends, so nobody can tell which places the map doesn't have. See MapGround. A map
     * with a trip, with a few places or with height lines only has what is in it: that is drawn above all others, and
     * it says nothing about what is around it.
     */
    virtual bool hasGround() const { return hasTiledSea(); }

    /**
     * @brief Whether the map has something in a tile, only for maps that consist of vector tiles
     *
     * If several of them have the same one, all but the best can leave it out, see MapSelection::is_elsewhere. Because
     * of that a tile that is damaged counts as missing. It may be read for this.
     *
     * @param number The number of the tile in a PMTiles archive
     */
    virtual bool hasTile([[maybe_unused]] std::uint64_t number) const { return false; }

    /**
     * @brief Whether no tile is missing for a selection, without the ones that are elsewhere
     *
     * This only looks at the list of the tiles, so that it is fast. A damaged tile isn't known before somebody has read
     * it, afterwards it is missing, too. Always true for maps of another kind.
     */
    virtual bool hasTiles([[maybe_unused]] const MapSelection &selection) const { return true; }

    /**
     * @brief Read items
     *
     * @param selection Everything if it isn't set. A driver may also return items that are outside.
     * @return `nullptr` if the map has no items at all, because it is only an index
     */
    virtual std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const = 0;

    /** @return `nullptr` if there are no results, or if the map can't be searched */
    virtual std::unique_ptr<ItemReader> search(const MapSearchQuery &) const { return nullptr; }

    /**
     * @brief All names of the map, to search for them without knowing the country or the town first
     *
     * @return `nullptr` if the map doesn't have that, otherwise it exists as long as this
     */
    virtual const PlaceIndex *placeIndex() const { return nullptr; }

   private:
    const MapId m_id;

    /** Not inline, because the libraries of the plugins must not have their own numbers */
    static MapId nextId();
};

/** @brief How to open a map, from the configuration */
struct MapOptions {
    QString type; /**< The name of a driver, like `binfile` */
    QString path; /**< May contain variables, see NavitPaths::expand() */
    /** It isn't opened. A package is also left out of a folder or a path with wildcards that has it. */
    bool is_off = false;

    bool operator==(const MapOptions &) const = default;
};

/** @brief The result of opening a map */
struct MapOpenResult {
    std::unique_ptr<MapDriver> map; /**< `nullptr` if the map can't be opened */
    QString error;                  /**< Tells why */
};
