#pragma once

#include <functional>
#include <memory>
#include <span>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/item_type.h"
#include "core/place_index.h"
#include "core/region_package.h"
#include "core/search_words.h"
#include "core/vocabulary.h"

/** @brief A map for find_places() */
struct SearchedMap {
    MapId map = MapId::None;
    const PlaceIndex *index = nullptr; /**< Has to exist during the search */
    QString name;                      /**< For PlaceResults::searched */
    /** What the region and its country are called, in all languages, and the codes of the country. People write that
     * behind an address, but the index doesn't have it: "cardiff, wales, uk". */
    QStringList region_names = {};
    /** Gets all words of the #index, or waits for them. It returns `nullptr` if it has to stop, or if they can't be
     * read. It is only called if a text has typing errors. Without it they are read for each of these searches. */
    std::function<std::shared_ptr<const Vocabulary>(const SearchStop &)> vocabulary = {};
    /** For its area: a map that is too far away isn't asked for what is nearby, and at a border the map that has a
     * place in its area knows more about it than the other one. Without it the map can be anywhere. Has to exist during
     * the search. */
    const RegionPackage *package = nullptr;

    /** @return How far away the area of the map is in meters, 0 in it or if it isn't known */
    double distanceTo(const GeoCoord &position) const { return package ? package->distanceTo(position) : 0; }
};

/**
 * @brief Find what a text means: towns, streets, houses, points of interest, postcodes and coordinates
 *
 * It asks the maps as few questions as possible, for everything that parse_query() has read in the text. If no map has
 * something with all of the words, these are the next steps, always for all maps together:
 *
 *  -# Typing errors are corrected, see Spelling. First only words that are in no map, then all of them. A place in
 *     TextRequest::saved only counts if it has the words as they were typed.
 *  -# Some of the words are left out.
 *
 * There are two exceptions. If only a few rows have a word, towns and villages with a similar name are added:
 * "carmathen" is an error in the map. And "conway castle" is Conwy Castle, although there are castles around the Conway
 * Road.
 *
 * PlaceResults::corrected_text has what was really searched then. What begins like the text isn't an error: the user
 * may still type.
 *
 * It takes a while, so it isn't for the thread of the GUI or the core. It needs neither of them, and nothing that it
 * gets is changed. The text is never written to the log.
 *
 * At a border two maps have the same places. They are only there once in the results, see is_double(), and the
 * favourite of the user stays instead of the place that it is for.
 *
 * @param maps What all of them have is in one list. They are asked in this order, so the one that has the
 * TextRequest::center should be the first: it still has an answer if there is no time for the others.
 * @param stop Is looked at between the questions, and by the maps. After a cancel there are no results, at the end of
 * the time there is what was found until then. The time to read the words of the maps doesn't count, but after some
 * seconds the search goes on without them.
 */
PlaceResults find_places(
    const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop);
