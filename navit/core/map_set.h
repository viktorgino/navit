#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_driver.h"
#include "core/sea_merger.h"
#include "point2i.h"

class NavitRoutingData;
class PackageOutline;
struct GroundPart;
struct RegionPackage;

/**
 * @brief A map that was opened by a plugin
 *
 * Copies of it refer to the same map, which is closed with the last one, by the thread that had it. Its items can be
 * read by several threads at the same time.
 *
 * A package is one map with up to three drivers: for the tiles, for the streets in the data for routes, and for the
 * index of the search, see MapDriver::placeIndex(). This uses the first one unless it is from MapCollection::maps(),
 * forUse() or find_map().
 */
class Map {
   public:
    /** No map */
    Map() = default;
    /** @param package The one that the file of the driver belongs to, if any */
    Map(std::shared_ptr<const MapDriver> driver, MapOptions options,
        std::shared_ptr<const RegionPackage> package = nullptr);

    /**
     * @brief Open a map with the plugin for its type, on any thread
     *
     * The type `package` is a folder with the map of a region, see RegionPackage. The plugin for its tiles is used. If
     * the path is of several ones, see MapCollection::open(), this is only the first of them.
     *
     * @param[out] problem Why a package or a part of it can't be used, for the user. This and all other reasons are
     * logged as well.
     */
    static Map open(const MapOptions &options, QString *problem = nullptr);

    explicit operator bool() const { return m_state != nullptr; }
    bool operator==(const Map &) const = default;

    /** It exists as long as this map */
    const MapDriver &driver() const { return *m_driver; }
    MapId id() const { return driver().id(); }
    enum projection projection() const { return driver().projection(); }
    const MapOptions &options() const { return m_state->options; }
    /** `nullptr` if it isn't a map of the type `package` */
    const RegionPackage *package() const { return m_state->package.get(); }
    /** @brief The data for routes of a package. `nullptr` if there is none, or no plugin for it. Who has it keeps its
     * file open, like the map does. */
    const std::shared_ptr<NavitRoutingData> &routing() const { return m_state->routing; }
    /** @brief The area of the package on the map, empty if it isn't one. See MapGround. */
    const std::vector<std::shared_ptr<const PackageOutline>> &outlines() const { return m_state->outlines; }
    LandCounter &land() const { return m_state->land; }

    /** @brief Whether the map is used for something: it has the data, see MapDriver::supports(), and it is enabled. For
     * `Route` and `Search` that is the same as for `Display`, unless it is set. `Streets` belongs to `Route`. */
    bool isActive(MapUse use = MapUse::Display) const { return static_cast<bool>(forUse(use)); }
    /** @return This map with its driver for a use, no map if it isn't active for that */
    Map forUse(MapUse use) const;
    /** @return This map with one of its drivers, no map if that isn't one of them */
    Map withDriver(MapId id) const;
    /** @brief Whether the user wants to have this map, also if it doesn't have the data. See isActive(). */
    bool isEnabled(MapUse use = MapUse::Display) const { return m_state->isEnabled(use); }
    void setActive(bool active, MapUse use = MapUse::Display);
    /** @brief Everything that setActive() has changed, for another version of the same map */
    struct Enabled {
        bool display = true;
        std::optional<bool> route, search; /**< Nothing if it is the same as `display` */
    };
    Enabled enabled() const { return {m_state->display, m_state->route, m_state->search}; }
    void setEnabled(const Enabled &enabled);

    /** @return Whether somebody still has the map or a part of it, so that its files are open */
    std::function<bool()> openCheck() const;

   private:
    struct State {
        std::shared_ptr<const MapDriver> driver;
        MapOptions options;
        std::shared_ptr<const RegionPackage> package;
        std::shared_ptr<NavitRoutingData> routing; /**< Has the driver for the streets, see drivers() */
        std::unique_ptr<const MapDriver> search_index;
        /* the core changes them while others look for the maps that they need */
        std::atomic<bool> display = true;
        std::atomic<std::optional<bool>> route{}, search{};
        LandCounter land;
        const std::vector<std::shared_ptr<const PackageOutline>> outlines;

        State(
            std::shared_ptr<const MapDriver> driver, MapOptions options, std::shared_ptr<const RegionPackage> package);
        std::array<const MapDriver *, 3> drivers() const;
        bool isEnabled(MapUse use) const;
    };
    std::shared_ptr<State> m_state;
    const MapDriver *m_driver = nullptr; /**< One of the #m_state */

    static Map openPackage(const MapOptions &options, QString &problem);
};

/** @return The map that an item belongs to with the driver for it, no map if it isn't one of these */
Map find_map(std::span<const Map> maps, MapId id);

/**
 * @brief The maps that are used together
 *
 * It never changes, another collection replaces it if there are other maps, see Navit::setMaps(). Who is still busy
 * with the last one has a copy of it, or of some of its maps, which stay open as long as that exists.
 *
 * Can be used by any thread.
 */
