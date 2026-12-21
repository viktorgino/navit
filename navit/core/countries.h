#pragma once

#include <span>
#include <string_view>
#include <vector>

#include <QString>

/** @brief A country with its codes, an empty text means that there is none */
struct Country {
    int id;           /**< ISO 3166-1 numeric, which is used by the maps */
    const char *car;  /**< International vehicle registration code */
    const char *iso2; /**< ISO 3166-1 alpha 2 */
    const char *iso3; /**< ISO 3166-1 alpha 3 */
    const char *name; /**< In English */

    /** In the language of the user */
    QString localName() const;
};

std::span<const Country> countries();
/** @return `nullptr` if there is no such country */
const Country *find_country(int id);
/** @param code ISO 3166-1 alpha 2 */
const Country *find_country(std::string_view code);
/**
 * @brief Get the countries with a name or code
 *
 * @param partial The text may be just the beginning of a word
 */
std::vector<const Country *> search_countries(const QString &text, bool partial);
