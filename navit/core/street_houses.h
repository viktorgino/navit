#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/place_index.h"
#include "core/place_search.h"
#include "core/search_words.h"

/**
 * @file
 * @brief All house numbers of a street that was found, and which of them the user means
 */

/** No street goes on so far on the other side of a border, in meters */
inline constexpr double max_distance_of_map = 5'000;

/** @brief The street that somebody wants to see the numbers of */
struct StreetHousesRequest {
    /** One of the results of find_places(). If its map isn't there any more, the same street is looked for in the
     * others by its name and position. */
    FoundPlace street;
    /** The regions nearby whose maps can't even be asked, see MapCollection::regionsWithoutSearch() and
     * #max_distance_of_map */
    QStringList failed_regions = {};
    /** With the time to open the files on a slow disk */
    std::chrono::milliseconds time_limit{3000};
};

/** @brief The houses of a street */
struct StreetHouses {
    struct House {
        QString number; /**< As in the map, also `14-16` or `Flat 1;Flat 2` */
        /** To compare it, see normalised_house_number() */
        QString key;
        /** Only for a name and the like, which doesn't begin with a digit: its words, with a space before each of them.
         * They come from the map, so they can be the same as the ones of another house. */
        QString words;
        /** Tells it from another house of the list with the same number that is somewhere else: its postcode or
         * district. Empty if there is no such house, or if nobody can tell them apart. */
        QString hint;
        QString postcode;
        GeoCoord position;
        bool estimated = false; /**< Only its neighbours are known */
        std::size_t street = 0; /**< Which one of the #streets it belongs to */

        bool isNumber() const { return words.isEmpty(); }
        bool operator==(const House &) const = default;
    };

    /** In their order: 1, 2, 2a, 10, 10-12, and then the ones that are texts and not numbers */
    std::vector<House> houses;
    /** The pieces of the street, each one with its own district. There can also be some without houses. */
    std::vector<FoundPlace> streets;
    /** Whether a map has the street. If not, nobody knows anything about its #houses. */
    bool is_known = false;
    /** `false` if something can be missing: a map #failed, there was no time, there are too many streets around, or no
     * map has the street. Then a number that isn't in the list can be there nevertheless. */
    bool is_complete = false;
    QStringList failed; /**< The regions nearby that can't be read (now) */

    /** @return The house as if somebody had typed its address */
    FoundPlace placeOf(const House &house) const;
    bool operator==(const StreetHouses &) const = default;
};

/**
 * @brief Read all numbers of a street
 *
 * A street often has several rows in the index, for example one for each district, and the numbers go on from one to
 * the next. At a border each map has the ones on its side. So all rows with this name (however it is abbreviated) count
 * that are close to each other, from one to the next: in a town their middles are up to 1 km apart, or their houses up
 * to 300 m. In another town it is another street, unless both have the same middle.
 *
 * What is there twice, because it is in two rows or two maps, or because a building and its entrance have the same
 * number, is there once. A house that the map really has is better than an estimated one.
 *
 * The other rows need the name that the user has chosen, or the one on the signs of his street. Another name isn't
 * enough: streets that are beside each other can share one, for example the older name of both. If a row only has the
 * name in another language on its signs, its houses keep that one.
 *
 * It reads from the disk, see SearchService::findHouses().
 */
StreetHouses find_street_houses(
    const StreetHousesRequest &request, std::span<const SearchedMap> maps, const SearchWords &words,
    const SearchStop &stop);

/** @brief What the user has typed to find a house in the list. It is fast enough for each letter. */
class HouseFilter {
   public:
    /** @param typed Anything. Nothing at all fits to every house. */
    explicit HouseFilter(const QString &typed);

    bool isEmpty() const { return m_key.isEmpty(); }
    /** @return Whether the house can be the one: `12` can become 12, 12a or 120, and is also in 10-14 */
    bool matches(const StreetHouses::House &house) const;
    /** @return Whether it is what was typed, and not only the beginning of it. 10-14 is also the number 12, but not 13:
     * that one is on the other side of the street. */
    bool isMeant(const StreetHouses::House &house) const;
    /** @return Whether it is only this number, and not 10-14 */
    bool isExactly(const StreetHouses::House &house) const;
    /**
     * @brief Find the house to go to if the map doesn't have the number
     *
     * @return The one with the closest number on the same side of the street, which is where the numbers are even or
     * odd as well. If there is none, the closest one on the other side. Nothing if none is close or if no number was
     * typed.
     */
    std::optional<std::size_t> closest(std::span<const StreetHouses::House> houses) const;

   private:
    QString m_key;
    QString m_words;
};
