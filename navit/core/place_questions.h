#pragma once

#include <deque>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/geo_coord.h"
#include "core/place_index.h"
#include "core/place_search.h"
#include "core/query_parser.h"
#include "core/search_words.h"
#include "navit_core_export.h"

/**
 * @file
 * @brief What find_places() asks the maps
 */

/** @brief What a row has to have */
struct PlaceQuestion {
    std::vector<std::vector<PlaceIndex::Word>> words; /**< See PlaceIndex::Query::words */
    /** The ones of them that are several words of the user without the spaces between them */
    QStringList joined = {};

    bool operator==(const PlaceQuestion &) const = default;
};

/**
 * @brief Make the question for rows that have all words
 *
 * It has all ways to write them, so that one question is enough, also "bridge end" for Bridgend and "coop" for Co-op.
 * How well a name really fits is decided later, by NameMatcher.
 *
 * @param exact Only the words as they were typed, and their abbreviations
 */
PlaceQuestion to_question(const QueryWords &query, const SearchWords &words, bool exact);

struct MapRow {
    const SearchedMap *map = nullptr;
    PlaceIndex::Row row;
    /** The same street in other maps, with its PlaceIndex::Row::id there. Only if they have house numbers: each map
     * only has the houses in its area and a bit more, so a street over the border has them in both. */
    std::vector<std::pair<const SearchedMap *, qint64>> doubles_with_numbers = {};

    /** Whether PlaceQuestions::houses() has something for the street */
    bool hasNumbers() const { return row.has_numbers || !doubles_with_numbers.empty(); }
};
using MapRows = std::vector<MapRow>;

/**
 * @brief Whether two rows are the same object
 *
 * A map also has what is just outside of its area, so at a border two maps have the same places. These have the same
 * number in OpenStreetMap. Streets have none: a whole street has the same position in both maps, and the pieces of a
 * longer one stay different rows with their own house numbers.
 */
bool is_double(const MapRow &a, const MapRow &b);
/** @brief Add a row, unless another map has the same object and knows more about it. That is the one with the object in
 * its area: the other one may not even have its town. The house numbers of both are still there. */
void add_row(MapRows &rows, MapRow row);

/**
 * @brief Asks all maps, and nothing more after the search has stopped
 *
 * The answers stay where they are until the end of the search. Several readings of a text often have the same words,
 * find() only asks for these once. For another center it only asks again if there was more than the maps have returned.
 *
 * The maps are asked one after the other. If it is about a position the closest ones come first, and the ones that are
 * too far away aren't asked. What several maps have is only there once, see add_row(). So that a slow one doesn't leave
 * the others without any time, a question can only take half of the time that is left. A map that is too slow isn't
 * asked again.
 */
class PlaceQuestions {
   public:
    PlaceQuestions(std::span<const SearchedMap> maps, const SearchStop &stop)
        : m_maps(maps), m_stop(stop), m_time(stop.left()), m_states(maps.size()) {}

    const SearchStop &stop() const { return m_stop; }
    /** Something else took this time, that isn't the fault of the questions */
    void addTime(SearchStop::Clock::duration time) { m_stop = m_stop.extended(time); }
    /** Whether a map had enough time for all of its answers. Otherwise something can be missing in them. */
    bool isComplete(const SearchedMap &map) const { return !stateOf(map).was_stopped; }
    /** Whether a map was so slow that the search goes on without it */
    bool isLeftOut(const SearchedMap &map) const { return stateOf(map).is_left_out; }
    /** Tell the maps whether they were fast enough, at the end of the search */
    void rateMaps() const;

    /** @return The most important rows with the words. If there are too many, also the ones that are close. */
    const MapRows &find(const PlaceQuestion &question, std::optional<PlaceIndex::Type> type, const GeoCoord &center);
    /** @return The closest ones first */
    const MapRows &nearest(const PlaceIndex::Nearest &query);
    const MapRows &streetsAround(const GeoCoord &center, double distance);

