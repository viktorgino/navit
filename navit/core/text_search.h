#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <span>

#include <QStringList>

#include "core/found_place.h"
#include "core/map_set.h"
#include "core/region_package.h"
#include "core/search_words.h"

/**
 * @brief What people call the region of a package and its country, for SearchedMap::region_names
 *
 * It has the names from the package in all of its languages, the ones of the country in the language of the user and in
 * the ones that are spoken there, its codes in ISO 3166, and SearchWords::country_names.
 */
QStringList names_of_region(const RegionPackage &package, const SearchWords &words);

/**
 * @brief Finds places in the maps of the user, for SearchService
 *
 * It keeps the words for the search, which are in files. They are read again if there are other languages: the user has
 * changed his one, or there are other maps.
 *
 * Everything can take long and be called by any thread, also by several ones at the same time.
 */
class TextSearch {
   public:
    /** @return Nothing if it was canceled. See find_places() */
    PlaceResults find(std::span<const Map> maps, const TextRequest &request, const std::atomic<bool> &canceled);
    /** Read everything that the first find() would have to wait for */
    void prepare(std::span<const Map> maps, const std::atomic<bool> &canceled);

    /** The words for the user and for the maps */
    std::shared_ptr<const SearchWords> words(std::span<const Map> maps);

   private:
    std::mutex m_mutex; /**< For everything below */
    QStringList m_languages;
    QStringList m_countries;
    std::shared_ptr<const SearchWords> m_words;
};
