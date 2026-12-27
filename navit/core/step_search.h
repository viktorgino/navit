#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/geo_coord.h"
#include "core/map_driver.h"
#include "core/place_search.h"
#include "core/search_words.h"

/**
 * @file
 * @brief The search for an address step by step in the maps with a PlaceIndex: a town, a street in it, a house
 */

/** @brief What the user looks for in one step */
struct StepRequest {
    SearchLevel level = SearchLevel::Town; /**< Not `Country`, these aren't in the maps */
    /** As it was typed. Without any text nothing is found, only a street has a list of all its houses. */
    QString text;
    /** ISO 3166-1 alpha 2, only for towns. All countries if it is empty. */
    QString country = {};
    /** The town of the streets, or the street of the houses. One of the results of the step before. */
    std::optional<FoundPlace> parent = {};
    GeoCoord center = {};    /**< Towns that are closer to it are better */
    std::size_t limit = 200; /**< Number of towns or streets, nobody reads more. A street has all of its houses. */
    QStringList failed_regions = {}; /**< The regions whose maps can't even be asked, for StepResults::failed */
    std::chrono::milliseconds time_limit{2000}; /**< After it there is what was found until then */
};

/** @brief What was found for one step */
struct StepResults {
    std::vector<FoundPlace> places; /**< Best first, the houses in their order. Each one is only there once. */
    /** What was searched instead, because nothing is called like the text. Empty if nothing was corrected. */
    QString corrected_text;
    /** `false` if there are others: a short text fits to too many names, or there was not enough time */
    bool is_complete = true;
    QStringList failed; /**< The regions whose index can't be read (now), so something may be missing */

    bool operator==(const StepResults &) const = default;
};

/**
 * @brief Search for a town, a street in a town or a house in a street
 *
 * find_places() has to guess what the user means. Here it is known, so the names only have to fit to the text: the end
 * of its last word can be missing, and it can be in any language, abbreviated or written in another way, as there. The
 * other words can also be the ones of the town or the county: "newport gwent". If nothing fits, typing errors are
 * corrected.
 *
 * **Towns** are also villages, hamlets and districts, but neither farms nor the names of fields. **Streets** are the
 * ones of the chosen town and of its districts. At a border they come from all maps that have the town. The pieces of
 * a street are one result, find_street_houses() finds the numbers of all of them.
 *
 * It reads from the disk, see SearchService::search().
 */
StepResults find_step(
    const StepRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop);
