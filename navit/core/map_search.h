#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <vector>

#include <QString>

#include "core/address.h"
#include "core/countries.h"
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
    ItemType type;
    QString name;
    QString icon; /**< Only for ItemType::isCustomPoi() */
    MapCoord position;
    int distance = 0; /**< In meters */
    Address address;
};

struct PoiRequest {
    MapCoord center;
    double distance = 1000;            /**< In meters */
    std::optional<ItemType> type = {}; /**< All if it isn't set */
    size_t limit = 200;                /**< Leave out the ones that are further away */
};

/**
 * @brief Get the points of interest around a position
 *
 * @param found Is called with the results, the closest one is the first. Finding their addresses takes some time.
 * @param canceled Return as soon as this is set, `progress` is only called now and then
 */
void search_pois(
    const std::vector<Map> &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
    const SearchProgress &progress, const std::atomic<bool> *canceled = nullptr);
