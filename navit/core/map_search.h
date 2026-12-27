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
#include "core/opening_hours.h"

/** @brief A country, town, street or house that was found */
struct SearchResult {
    SearchLevel level = SearchLevel::Country;
    ItemRef item;
    std::optional<MapCoord> position; /**< Not known for countries */
    /** Only from a map with a PlaceIndex. What is in a town or a street of such a map is searched there, and not with
     * the #item. */
    std::optional<FoundPlace> place = {};
    QString name; /**< Of a house this is the number */

    QString district; /**< Of a town. A street or a house only has it if there is another one with the same name. */
    QString postal;   /**< Only of a town */
    /** What a town belongs to. Of a street it is the village or district in the town where it was searched. */
    QString municipality;
    /* only for towns */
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
    /* only for the maps with a PlaceIndex */
    GeoCoord center = {};            /**< Towns that are closer to it are better */
    QStringList failed_regions = {}; /**< See TextRequest::failed_regions */
};

/** @brief What there is to know about all results of one step */
struct StepSummary {
    /** What was searched instead of the text, because nothing is called like it. Empty if nothing was corrected. */
    QString corrected_text;
    /** `false` if there are others: a short text fits to too many names, or there was not enough time */
    bool is_complete = true;
    QStringList failed; /**< The regions that can't be searched (now), so something may be missing */

    bool operator==(const StepSummary &) const = default;
};

/**
 * @brief Called regularly during a search, which stops if it returns false
 *
 * This happens on the thread of the search.
 */
using SearchProgress = std::function<bool()>;

/**
 * @brief Search in the maps that don't have a PlaceIndex, and for countries
 *
 * TextSearch::findStep() searches in all maps.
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
    PlaceHours hours;
};

struct PoiRequest {
    MapCoord center;
    double distance = 1000;            /**< In meters */
    std::optional<ItemType> type = {}; /**< All if it isn't set, and there are no #categories */
    /** Instead of the #type: the places of all of these, see SearchCategory::id */
    QStringList categories = {};
    size_t limit = 200; /**< Leave out the ones that are further away */

    /* The same if there is a package within this distance. Its index is so fast that it can look further, and the user
     * can ask for more. */
    double index_distance = 50'000;
    size_t index_limit = 50;
    /** For all packages, with the time to open their files on a slow disk. If it takes longer the other maps are used.
     */
    std::chrono::milliseconds index_time{3000};

    /* to get more than the last time, with a larger #index_limit */
    std::vector<MapId> more_of = {}; /**< PoiSummary::maps of the last time, only these packages are searched */
    /** Where the places without a PlaceRef are that were already found. They are left out this time. */
    std::vector<Point2i> known = {};
};

/** @brief What there is to know about a list of points of interest */
struct PoiSummary {
    double distance = 0; /**< How far was searched, in meters */
    /** A larger PoiRequest::index_limit may find more. If the disk is slow, perhaps only later. */
    bool has_more = false;
    /** Whether the place is in a map that was searched, or something was found. A map without an index doesn't tell its
     * area, there this is whether it has a point of interest of any kind nearby. If not, an empty list doesn't mean
     * that there is nothing. */
    bool has_map = false;
    /** The names of the packages nearby without an index that can be read, or not now. The results are from the others.
     */
    QStringList failed = {};
    /** The packages that were searched, see PoiRequest::more_of */
    std::vector<MapId> maps = {};
};

/**
 * @brief Get the points of interest around a position
 *
 * They come from all packages nearby, and what several of them have is only there once. If one of them can't be read
 * any more when the user asks for more, the list goes on with the others. The maps without an index are read as well if
 * a part of the PoiRequest::distance is in no package that can be searched, but not what they have in the area of one:
 * there the package knows more. Reading them takes some time, so what is closer than anything of them is found before.
 *
 * What a package knows to be closed for good is left out. Most of its car parks have no name, and nobody has noted
 * whether they are for everybody. So the ones with a name, a fee or public access come before the others at a similar
 * distance.
 *
 * The places of the first page that are closed now come after all others, if somebody needs one at once. That is
 * SearchCategory::open_first, and the same for each further page.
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