    struct StreetRows {
        MapRows rows; /**< Also what several maps have. The ones of the closest map are the first. */
        /** `false` if there are more of them nearby than an index returns */
        bool is_complete = true;
    };
    /**
     * @brief Find all rows of a street that somebody has chosen
     *
     * @param center The middle of the street. Only the maps that are at most `distance` meters away from it are asked.
     * @param town In its map all streets of this town are found, wherever they are. Can be empty.
     * @return Every row with the words that is around there. In a big town that can be too many: each Road in Cardiff
     * has the words of its Cardiff Road.
     */
    StreetRows streets(const PlaceQuestion &question, const GeoCoord &center, double distance, const PlaceRef &town);
    /** @brief Find all streets with a house around a position, whatever their names are */
    StreetRows streetsWithHouses(const GeoCoord &center, double distance);

    /**
     * @brief Find all places or streets with the words, for a list that the user looks through
     *
     * The most important ones come first. If there are more than an index returns, these are the most important ones
     * and the ones that are close.
     *
     * @param towns Only the streets that belong to one of these places. Not for `Place`.
     * @param center Of what is close, only for `Place`
     */
    StreetRows all(
        const PlaceQuestion &question, PlaceIndex::Type type, std::span<const PlaceRef> towns, const GeoCoord &center);
    /** @return A place in all maps that have it, the given one is the first. Empty if its map isn't there or can't be
     * read.
     * @param position The one of the place */
    std::vector<PlaceRef> sameIn(const PlaceRef &place, const GeoCoord &position);

    struct House {
        std::size_t street = 0; /**< Its number in the list */
        PlaceIndex::House house;
    };
    /** @return The houses of all these streets. What several maps have is there several times. */
    std::vector<House> houses(const std::vector<const MapRow *> &streets);

    /** @return The one of the map that has it in its area. A part of a code is where the most codes with it are. */
    std::optional<PlaceIndex::Postcode> postcode(const QString &code, int length);

   private:
    /* deques don't move what they have when there is more */
    struct Found {
        PlaceQuestion question;
        std::optional<PlaceIndex::Type> type;
        MapRows rows = {}; /**< The most important ones */
        /** The maps that may have more, with what to ask them for a position */
        std::vector<std::pair<const SearchedMap *, PlaceIndex::Query>> incomplete = {};
        std::deque<std::pair<GeoCoord, MapRows>> around = {}; /**< Together with the #rows */
    };
    Found &everywhere(const PlaceQuestion &question, std::optional<PlaceIndex::Type> type);
    /** @param distance How far away from the center something can be, in meters
     * @return The closest one first */
    std::vector<const SearchedMap *> mapsAround(const GeoCoord &center, double distance);

    /** @brief How fast a map was in this search */
    struct State {
        bool was_asked = false;
        bool was_stopped = false; /**< A question had not enough time */
        bool is_slow = false;     /**< That was its own fault, and not the one of all the questions before */
        bool is_left_out = false;
    };
    const State &stateOf(const SearchedMap &map) const {
        return m_states[static_cast<std::size_t>(&map - m_maps.data())];
    }
    /**
     * @brief Ask one of the #m_maps
     * @param question Gets the index and when to stop
     * @return Its answer, an empty one if there is no time for the question
     */
    template <class Question>
    std::invoke_result_t<Question, const PlaceIndex &, const SearchStop &> ask(
        const SearchedMap &map, Question question);

    const std::span<const SearchedMap> m_maps;
    SearchStop m_stop;
    const SearchStop::Clock::duration m_time; /**< For the whole search */
    std::vector<State> m_states;              /**< In the order of the #m_maps */
    std::deque<Found> m_found;
    std::deque<MapRows> m_around;
    /** How far away all maps are from some places, many questions are about the same one */
    std::vector<std::pair<GeoCoord, std::vector<double>>> m_distances;
};

/** @return The distance in a straight line. For what is far away it is only roughly right, but there it doesn't matter.
 */
NAVIT_CORE_EXPORT double meters_between(const GeoCoord &a, const GeoCoord &b);
