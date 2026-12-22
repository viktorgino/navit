#pragma once

#include <cstddef>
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

/** What the maps are needed for, each of them can be disabled separately */
enum class MapUse { Any, Display, Route, Search };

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

    explicit ItemReader(const MapDriver *map) { m_item.map = map; }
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
     * @brief Where the current item was cut, if it is a part of an area that continues in another item
     *
     * The parts of its border that are outside of the rectangle or on it are only there because of the cut. They are
     * not to be drawn as a line.
     */
    virtual std::optional<CoordRect> cutAt() const { return std::nullopt; }

   protected:
    ItemRef m_item;
};

/** What is searched for. Each one needs a result of the level before. */
enum class SearchLevel { Country, Town, Street, HouseNumber };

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
    virtual ~MapDriver() = default;

    /** Of all coordinates of the map */
    virtual enum projection projection() const { return projection_mg; }

    /**
     * @brief Whether the map has the data for a use
     *
     * It isn't used for the others. Streets that aren't connected would not only be useless for a route: it could begin
     * on one of them, although another map has the same street.
     */
    virtual bool supports(MapUse) const { return true; }

    /**
     * @brief Read items
     *
     * @param selection Everything if it isn't set. A driver may also return items that are outside.
     */
    virtual std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const = 0;

    /** @return `nullptr` if there are no results, or if the map can't be searched */
    virtual std::unique_ptr<ItemReader> search(const MapSearchQuery &) const { return nullptr; }
};

/** @brief How to open a map, from the configuration */
struct MapOptions {
    QString type; /**< The name of a driver, like `binfile` */
    QString path; /**< May contain variables, see NavitPaths::expand() */
};

/** @brief The result of opening a map */
struct MapOpenResult {
    std::unique_ptr<MapDriver> map; /**< `nullptr` if the map can't be opened */
    QString error;                  /**< Tells why */
};
