#pragma once

#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QStringView>

#include "core/geo_coord.h"
#include "core/search_words.h"

/** @brief Words that a name has to have, in the form of normalised_words() */
struct QueryWords {
    QStringList words;
    /** The user may still type the last one, so it can be the beginning of a longer word. For
     * SearchWords::alternatives(). */
    bool last_is_open = false;

    bool isEmpty() const { return words.isEmpty(); }
    bool operator==(const QueryWords &) const = default;
};

/**
 * @brief One thing that a text can mean
 *
 * Only a map can tell whether there is such a place, so a text can have several readings: "castle hotel" is a hotel
 * with this name, or the hotels around a castle.
 */
struct QueryReading {
    enum class Kind {
        Coordinates, /**< The #position is the result */
        Postcode,    /**< The #postcode is the result. The #name is the rest of the text, usually its town. */
        Address,     /**< The house with the #house_number in a street with this #name. If there is no name it is one
                        with the #postcode. */
        Category,    /**< The closest places of the #categories, around the #postcode or the #place if there is one */
        Name,        /**< Any town, street or point of interest with this #name */
    };
    /** @brief A code as in PlaceIndex::postcode() */
    struct Postcode {
        QString code;
        int length = 0; /**< It is only a part if the #code is shorter */

        bool operator==(const Postcode &) const = default;
    };

    Kind kind = Kind::Name;
    QueryWords name = {};
    /**
     * The name of the place to search around. Together with a #name, "tesco near swansea", a result can also have the
     * words of both, because most places know their town. It can also be a kind of place: "parking near train station".
     *
     * If a category also has a #postcode, that is where to search. These words are then only the town, or what the
     * places are called.
     */
    QueryWords place = {};
    /** There is a word like "near" before the #place, or the text is only a category. Otherwise it can also be what the
     * places of a category are called: "shell garage", "castle hotel". */
    bool place_is_sure = false;
    /** The ids of SearchCategory. They all mean the same phrase, the most useful one is the first. */
    QStringList categories = {};
    QString house_number = {}; /**< Small letters without spaces: `12`, `12a` or `12-14` */
    /** With a #name or with #categories: where to search for them. If the map doesn't have it, the reading means
     * nothing. */
    std::optional<Postcode> postcode = {};
    std::optional<GeoCoord> position = {};
    QString position_name = {}; /**< What a link calls the place at the #position, see LinkedPlace::name */
    /** It is the destination of the route in a link, and the rest of it isn't used */
    bool from_route = false;
    /* only the places that are open */
    bool open_now = false;
    bool always_open = false;
    /** Of a category: a name with these words is more likely, like for "station road" or "the fuel station". Of a part
     * of a postcode, also with a category: it is more likely the number of a road, like "M4". */
    bool is_unlikely = false;
    /** The category was found with a typing error. A name that has exactly the words of the text is better: "car parts"
     * isn't always a car park. */
    bool is_corrected = false;
    /** The reading ignores a part of the text, like "flat 2", or all but the first line of an address. A result that
     * has all of it is better. */
    bool leaves_words_out = false;
    /** The same, but it is only the first line of an address. The rest had the town, so it can be anywhere. */
    bool is_first_line = false;

    bool operator==(const QueryReading &) const = default;
};

/**
 * @brief Find out what a text of the user can mean
 *
 * It only looks at the text, so it is fast enough to be called for each letter. Nothing is written to the log.
 *
 * If the readings are the same as before, the search would find the same.
 *
 * @param text Anything. Only the beginning of a long text counts, up to 1,000 characters and 32 words.
 * @return The most likely reading first, at most about 12. Except for coordinates and links there is always one of the
 * kind `Name` with all words of the text. Nothing if there are no words, or for a link that only its website
 * understands.
 */
std::vector<QueryReading> parse_query(QStringView text, const SearchWords &words);

/** @return Whether it is between the lines of an address. That is a line break, or a comma of any script. */
bool is_between_lines(QChar c);

/** @return The number of a house as in QueryReading::house_number: small letters without spaces. Arabic and Indian
 * digits become the ones that a computer reads. */
QString normalised_house_number(const QString &text);
