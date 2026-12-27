#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>

#include <QStringList>
#include <QThreadPool>

#include "core/found_place.h"
#include "core/map_search.h"
#include "core/map_set.h"
#include "core/place_search.h"
#include "core/region_package.h"
#include "core/search_words.h"
#include "core/street_houses.h"
#include "core/vocabulary.h"

/**
 * @brief What people call the region of a package and its country, for SearchedMap::region_names
 *
 * It has the names from the package in all of its languages, the ones of the country in the language of the user and in
 * the ones that are spoken there, its codes in ISO 3166, and SearchWords::country_names.
 */
QStringList names_of_region(const RegionPackage &package, const SearchWords &words);

/**
 * @brief Keeps the words of the maps, to correct typing errors
 *
 * They are read by threads of its own: it takes too long for a search, and what was read must not be lost if the user
 * types on. There are two of them, so that a map on a slow disk doesn't hold up the others. All functions can be called
 * by any thread, and only get() waits.
 */
class VocabularyStore {
   public:
    VocabularyStore();
    ~VocabularyStore();

    /** @brief Forget the lists of all other maps */
    void keepOnly(std::span<const Map> maps);
    /** @brief Begin to read the list of a map, if that wasn't done yet and the caller isn't canceled */
    void prepare(const Map &map, const SearchStop &stop);
    /** @brief The same, and wait for it. If it is there already it is also returned after the end of the time.
     * @return `nullptr` if it has to stop, or if the map can't be read (now) */
    std::shared_ptr<const Vocabulary> get(const Map &map, const SearchStop &stop);
    /** @brief Forget everything. Doesn't wait for a list that is being read, that one is stopped. */
    void clear();

   private:
    /** @brief The list of one map. Its thread keeps it as well. */
    struct Entry {
        std::atomic<bool> canceled = false;
        /* for the mutex of the store */
        bool is_read = false; /**< Also if that wasn't possible */
        std::shared_ptr<const Vocabulary> words;
        SearchStop::Clock::time_point next_try; /**< If there are none */
    };
    std::mutex m_mutex; /**< For what follows */
    std::condition_variable m_changed;
    std::map<MapId, std::shared_ptr<Entry>> m_entries;
    QThreadPool m_pool; /**< The last one, so that it has stopped before the others are gone. */

    /** The mutex has to be locked */
    std::shared_ptr<Entry> begin(const Map &map);
};

/**
 * @brief Finds places in the maps of the user, for SearchService
 *
 * It keeps the words for the search, which are in files. They are read again if there are other languages: the user has
 * changed his one, or there are other maps. It also keeps the words of the maps, until release().
 *
 * Everything but release() can take long and be called by any thread, also by several ones at the same time.
 */
class TextSearch {
   public:
    /** @return Nothing if it was canceled. See find_places() */
    PlaceResults find(std::span<const Map> maps, const TextRequest &request, const std::atomic<bool> &canceled);
    /** @return Nothing if it was canceled. See find_street_houses() */
    StreetHouses findHouses(
        std::span<const Map> maps, const StreetHousesRequest &request, const std::atomic<bool> &canceled);
    /**
     * @brief Search for one step of an address, in the maps with an index and in the others
     *
     * The ones with an index are first, see find_step(). A town in their area is only searched there: they know more
     * about it, and the user would see it twice. The streets of a town and the houses of a street come from where that
     * one was found.
     *
     * @param found, progress See search_maps()
     */
    StepSummary findStep(
        std::span<const Map> maps, const SearchRequest &request, const std::function<void(SearchResult)> &found,
        const SearchProgress &progress, const std::atomic<bool> &canceled);
    /** Read everything that the first find() would have to wait for */
    void prepare(std::span<const Map> maps, const std::atomic<bool> &canceled);
    /** Forget the words of the maps, they need the most memory. This doesn't wait for anything. */
    void release() { m_vocabularies.clear(); }

    /** The words for the user and for the maps */
    std::shared_ptr<const SearchWords> words(std::span<const Map> maps);

   private:
    /**
     * @brief Open the maps, and ask them
     *
     * @param center The closest maps are asked first
     * @param find Is called with the maps, the words and the stop, and returns the result. If a disk was too slow
     * before and works now, that happens twice.
     */
    template <class Result, class Find>
    Result ask(
        std::span<const Map> maps, const GeoCoord &center, std::chrono::milliseconds time_limit,
        const std::atomic<bool> &canceled, Find find);

    std::mutex m_mutex; /**< For everything below */
    QStringList m_languages;
    QStringList m_countries;
    std::shared_ptr<const SearchWords> m_words;
    VocabularyStore m_vocabularies;
};
