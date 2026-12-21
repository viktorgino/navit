#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "point2i.h"

extern "C" {
#include "attr.h"
#include "map.h"
}

struct mapset;
struct mapset_handle;

struct MapRectDeleter {
    void operator()(struct map_rect *rect) const { map_rect_destroy(rect); }
};

/** @brief A query of a map of the C interface, from `map_rect_new()`. The map has to exist longer. */
using MapRectPtr = std::unique_ptr<struct map_rect, MapRectDeleter>;

struct MapSetHandleDeleter {
    void operator()(struct mapset_handle *handle) const;
};

/** @brief Goes through the maps of a mapset of the C interface, from `mapset_open()` */
using MapSetHandlePtr = std::unique_ptr<struct mapset_handle, MapSetHandleDeleter>;

/**
 * @brief A map that is opened by a plugin or created by the core
 *
 * This doesn't own the map, it exists as long as the mapset that it belongs to.
 */
class Map {
   public:
    explicit Map(struct map *map = nullptr) : m_map(map) {}

    struct map *handle() const { return m_map; }
    enum projection projection() const { return map_projection(m_map); }
    /** The type in the configuration, for example `binfile` */
    QString type() const;
    /**
     * @brief Whether the map is read from a file
     *
     * Such a map can be read by several threads at the same time. The other ones are made by the core (like the one of
     * the route), and can only be used on its thread.
     */
    bool isFile() const;

    bool operator==(const Map &) const = default;

   private:
    struct map *m_map;
};

/** What the maps are needed for, each of them can be disabled separately */
enum class MapUse { Any = 0, Display = 1, Route = 2, Search = 3 };

/** Gives up a reference to a mapset. The mapset is destroyed, and its maps are closed, with the last reference. */
struct MapSetUnref {
    void operator()(struct mapset *mapset) const;
};

/** @brief Keeps a mapset of the C interface alive, the counterpart of `mapset_new()` */
using MapSetPtr = std::unique_ptr<struct mapset, MapSetUnref>;

/** @brief The maps that are used together. It doesn't own them, and can only be used on the thread of the core. */
class MapSet {
   public:
    explicit MapSet(struct mapset *mapset = nullptr) : m_mapset(mapset) {}

    std::vector<Map> maps(MapUse use = MapUse::Display) const;
    /** The ones that other threads can read, see Map::isFile() */
    std::vector<Map> files(MapUse use = MapUse::Display) const;

   private:
    struct mapset *m_mapset;
};

/**
 * @brief An item while it is read from a map
 *
 * The functions can be called in any order. All coordinates are converted to the projection of the query.
 */
class MapItem {
   public:
    /**
     * @param item An item of the C interface, only needed as long as this is used
     * @param selection The area for coordsInArea(), in the projection of the map
     */
    explicit MapItem(
        struct item *item, enum projection pro = projection_mg, const struct map_selection *selection = nullptr);

    ItemType type() const { return m_item->type; }
    ItemRef ref() const { return {m_item->type, m_item->id_hi, m_item->id_lo, m_item->map}; }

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
        struct attr attr{};
        item_attr_rewind(m_item);
        while (item_attr_get(m_item, type, &attr)) function(attr);
    }

   private:
    friend class MapCursor;
    struct item *m_item = nullptr;
    enum projection m_pro;
    enum projection m_map_pro;
    const struct map_selection *m_selection;
    std::vector<struct coord> m_coords; /**< In the projection of the map, reused for the next item */
    PointList m_points;

    explicit MapItem(enum projection pro) : m_pro(pro), m_map_pro(pro), m_selection(nullptr) {}
    void set(struct item *item, enum projection map_pro, const struct map_selection *selection);
    void read(std::size_t max);
    std::span<const Point2i> convert();
    Point2i convert(const struct coord &c) const;
};

/** Which items should be read */
struct MapQuery {
    std::optional<CoordRect> area;       /**< Everything if it isn't set. There may be items that are outside. */
    enum projection pro = projection_mg; /**< Of the area, and of the coordinates of the items */
    int order = 18;                      /**< Level of detail, 0 is the whole world */
};

/**
 * @brief Reads the items of maps
 *
 *     MapCursor cursor(mapset.maps(), {.area = area});
 *     while (MapItem *item = cursor.next()) ...
 *
 * The maps have to exist until it is destroyed.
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

    enum class Step {
        Item, /**< There is another item, see item() */
        Busy, /**< The map is being downloaded, try again later */
        End,
    };
    /** Like next(), but never waits for a download */
    Step step();
    MapItem &item() { return m_item; }

   private:
    std::vector<Map> m_maps;
    std::size_t m_next_map = 0;
    MapQuery m_query;
    const std::atomic<bool> *m_canceled;
    struct map_selection m_selection{}; /**< For the current map, which has a pointer to it */
    MapRectPtr m_rect;
    MapItem m_item;

    bool openNextMap();
};

/** Get a text of a map, converted from its character set */
QString map_text(struct map *map, const char *text);
