#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QStringView>

#include "core/geo_coord.h"
#include "core/place_index.h"
#include "core/query_parser.h"
#include "core/search_words.h"

/**
 * @file
 * @brief Which result of a search comes first
 *
 * These functions only compare what they get. The same rows are in the same order on all platforms, no matter in which
 * order they were found. All weights are in one table at the beginning of search_ranking.cpp.
 */

/**
 * @brief Count the typing errors between two words
 *
 * A missing letter, an additional one, a wrong one, and two neighbours that are swapped are one error each. It is the
 * "optimal string alignment" distance: what was swapped isn't changed once more.
 *
 * The time grows with the length of the words and the limit, not with the product of the lengths.
 *
 * @param limit What is worse doesn't matter
 * @param b_may_continue `a` is only the beginning of a word, so what `b` has behind that is no error
 * @return At most `limit` + 1
 */
int edit_distance(QStringView a, QStringView b, int limit, bool b_may_continue = false);

/** @return How many errors a word may have to be taken for another one. None for a short one, and for one with a
 * number: the A4067 is another road than the A4068. */
int allowed_errors(QStringView word);

/** @return Which letters a word has, each one is a bit. Words with too many different ones can't be similar, and this
 * is faster than edit_distance(): a wrong letter changes two bits. */
quint32 letters_of(QStringView word);

/**
 * @brief How much worse a result is because of the errors in a word
 *
 * @param errors At least 1
 * @param has_first_letter Few people get that one wrong
 * @param is_unfinished The word was only typed until there, so nobody knows what follows
 * @return For score_with_errors(), the ones of several words can be added
 */
double error_penalty(int errors, bool has_first_letter, bool is_unfinished);
/** @return The score of a result that was found for the corrected text */
int score_with_errors(int score, double penalty);

/** @brief How well the names of a place fit to what was searched for */
struct NameMatch {
    /** From 0 to 1, which is a name with exactly these words */
    double similarity = 0;
    /** The best one of the names, the first one if several are as good. -1 if there is none. */
    int name = -1;
    /** Each word was found, in this name or in the ones of its towns. Small words don't count. */
    bool has_all_words = false;
    /** The same, but without the names of the towns */
    bool is_all_in_name = false;
};

/** @brief Compares the words of a user with names. Make one for all rows of a question, any thread can use it. */
class NameMatcher {
   public:
    /** @param words Has to exist as long as this */
    NameMatcher(const QueryWords &query, const SearchWords &words);

    /**
     * @param names As in the map: PlaceIndex::Row::names, and the brand
     * @param context PlaceIndex::Row::context. A place that only has the words there doesn't fit.
     */
    NameMatch match(const QStringList &names, const QStringList &context = {}) const;

   private:
    /** Something that a name can have for a word */
    struct Spelling {
        QStringList words;
        double similarity;
        bool is_open;
    };
    struct Word {
        QString text;
        quint32 letters = 0; /**< See letters_of() */
        std::vector<Spelling> spellings = {};
        QStringList joined = {}; /**< With the next word, the next two and so on */
        double weight = 0;
        int errors = 0;
        bool is_small = false;
        bool is_open = false;
    };

    const SearchWords &m_words;
    std::vector<Word> m_query;
    QString m_joined;

    double similarity(const Word &word, const QString &other) const;
    /**
     * @brief Compare one name, #NameMatch::name is always 0
     *
     * @param towns For each word of the query how similar it is to one of the names of the towns
     */
    NameMatch matchName(const QStringList &name, const std::vector<double> &towns) const;
};

/** @brief Something that was found by its name, for score_of() */
struct NamedResult {
    NameMatch match;
    PlaceIndex::Type type = PlaceIndex::Type::Place;
    QString tag; /**< PlaceIndex::Row::tag */
    /** In meters, from the vehicle. If the results were searched for around the place or postcode in the text, it is
     * the one from there. */
    std::optional<double> distance;
    enum class Number {
        NotAsked, /**< There is none in the text */
        Found,
        Missing, /**< Only the street was found */
    };
    Number number = Number::NotAsked;
    /** The text has a category with other words that aren't sure to be a place, and this is one of the category:
     * "cardiff castle" is a castle. For the readings of the kind `Name`. */
    bool is_of_category = false;
    /** The user has saved the place, or was there: it is more likely than one that he never needed */
    bool is_saved = false;
};

/* The scores can be compared with each other, also if they are for different readings of a text. A higher one is
 * better. They have no unit. */

/** @param reading A `Name` or an `Address`. Also a `Category`, if the words of its place are the name of a result of
 * this category: "shell garage". */
int score_of(const QueryReading &reading, const NamedResult &result);
/** @brief Whether people know the name of such a place far around: a town, a mountain or a castle, but not a hamlet, a
 * street or a car park */
bool is_well_known(PlaceIndex::Type type, const QString &tag);
/** @brief One of the places with the name in a reading, for score_in_category() */
struct PlaceOfReading {
    int number = 0; /**< From 0 on, the best one first */
    /** "station road" isn't a station near a street called "Road Lane" */
    bool is_town = true;
    /** NameMatch::similarity. "castle inn" isn't a castle near New Inn. */
    double similarity = 1;
};
/**
 * @brief The score of a place of a category that was found around a position
 *
 * @param position In the list of the closest ones, from 0 on
 * @param around Not needed if it isn't around a place with a name
 */
int score_in_category(const QueryReading &reading, int position, const PlaceOfReading &around = {});
/** @brief The score of a postcode, or of a house that was found only by its number and the postcode */
int score_of_postcode(const QueryReading &reading);

/** Results with a lower similarity aren't worth to be shown */
inline constexpr double min_similarity = 0.3;

/** @brief What decides about the place of a result in the list */
struct Rank {
    int score = 0;
    /* only to have a fixed order for the same score */
    double distance = 0; /**< In meters */
    QString name;
    GeoCoord position;
    /** PlaceIndex::Row::id: some maps have the same name twice at one position, for a building and what is in it */
    qint64 id = 0;
};
/** @return Whether a result comes before another one. For sorting: `std::ranges::sort(results, comes_before,
 * &Result::rank)` */
bool comes_before(const Rank &a, const Rank &b);
