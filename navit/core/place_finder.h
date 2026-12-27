#pragma once

#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/search_ranking.h"
#include "core/search_words.h"

/**
 * @file
 * @brief What find_places() finds by its name, for the readings of a text
 */

/** @brief Something that was found, before it is known whether it is shown */
struct Candidate {
    /** Only what isn't in the #row */
    FoundPlace place = {};
    const MapRow *row = nullptr; /**< `nullptr` for postcodes, coordinates and saved places */
    NamedResult named = {};
    Rank rank = {};
    int category = -1; /**< It is one of the closest places of this category, a number in a list of the search */
    bool has_numbers = false;
    /** The words of its names, the shown one is the first. To find out whether it is there twice. */
    std::vector<QStringList> names = {};
    /* another text was searched for this one, see PlaceResults::corrected_text */
    QString searched_text = {};
    bool leaves_words_out = false;
    OpenFilter open = OpenFilter::None; /**< The text asks only for the places that are open */
};
using Candidates = std::vector<Candidate>;

/** "tesco near swansea" isn't in the next town, in meters */
inline constexpr double max_distance_of_name = 15'000;
/** Something in the middle of a part of a postcode, and what is around a place in the text */
inline constexpr double max_distance_from_place = 25'000;
/** A place that is meant by "near ..." has at least this similarity. "castle hotel" isn't a hotel in Newcastle. */
inline constexpr double min_similarity_of_place = 0.8;
/** What has at least this is called like that, perhaps with an abbreviation */
inline constexpr double same_name = 0.98;
/** For a name near a place. Something worse only has the words somewhere. */
inline constexpr double min_similarity_near_place = 0.5;
/** For words that are only a part of the text. They lack a word, so they can't be that similar to all of it. */
inline constexpr double any_similarity = 0.01;
/** The pieces of a street in a town are the same one if they are that close, in meters */
inline constexpr double same_street_in_town = 1'000;
/** They are the same one if they are that close, wherever it is */
inline constexpr double same_street = 200;
/** Each word more is another question when words are left out */
inline constexpr qsizetype max_words_to_leave_out = 8;

/** @return Whether there is nothing to ask for: a single letter would find a large part of all rows */
bool is_too_short(const QueryWords &query);

/** @brief Whether a house has the number of the user, exactly or as one of several ones */
enum class NumberFit {
    No,
    /** It is only between them: 30 is on the other side of the street than 29-31. As the result of a search that is
     * good enough, the user sees the range before he chooses it. */
    OtherSide,
    OneOfSeveral,
    Exact
};
NumberFit fit_of_number(const QString &number, const QString &typed);
/** @brief The same for a number that is already in the form of normalised_house_number() */
NumberFit fit_of_normalised_number(const QString &house, const QString &typed);

/** @brief The words that are left if some of them are left out */
struct PartOfWords {
    QueryWords words;
    QStringList left_out;
};
/** @return The words from `begin` to before `end` */
PartOfWords part_of(const QueryWords &all, qsizetype begin, qsizetype end);

/** @return With the brand. It is only shown if there is no other name. */
QStringList names_of(const PlaceIndex::Row &row);
/** @param index In names_of() */
QString name_of(const PlaceIndex::Row &row, int index = 0);

/** @return The words of the names of a street, also of both parts of "Y Stryd Fawr / Great Darkgate Street". They come
 * from the map, so there can be any number of them: only the first ones count. */
std::vector<QStringList> words_of_names(const QStringList &names);
/** @brief Whether two names are the same, however they are abbreviated */
bool is_same_name(const QStringList &a, const QStringList &b, const SearchWords &words);

/** @brief Tells a place from others with the same name, like `Castle, Cardiff` */
QString context_of(const QString &district, const QString &town, const QString &county);
/** @brief Add everything that a row knows to a result. Its name, position and distance are already there. A house has
 * the row of its street, and stays a house. */
void describe_row(FoundPlace &place, const MapRow &found);

/** @brief Finds places by their names, postcodes and house numbers. All parameters have to exist as long as this. */
class PlaceFinder {
   public:
    PlaceFinder(const TextRequest &request, const SearchWords &words, PlaceQuestions &questions)
        : m_request(request), m_words(words), m_questions(questions) {}

    const SearchWords &words() const { return m_words; }
    GeoCoord center() const { return m_request.center; }

    NameMatcher matcherOf(const QueryWords &query) const { return {query, m_words}; }
    QStringList tagsOf(const QStringList &categories) const;
    /** @brief The text has these categories, but they may only be a part of a name: "cardiff castle" */
    void addCategoriesInNames(const QStringList &categories) { m_tags_in_names += tagsOf(categories); }

    /** @return Everything that has the words */
    const MapRows &rowsWith(const QueryWords &words, std::optional<PlaceIndex::Type> type = {});
    /**
     * @brief Find the streets of an address, the places of a category that have a name, or anything
     *
     * @param asked What the rows need to have
     * @param matcher For the words that they should have, that can be more
     * @param center The closer the better
     */
    Candidates named(
        const QueryReading &reading, const QueryWords &asked, const NameMatcher &matcher, const GeoCoord &center,
        double min = min_similarity);
    static void rank(Candidate &candidate, const QueryReading &reading);

    struct FoundPostcode {
        PlaceIndex::Postcode place;
        QString code;
        bool is_part = false; /**< The middle of several ones, which begin with the #code */
    };
    /** @return Nothing if the text has none, or if no map has it or one that begins like it */
    std::optional<FoundPostcode> postcodeOf(const QueryReading &reading);
    /** The next town has the same streets and shops, perhaps even with the number. But the postcode says which one is
     * meant. If there is nothing close to it, the postcode itself is a better result. */
    static Candidates near(const std::optional<FoundPostcode> &postcode, const QueryReading &reading, Candidates found);

    bool isSameName(const QStringList &a, const QStringList &b) const { return is_same_name(a, b, m_words); }

    static void setHouse(FoundPlace &place, const PlaceIndex::House &house);

   private:
    const TextRequest &m_request;
    const SearchWords &m_words;
    PlaceQuestions &m_questions;
    QStringList m_tags_in_names;
    std::optional<std::pair<QueryReading::Postcode, std::optional<FoundPostcode>>> m_postcode; /**< The last one */

    /** The house itself instead of its street, if the map has it */
    void findNumbers(Candidates &streets, const QueryReading &reading, const GeoCoord &center);
};
