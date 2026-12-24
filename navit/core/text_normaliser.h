#pragma once

#include <QStringList>
#include <QStringView>

/**
 * @brief The version of the rules of normalised_words()
 *
 * It is the `normaliser` in the manifest of a package and in its index for the search. The words of an index with
 * another version aren't the ones that this function makes, so Navit can't search in it. It has to grow with every
 * change of a result, see tests/data/search.
 */
inline constexpr int normaliser_version = 1;

/**
 * @brief Get the words of a text in the form that is used for searching
 *
 * What the user types and the names in the index of a package go through this function, so that both have the same
 * words, no matter how they are written:
 *
 *  -# Compatible letters are the same, there are only small letters and no accents: `Łódź` is `lodz`, `Weiß` is
 *     `weiss`. Letters like `ł`, that Unicode doesn't take apart, become the ones that people type instead. In Arabic
 *     and Hebrew the signs for short vowels count as accents, and all forms of alef are the same.
 *  -# Apostrophes disappear: `St David's` has the words `st` and `davids`.
 *  -# All that isn't a letter, a mark that belongs to one, or a digit separates words.
 *  -# Languages that don't separate words, like Chinese and Thai, get each pair of neighbours as a word: `東京都` has
 *     the words `東京` and `京都`.
 *
 * The result is the same on all platforms and with all versions of Qt: letters that are newer than Unicode 15.0
 * separate words like signs do. A word never has a space, a quote or another sign, and also no character for private
 * use: the index has its own words with these.
 *
 * @param text Anything, also if it isn't valid UTF-16. Only the first 1,000 characters are used.
 * @return The words in the order of the text, possibly several times the same
 */
QStringList normalised_words(QStringView text);
