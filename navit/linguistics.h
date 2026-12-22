#pragma once

#include <optional>
#include <string>
#include <string_view>

/** @file Compares names, all texts are encoded in UTF-8 */

inline constexpr std::string_view LINGUISTICS_WORD_SEPARATORS_ASCII = " -/()'`";

/** How linguistics_compare() compares, can be combined */
enum linguistics_cmp_mode {
    linguistics_cmp_expand = 1,  /**< Also with plain letters instead of the special ones, like umlauts */
    linguistics_cmp_partial = 2, /**< The name can be longer than the text that is searched for */
    linguistics_cmp_words = 4,   /**< The text can begin with any word of the name */
};

/** Prepare a text for a comparison that ignores the case */
std::string linguistics_casefold(std::string_view text);

/**
 * @brief Compare a name with a text that is searched for
 *
 * @param search A result of linguistics_casefold()
 * @param mode See linguistics_cmp_mode
 * @return 0 if they are the same, negative if the name is sorted before the text
 */
int linguistics_compare(std::string_view name, std::string_view search, int mode);

/**
 * @brief Find out whether two names mean the same street
 *
 * House numbers have the name of their street, but often without its direction, like "Alamo Place" for "East Alamo
 * Place". Other additional words mean another street, like "Alte Hauptstraße" and "Hauptstraße".
 *
 * @return Whether the names are the same, except for directions, the case, special characters and the word separators
 */
bool linguistics_name_match(std::string_view name1, std::string_view name2);

/**
 * @brief Replace special letters (like umlauts) with plain ones
 *
 * @param mode 1: with a single letter, 2: with several letters if that is common, like "ae" for "ä"
 * @return Nothing if there is nothing to replace
 */
std::optional<std::string> linguistics_expand_special(std::string_view text, int mode);
