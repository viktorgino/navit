#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_driver.h"
#include "core/sea_merger.h"
#include "point2i.h"

/** What the maps are needed for, each of them can be disabled separately */
enum class MapUse { Any, Display, Route, Search };

/**
 * @brief A map that was opened by a plugin
 *
 * Copies of it refer to the same map, which is closed with the last one. Its items can be read by several threads at
 * the same time, but it can only be enabled and disabled on the thread of the core.
 */
class Map {
   public:
    /** No map */
    Map() = default;
    Map(std::shared_ptr<const MapDriver> driver, MapOptions options);

    /** @brief Open a map with the plugin for its type. The reason is logged if that isn't possible. */
    static Map open(const MapOptions &options);

    explicit operator bool() const { return m_state != nullptr; }
    bool operator==(const Map &) const = default;

    /** It exists as long as this map */
    const MapDriver &driver() const { return *m_state->driver; }
    MapId id() const { return driver().id(); }
    enum projection projection() const { return driver().projection(); }
    const MapOptions &options() const { return m_state->options; }
    LandCounter &land() const { return m_state->land; }

    /** @brief Whether the map is enabled for a use. For `Route` and `Search` that is the same as for `Display`, unless
     * it is set. */
    bool isActive(MapUse use = MapUse::Display) const;
    void setActive(bool active, MapUse use = MapUse::Display);

   private:
    struct State {
        std::shared_ptr<const MapDriver> driver;
        MapOptions options;
        bool display = true;
        std::optional<bool> route = std::nullopt, search = std::nullopt;
        LandCounter land;

        State(std::shared_ptr<const MapDriver> driver, MapOptions options)
            : driver(std::move(driver)), options(std::move(options)) {}
    };
    std::shared_ptr<State> m_state;
};

/** @return The map that an item belongs to, `nullptr` if it isn't one of these */
const Map *find_map(std::span<const Map> maps, MapId id);

/** @brief The maps that are used together. A copy has the same maps. Can only be used on the thread of the core. */
class MapSet {
   public:
    MapSet() = default;
    explicit MapSet(std::vector<Map> maps) : m_maps(std::move(maps)) {}

    void add(Map map) { m_maps.push_back(std::move(map)); }
    /** The maps that are enabled. Other threads can read them, also when the map set doesn't exist any more. */
    std::vector<Map> maps(MapUse use = MapUse::Display) const;

   private:
    std::vector<Map> m_maps;
};

/**
 * @brief An item while it is read from a map
 *
 * The functions can be called in any order. All coordinates are converted to the projection of the query.
 */
class MapItem {
   public:
    /**
     * @param reader The item is its current one. Only needed as long as this is used.
     * @param area For coordsInArea(), in the projection of the map
     */
    explicit MapItem(
        ItemReader &reader, enum projection map_pro = projection_mg, enum projection pro = projection_mg,
        const std::optional<CoordRect> &area = std::nullopt)
        : m_reader(&reader), m_map_pro(map_pro), m_pro(pro), m_area(area) {}

    ItemType type() const { return m_reader->item().type; }
    const ItemRef &ref() const { return m_reader->item(); }

    /** The position of a point, or the first one of a line or an area */
    std::optional<Point2i> position();
    /** All coordinates, they are valid until another function for coordinates is called */
    std::span<const Point2i> coords();
    /** All coordinates, but nothing if the rectangle around them is outside of the area that was asked for */
    std::span<const Point2i> coordsInArea();
    /** The polygons that don't belong to an area */
    std::vector<PointList> holes();

    /** A text, empty if the item doesn't have the attribute */
    QString text(enum attr_type type);
    std::optional<int> number(enum attr_type type);
    bool has(enum attr_type type);

    /** Get all values of an attribute that can exist more than once */
    template <class Function>
    void forEach(enum attr_type type, Function function) {
        Attribute attribute;
        for (std::size_t position = 0; m_reader->attribute(type, position, attribute);) function(attribute);
    }

   private:
    ItemReader *m_reader;
    enum projection m_map_pro;
    enum projection m_pro;
    std::optional<CoordRect> m_area;
    PointList m_points; /**< Only for another projection than the one of the map */

    std::span<const Point2i> read();
    std::span<const Point2i> convert(std::span<const Point2i> coords);
};

/** Which items should be read */
struct MapQuery {
    std::optional<CoordRect> area;       /**< Everything if it isn't set. There may be items that are outside. */
    enum projection pro = projection_mg; /**< Of the area, and of the coordinates of the items */
    int order = 18;                      /**< Level of detail, 0 is the whole world */
    /** For drawing: leave out the sea of a map where another one has land, see SeaMerger. Needs an area. */
    bool merge_sea = false;
};

/**
 * @brief Reads the items of maps
 *
 *     MapCursor cursor(mapset.maps(), {.area = area});
 *     while (MapItem *item = cursor.next()) ...
 */
class MapCursor {
   public:
    /**
     * @param canceled If this is set the cursor behaves as if there were no more items. Has to exist as long as the
     * cursor.
     */
    explicit MapCursor(std::vector<Map> maps, const MapQuery &query = {}, const std::atomic<bool> *canceled = nullptr);
    MapCursor(const MapCursor &) = delete;
    MapCursor &operator=(const MapCursor &) = delete;

    /** @return The next item, which is valid until the next call. `nullptr` if there are no more. */
    MapItem *next();

    using Step = ItemReader::Step;
    /** Like next(), but it also returns if nothing was found yet */
    Step step();
    MapItem &item() { return *m_item; }

   private:
    std::vector<Map> m_maps;
    std::size_t m_next_map = 0;
    MapQuery m_query;
    const std::atomic<bool> *m_canceled;
    std::unique_ptr<ItemReader> m_reader; /**< For the current map */
    std::optional<MapItem> m_item;        /**< Exists as long as the reader */
    std::unique_ptr<SeaMerger> m_sea;     /**< Gets the sea of the maps below, and is the last reader then */
    std::vector<std::size_t> m_sea_maps;  /**< Indices of the maps whose sea is merged */

    bool openNextMap();
    void prepareSea();
};

/**
 * @brief Reads a single item again
 *
 *     SingleItem item(maps, ref);
 *     if (item) ... item->text(attr_label) ...
 */
class SingleItem {
   public:
    /** @param maps Have to exist until this is destroyed. There is no item if its map isn't one of them. */
    SingleItem(std::span<const Map> maps, const ItemRef &ref, enum projection pro = projection_mg);

    explicit operator bool() const { return m_item.has_value(); }
    MapItem *operator->() { return &*m_item; }

   private:
    std::unique_ptr<ItemReader> m_reader;
    std::optional<MapItem> m_item;
};
