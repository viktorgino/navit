#pragma once

#include <span>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/item_type.h"
#include "core/place_index.h"
#include "core/search_words.h"

/** @brief A map for find_places() */
struct SearchedMap {
    MapId map = MapId::None;
    const PlaceIndex *index = nullptr; /**< Has to exist during the search */
    QString name;                      /**< For PlaceResults::searched */
    /** What the region and its country are called, in all languages, and the codes of the country. People write that
     * behind an address, but the index doesn't have it: "cardiff, wales, uk". */
    QStringList region_names = {};
};

/**
 * @brief Find what a text means: towns, streets, houses, points of interest, postcodes and coordinates
 *
 * It asks the maps as few questions as possible, for everything that parse_query() has read in the text. If nothing has
 * all of the words, some of them are left out, and PlaceResults::corrected_text has the others. Other typing errors
 * aren't corrected yet.
 *
 * It takes a while, so it isn't for the thread of the GUI or the core. It needs neither of them, and nothing that it
 * gets is changed. The text is never written to the log.
 *
 * @param maps What all of them have is in one list
 * @param stop Is looked at between the questions, and by the maps. After a cancel there are no results, at the end of
 * the time there is what was found until then.
 */
PlaceResults find_places(
    const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop);
