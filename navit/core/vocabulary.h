#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringView>

#include "core/place_index.h"

/**
 * @brief All words of a PlaceIndex, to find the ones that are similar to a word with a typing error
 *
 * Nothing changes it after it was read, so several threads can use it. It doesn't need the index any more.
 *
 * It is a plain list. Which letters a word has is compared first, that leaves so few words that a real comparison with
 * each of them takes less time than any index would. For Wales it has 33,000 words and needs 0.8 MB.
 */
class Vocabulary {
   public:
    /**
     * Files come from strangers, so there is a limit. If there are more words, the ones that only a few rows have are
     * left out: most of them are never searched for, and the search treats a rare word like one that isn't there.
     */
    struct Limits {
        std::size_t words = 500'000;
        std::size_t bytes = 5'000'000;
    };
    /** The beginnings of so many words are similar to anything with two errors: "aberdeen" isn't Aberpennar */
    static constexpr int max_errors_of_beginning = 1;
    /** Nobody types a longer word with an error, and most names with one are made of several ones */
    static constexpr qsizetype max_letters = 40;

    /**
     * @brief Read all words, this takes long
     * @return `nullptr` if it was stopped, or if the index can't be read
     */
    static std::shared_ptr<const Vocabulary> read(const PlaceIndex &index, const SearchStop &stop);
    static std::shared_ptr<const Vocabulary> read(
        const PlaceIndex &index, const SearchStop &stop, const Limits &limits);

    /** @brief Whether a word is there, and how often */
    struct Count {
        int whole = 0;     /**< Number of rows that have the word */
        int beginning = 0; /**< At least so many rows have a word that is longer and begins with it */
    };
    /** @param enough Stop counting the beginnings from this number on, there can be a lot of them */
    Count count(QStringView word, int enough) const;

    struct Similar {
        QString word;
        int errors = 0;                /**< See edit_distance() */
        bool has_first_letter = false; /**< The first letter is right. Few people get that one wrong. */
        bool is_longer = false;        /**< Only its beginning is similar */
        int rows = 0;

        bool operator==(const Similar &) const = default;
    };
    /**
     * @brief Find the words that somebody could have meant. The word itself isn't one of them.
     *
     * @param errors At most so many, see allowed_errors()
     * @param is_open The word can also be the beginning of a longer one, with #max_errors_of_beginning
     * @param limit The best ones: with few errors, the right first letter, and then the ones that most rows have
     */
    std::vector<Similar> similar(QStringView word, int errors, bool is_open, std::size_t limit) const;

    std::size_t size() const { return m_entries.size(); }
    /** @return How much memory it needs, in bytes */
    std::size_t memory() const;

   private:
    struct Entry {
        quint32 letters = 0; /**< See letters_of() */
        quint32 begin = 0;   /**< In #m_text */
        qint32 rows = 0;
        quint8 bytes = 0;
        quint8 size = 0; /**< In UTF-16 */
    };
    std::vector<Entry> m_entries; /**< In the order of their UTF-8 */
    QByteArray m_text;            /**< UTF-8, half the size of UTF-16 for most languages */

    QByteArrayView textOf(const Entry &entry) const {
        return QByteArrayView(m_text).sliced(static_cast<qsizetype>(entry.begin), entry.bytes);
    }
    void add(QStringView word, int rows);
    /** Leave out the rarest words until there is room again
     * @return What is rarer than this has to be left out from now on */
    int shrink(const Limits &limits);
};
