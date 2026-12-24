#pragma once

#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include <QSet>
#include <QString>
#include <QStringList>

#include "core/place_index.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/search_words.h"
#include "core/vocabulary.h"

/** @brief A text without its typing errors, as far as somebody can tell */
struct CorrectedText {
    QString text;       /**< Only the wrong words are different from the one of the user */
    double penalty = 0; /**< For the errors, a part of the score of a result. See error_penalty() */
};

/**
 * @brief Finds out what the words of the user could be if some have typing errors
 *
 * It has no idea which one of the similar words was meant. So it makes a question for the maps that has all of them. A
 * row that is found tells which ones belong together: nothing in Wales has the words "cardigan" and "castel", so
 * "cardif castel" is Cardiff Castle.
 *
 * What has a digit is never changed or taken apart, that is the number of a house or a postcode. Neither is a word with
 * up to three letters: nearly all of these are similar to another one.
 */
class Spelling {
   public:
    /**
     * The parameters have to exist as long as this.
     *
     * @param lists All words of all maps. A word that only one of them has isn't an error.
     * @param stop Then there are no more changes. Comparing the words of a large map can take long on a slow computer.
     */
    Spelling(
        const std::vector<std::shared_ptr<const Vocabulary>> &lists, const SearchWords &words, const SearchStop &stop);

    enum class Which {
        Rare,    /**< Only a word that nearly no row has, although one with a single error is frequent: this can be an
                    error in the map, but also just a rare name */
        Unknown, /**< The words that are in no map, or nearly in none: the maps have typing errors as well */
        All      /**< Also a word that is somewhere, but not together with the others: "conway castle" */
    };

    /** @brief Other words for some of the user */
    struct Change {
        qsizetype begin = 0, count = 1; /**< The words of the user */
        QStringList words;              /**< Several ones if they belong apart */
        bool is_open = false;           /**< The last one of them may still go on */
        bool is_longer = false;         /**< Only the beginning was typed until now, so nobody knows what follows */
        bool is_one_name = false;       /**< A name needs the #words beside each other, see Spelling::changesFor() */
        double penalty = 0;
        int rows = 0; /**< How many rows have the rarest one of the #words */
    };
    struct Question {
        PlaceQuestion question; /**< Asks for the words as they were typed, and for all changes of them */
        PlaceQuestion typed;    /**< Without the changes */
        std::vector<Change> changes;
    };
    /** @return Nothing if there is nothing to change */
    std::optional<Question> question(const QueryWords &query, Which which) const;

    /**
     * @return The changes that make a row fit, with few errors. Nothing if it needs none, or doesn't fit.
     *
     * Nearly each word can be read as two others with an error or a short part. That only counts if they are beside
     * each other in one name of the row: "portsmouth" isn't the Southville Road in Port Talbot.
     */
    std::vector<Change> changesFor(const Question &question, const QueryWords &query, const PlaceIndex::Row &row) const;
    /**
     * @return The most likely change for each word that is in no map. A word that isn't similar to anything stays.
     *
     * Nothing in the maps tells whether these are right. So a word is never taken apart and never made longer:
     * "belfast" would be "bell" and "fast", and then one of these would be left out.
     */
    std::vector<Change> mostLikely(const QueryWords &query) const;

    static QueryWords apply(const QueryWords &query, const std::vector<Change> &changes);
    /**
     * @param text The one of the user, the words of the query are only a part of it
     * @param row The spelling is taken from its names, for the accents that the index doesn't have. Can be `nullptr`.
     */
    static CorrectedText apply(
        const QString &text, const QueryWords &query, const std::vector<Change> &changes, const PlaceIndex::Row *row);

   private:
    const std::vector<std::shared_ptr<const Vocabulary>> &m_lists;
    const SearchWords &m_words;
    const SearchStop &m_stop;
    QSet<QString> m_special;    /**< "near", "open now": they aren't in the names, but the user means them */
    QSet<QString> m_categories; /**< The words of all categories */

    /** @param is_open It can also be the beginning of one */
    bool isSpecial(const QString &word, bool is_open) const;
    Vocabulary::Count count(const QString &word) const;
    bool isKnown(const QString &word) const;
    /** What was typed until now is right */
    bool isBeginning(const QString &word) const;
    const std::vector<Vocabulary::Similar> &similar(
        const QString &word, int errors, bool is_open, std::size_t limit) const;
    void addChanges(std::vector<Change> &changes, const QueryWords &query, qsizetype i, Which which) const;

    /** The answers of similar(), the readings of a text have the same words */
    mutable std::map<std::tuple<QString, int, bool, std::size_t>, std::vector<Vocabulary::Similar>> m_similar;
};
