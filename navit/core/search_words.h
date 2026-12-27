#pragma once

#include <map>
#include <vector>

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include "core/item_type.h"
#include "core/place_index.h"

/** @brief A kind of place that can be searched for, like petrol stations */
struct SearchCategory {
    QString id;                  /**< Like `fuel` */
    QStringList tags;            /**< Of OpenStreetMap, like `amenity=fuel`. For maps with an index, see PlaceIndex */
    std::vector<ItemType> items; /**< For the other maps. Can be empty: not every kind of place has a type. */
    /** Who looks for one needs it at once, like petrol. So the ones that are closed now come last in a list. Not for a
     * museum: somebody may plan to go there tomorrow, and wonders why the closest one isn't there. */
    bool open_first = false;
};

/** @brief How the postcodes of a country look, both patterns also match small letters */
struct PostcodePattern {
    QString country; /**< ISO 3166-1 alpha 2 */
    /** Finds a postcode in a text. Its groups are the parts of it, without a space they are the code in the index. */
    QRegularExpression whole;
    /** Matches a text that is only the first part and perhaps the beginning of the second one, for example `CF10 1`.
     * Never matches if the country has no such parts. */
    QRegularExpression part;
    /** Number of characters after the first group. So `SA1` has all codes that begin with it and have six characters,
     * and not the ones of `SA10`. */
    int rest = 0;
};

/**
 * @brief The words with a special meaning for the search: abbreviations, categories, "near" and so on
 *
 * They are in the files `search/<language>.json`. The categories and postcodes, which are the same for all languages,
 * are in `search/common.json`. See docs/configuration/search.rst.
 *
 * All words are in the form of normalised_words(). A phrase of several words has a space between them.
 *
 * Nothing changes it after it was loaded, so several threads can use it.
 */
struct SearchWords {
    /**
     * @brief Read the files, not for the thread of the GUI
     *
     * What can't be used is logged and left out, everything else works.
     *
     * @param languages Like `cy` or `de_CH`: the ones of the user and of the maps, best first. English is always added.
     * It is normal that there is no file for a language.
     * @param countries The ones of the maps, for the postcodes. ISO 3166-1 alpha 2.
     * @param folder Where the files are, by default the folder `search` beside the configuration
     */
    static SearchWords load(
        const QStringList &languages, const QStringList &countries = {}, const QString &folder = QString());

    /** The ones that were found, without the country */
    QStringList languages;
    /** The one of the user, without the country. Also if there is no file for it. */
    QString first_language;

    /** The most useful ones for a driver are the first */
    std::vector<SearchCategory> categories;
    /** What the categories are called: a phrase with the ids of the ones that it means, `garage` has two. It is sorted,
     * so that phrases can be found by their beginning. */
    std::map<QString, QStringList> category_phrases;
    /** Another name for a category, for example its translated title. In any form. */
    void addCategoryPhrase(const QString &id, const QString &phrase);
    /** @return `nullptr` if there is no such category */
    const SearchCategory *category(const QString &id) const;
    /** @brief What to look for in a map with an index instead of the items of a type in the other maps
     * @return The tags of the category with this type, or the one of them that has the fewest others. Empty if there is
     * none. */
    QStringList tagsOf(ItemType type) const;

    QSet<QString> small_words; /**< Can be left out if there are others: "the", "of" */
    QSet<QString> near;        /**< Between what is searched for and a place */
    QSet<QString> near_me;     /**< Instead of a place: around the vehicle or the map */
    QSet<QString> open_now;
    QSet<QString> always_open;
    /** Beside a category they make it the name of a street: the "Station Road" isn't a station */
    QSet<QString> streets;
    QSet<QString> units; /**< The number behind such a word isn't the one of the house: "flat 2, 14 High Street" */

    std::vector<PostcodePattern> postcodes;

    /** How people call the countries besides their real names, by ISO 3166-1 alpha 2: "UK" and "Great Britain" */
    QHash<QString, QStringList> country_names;

    /**
     * @brief What else the index can have for a word of the user: `st` can be `street` or `saint`, and the other way
     * round
     *
     * @param open The user may still type this word. Then only what was typed may go on, also with other letters:
     * `muench` can become `munchen`. Abbreviations and what they mean are whole words, otherwise `south` would find
     * everything that begins with `s`.
     * @return The word itself is the first one
     */
    std::vector<PlaceIndex::Word> alternatives(const QString &word, bool open = false) const;

    /** For alternatives() */
    QHash<QString, QStringList> abbreviations;        /**< In both directions */
    std::vector<std::pair<QString, QString>> endings; /**< Short and long: `hauptstr` is `hauptstrasse` */
    std::vector<std::pair<QString, QString>> letters; /**< `muenchen` is `münchen`, which is `munchen` in the index */
};
