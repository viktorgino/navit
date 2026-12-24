#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/address.h"
#include "core/countries.h"
#include "core/found_place.h"
#include "core/map_set.h"

/** @brief A country, town, street or house that was found */
struct SearchResult {
    SearchLevel level = SearchLevel::Country;
    ItemRef item;
    std::optional<MapCoord> position; /**< Not known for countries */
    QString name;                     /**< Of a house this is the number */

    /* only for towns */
    QString district;
    QString postal;
    QString municipality;
    QString county;
    QString state;

    static SearchResult fromCountry(const Country &country);
    /** The name with the district */
    QString displayName() const;
};

/**
 * @brief Get the address of a place for people, for example `Main Street 5, 12345 Springfield, Germany`
 *
 * @param path The place, after the street, town and country that it belongs to. Each of them can be missing.
 */
QString format_address(const std::vector<SearchResult> &path);

struct SearchRequest {
    SearchLevel level = SearchLevel::Country;
    QString text;
    bool partial = true; /**< The text may be just the beginning of a name */
    /** The country of the town, the town of the street, or the street of the house number */
    std::optional<SearchResult> parent;
};

/**
 * @brief Called regularly during a search, which stops if it returns false
 *
 * This happens on the thread of the search.
 */
using SearchProgress = std::function<bool()>;

/**
 * @brief Search in maps
 *
 * @param maps They can be read by several threads, see MapCollection::maps()
 * @param found Is called with each result, before others are searched
 */
void search_maps(
    const std::vector<Map> &maps, const SearchRequest &request, const std::function<void(SearchResult)> &found,
    const SearchProgress &progress);

/** @brief A point of interest */
struct PoiResult {
    ItemType type; /**< `type_none` if there is none for the #tag */
    /** Its brand or who operates it if it has no name. Empty if a map with an index doesn't know that either, then the
     * user has to see what it is. */
    QString name;
    QString icon; /**< Only for ItemType::isCustomPoi() */
    MapCoord position;
    int distance = 0; /**< In meters */
    Address address;
    /* only from a map with an index, see PlaceIndex */
    QString tag;  /**< What it is, like `amenity=fuel` */
    PlaceRef ref; /**< To ask for its details */
};

struct PoiRequest {
    MapCoord center;
    double distance = 1000;            /**< In meters */
    std::optional<ItemType> type = {}; /**< All if it isn't set, and there are no #categories */
    /** Instead of the #type: the places of all of these, see SearchCategory::id. The list belongs to the results for a
     * text, which are only from packages. So if the #center is outside of all packages the closest places in one of
     * them are found, and the other maps are only used if there are none. */
    QStringList categories = {};
    /** For the #categories outside of all packages: the closest places in one of them are only used if the other maps
     * have none. It is for a list that doesn't belong to the results for a text. */
    bool other_maps_first = false;
    size_t limit = 200; /**< Leave out the ones that are further away */

    /* The same for a map with an index. It is so fast that it can look further, and the user can ask for more. */
    double index_distance = 50'000;
    size_t index_limit = 50;
    /** With the time to open the file on a slow disk. If it takes longer the other maps are used. */
    std::chrono::milliseconds index_time{3000};
    /** Search only in the map with this id, to get more than the last time with a larger #index_limit */
    MapId more_of = MapId::None;
};

/** @brief What there is to know about a list of points of interest */
struct PoiSummary {
    double distance = 0; /**< How far was searched, in meters */
    /** A larger PoiRequest::index_limit may find more. If the disk is slow, perhaps only later. */
    bool has_more = false;
    /** Whether the place is in a map that was searched. A map without an index doesn't tell its area, there this is
     * whether it has a point of interest of any kind nearby. If not, an empty list doesn't mean that there is
     * nothing. */
    bool has_map = false;
    /** The name of a package that has the place, but no index that can be read, or not now. The results are from other
     * maps. */
    QString failed;
};

/**
 * @brief Get the points of interest around a position
 *
 * They come from one source: if the position is in the area of a package that can be searched, from the first one of
 * these. There the addresses are known. Otherwise all maps without an index are read, and finding the addresses takes
 * some time. That is also what happens if the index of the package can't be used.
 *
 * What a package knows to be closed for good is left out. Most of its car parks have no name, and nobody has noted
 * whether they are for everybody. So the ones with a name, a fee or public access come before the others at a similar
 * distance.
 *
 * @param maps The ones that are enabled for MapUse::Search are used
 * @param found Is called with the results, the closest one is the first
 * @param canceled Return as soon as this is set, `progress` is only called now and then
 */
PoiSummary search_pois(
    const MapCollection &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
    const SearchProgress &progress, const std::atomic<bool> *canceled = nullptr);

/**
 * @brief Find out what kinds of places the maps have
 *
 * A map without an index can't be asked. It counts as if it had all kinds that have a type of item, and so does a map
 * with an index that can't be read now: the list of the places tells the reason.
 *
 * @param maps See MapCollection::maps(MapUse::Search)
 * @param limit Only look at the first ones, which are the most useful ones for a driver
 * @return See SearchCategory::id, in the order of the file
 */
QStringList find_categories(const std::vector<Map> &maps, std::size_t limit, const std::atomic<bool> &canceled);