class MapCollection {
   public:
    MapCollection() = default;
    explicit MapCollection(std::vector<Map> maps, QStringList problems = {})
        : m_maps(std::move(maps)), m_problems(std::move(problems)) {}

    /**
     * @brief Open several maps
     *
     * That can take long if the disk is slow, so the threads of the core and of the user interface shouldn't do this
     * while the program is used, see Navit::openMaps().
     *
     * If several packages are of the same region, only the newest build is used. The path of a package can have
     * wildcards, then these are all folders that match. It can also be the folder of all maps. Their options have the
     * path without wildcards and variables. For a region that Navit has installed only one build is opened, and the
     * next one if that isn't possible, see InstalledMaps.
     *
     * @param options A map that can't be opened is left out, and the reason is logged
     * @param current Maps with the same options are taken from here instead of opening them again. They stay as they
     * are, also whether they are enabled. A new version of a map needs another path because of that.
     * @param canceled No more maps are opened as soon as this is set
     */
    static MapCollection open(
        const std::vector<MapOptions> &options, const MapCollection &current = MapCollection(),
        const std::atomic<bool> *canceled = nullptr);

    /** The maps that are enabled and have the data */
    std::vector<Map> maps(MapUse use = MapUse::Display) const;
    /**
     * @brief The maps for `Streets`, in groups that can be used together
     *
     * A package has the same streets as another map of its region once more, but with other numbers and other
     * junctions. So only one of these groups should be used for a place. The first one has all maps that aren't
     * packages, it can be empty. Then there is one for each package.
     */
    std::vector<std::vector<Map>> streetSources() const;
    std::span<const Map> all() const { return m_maps; }
    bool contains(MapId id) const { return static_cast<bool>(find_map(m_maps, id)); }
    /** The names of the packages that the user wants to search, but whose part for that is damaged, missing or too old.
     * maps() doesn't have them. */
    QStringList regionsWithoutSearch() const;
    /** @param distance Only the ones that are at most so far away from the center, in meters */
    QStringList regionsWithoutSearch(const GeoCoord &center, double distance) const;
    /** What open() couldn't use of the packages, one text for the user for each of them */
    const QStringList &problems() const { return m_problems; }

    /** @brief Switch the new builds of regions on or off like the ones that they replace */
    void keepEnabled(const MapCollection &last);

    /** Whether it has the same maps in the same order */
    bool operator==(const MapCollection &other) const { return m_maps == other.m_maps; }

   private:
    std::vector<Map> m_maps;
    QStringList m_problems;
};

/** @brief The lines around the part of an area that continues in other items, see MapItem::cutBorder() */
struct CutBorder {
    std::vector<PointList> outline; /**< Empty if there is only more of the area all around */
    std::vector<PointList> holes;   /**< The same for the borders of MapItem::holes() */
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
    /** The one that its map has, all functions below convert it */
    enum projection mapProjection() const { return m_map_pro; }

    /** The position of a point, or the first one of a line or an area */
    std::optional<Point2i> position();
    /** All coordinates, they are valid until another function for coordinates is called */
    std::span<const Point2i> coords();
    /** All coordinates, but nothing if the rectangle around them is outside of the area that was asked for */
    std::span<const Point2i> coordsInArea();
    /** The polygons that don't belong to an area */
    std::vector<PointList> holes();
    /**
     * @brief Where the border of an area is, if the item is only a part of it
     *
     * The rest of the line around the item is only there because the map was cut, see ItemReader::cutAt().
     *
     * @return Nothing for all other items, they have the border that is in coords() and holes()
     */
    std::optional<CutBorder> cutBorder();

    /** A text, empty if the item doesn't have the attribute */
    QString text(enum attr_type type);
    /**
     * @brief What is written beside the item on the map
     *
     * Of a house it is the number. A package can also have the name of the shop or office at this address, which would
     * be a place without its symbol.
     */
    QString label();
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
    /** Call a function with each of the holes, in the projection of the map */
    template <class Function>
    void forEachHole(Function function) {
        forEach(attr_poly_hole, [&](const Attribute &attribute) {
            if (const auto *hole = std::get_if<std::span<const Point2i>>(&attribute.value)) function(*hole);
        });
    }
};

/** Which items should be read */
struct MapQuery {
    std::optional<CoordRect> area;       /**< Everything if it isn't set. There may be items that are outside. */
    enum projection pro = projection_mg; /**< Of the area, and of the coordinates of the items */
    int order = 18;                      /**< Level of detail, 0 is the whole world */
    /** For drawing: leave out the sea of a map where another one has land, see SeaMerger. Needs an area. */
    bool merge_sea = false;
    /** For drawing: leave out what is hidden by a package, see MapGround. It has to be the one for the same area, and
     * exist as long as the cursor. */
    const GroundPart *ground = nullptr;
};

/**
 * @brief Reads the items of maps
 *
 *     MapCursor cursor(collection.maps(), {.area = area});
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
    bool isHidden() const;
    bool hasOtherCompletePackage(std::size_t index) const;
    bool isElsewhere(std::size_t index, std::uint64_t tile, const CoordRect &square) const;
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
