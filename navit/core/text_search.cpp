#include "core/text_search.h"

#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>

#include <QFileInfo>
#include <QLocale>

#include "core/countries.h"
#include "core/translations.h"

QStringList names_of_region(const RegionPackage &package, const SearchWords &words) {
    QStringList ret;
    for (const auto &[language, name] : package.names) ret += name;
    for (const QString &code : package.countries) {
        ret += code;
        if (const Country *country = find_country(code.toStdString())) {
            /* not the one of its cars: many of them are a single letter, like the end of "Hauptstraße 12 a" */
            for (const std::string_view name : {country->iso3, country->name})
                ret += QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
            ret += country->localName();
        }
        const QLocale::Territory territory = QLocale::codeToTerritory(code);
        if (territory != QLocale::AnyTerritory) {
            for (const QLocale &locale : QLocale::matchingLocales(QLocale::AnyLanguage, QLocale::AnyScript, territory))
                ret += locale.nativeTerritoryName();
        }
        ret += words.country_names.value(code);
    }
    ret.removeAll(QString());
    ret.removeDuplicates();
    return ret;
}

/** After a map couldn't be read. Its disk was too slow, or it is broken: then each search would wait again. */
static constexpr std::chrono::seconds time_between_tries{30};

VocabularyStore::VocabularyStore() { m_pool.setMaxThreadCount(2); }

VocabularyStore::~VocabularyStore() {
    clear();
    m_pool.waitForDone();
}

void VocabularyStore::keepOnly(std::span<const Map> maps) {
    const std::lock_guard lock(m_mutex);
    std::erase_if(m_entries, [&](const auto &entry) {
        const bool is_needed = std::ranges::find(maps, entry.first, &Map::id) != maps.end();
        if (!is_needed) entry.second->canceled = true;
        return !is_needed;
    });
}

void VocabularyStore::clear() { keepOnly({}); }

/* clear() may have been called after a search was canceled, then nothing must begin again. So the mutex is locked
 * before the next two look at that. */

void VocabularyStore::prepare(const Map &map, const SearchStop &stop) {
    const std::lock_guard lock(m_mutex);
    if (!stop.isCanceled()) begin(map);
}

std::shared_ptr<VocabularyStore::Entry> VocabularyStore::begin(const Map &map) {
    std::shared_ptr<Entry> &entry = m_entries[map.id()];
    if (entry && (!entry->is_read || entry->words || SearchStop::Clock::now() < entry->next_try)) return entry;
    entry = std::make_shared<Entry>();
    /* the other thread keeps the map, so it is never closed by the one of the user interface */
    m_pool.start([this, map, entry] {
        std::shared_ptr<const Vocabulary> words;
        if (!entry->canceled) words = Vocabulary::read(*map.driver().placeIndex(), SearchStop(&entry->canceled));
        const std::lock_guard lock(m_mutex);
        entry->words = std::move(words);
        entry->next_try = SearchStop::Clock::now() + time_between_tries;
        entry->is_read = true;
        m_changed.notify_all();
    });
    return entry;
}

std::shared_ptr<const Vocabulary> VocabularyStore::get(const Map &map, const SearchStop &stop) {
    /* nobody wakes this up when the search is canceled */
    constexpr std::chrono::milliseconds interval{5};
    std::unique_lock lock(m_mutex);
    if (stop.isCanceled()) return nullptr;
    const std::shared_ptr<Entry> entry = begin(map);
    while (!entry->is_read && !stop.isDue()) m_changed.wait_for(lock, interval);
    return entry->words;
}

std::shared_ptr<const SearchWords> TextSearch::words(std::span<const Map> maps) {
    QStringList languages = Translations::languages(), countries;
    /* the one that the program really uses is the first one */
    if (const QString language = Translations::language(); !language.isEmpty()) languages.prepend(language);
    for (const Map &map : maps) {
        if (!map.package()) continue;
        languages += map.package()->languages;
        countries += map.package()->countries;
    }
    languages.removeDuplicates();
    countries.removeDuplicates();
    const std::lock_guard lock(m_mutex);
    if (!m_words || languages != m_languages || countries != m_countries) {
        m_words = std::make_shared<SearchWords>(SearchWords::load(languages, countries));
        m_languages = languages;
        m_countries = countries;
    }
    return m_words;
}

/** @return The map where the user is, and then the closest ones. The others come after it if there isn't enough time.
 */
static std::vector<Map> sorted_by_distance(std::span<const Map> maps, const GeoCoord &center) {
    std::vector<std::pair<double, const Map *>> distances;
    for (const Map &map : maps) distances.emplace_back(map.package() ? map.package()->distanceTo(center) : 0, &map);
    std::ranges::stable_sort(distances, {}, &std::pair<double, const Map *>::first);
    std::vector<Map> ret;
    for (const auto &[distance, map] : distances) ret.push_back(*map);
    return ret;
}

template <class Result, class Find>
Result TextSearch::ask(
    std::span<const Map> all_maps, const GeoCoord &center, std::chrono::milliseconds time_limit,
    const std::atomic<bool> &canceled, Find find) {
    /* always in the same order, or the words would be loaded again when the vehicle crosses a border */
    const std::shared_ptr<const SearchWords> words = this->words(all_maps);
    const std::vector<Map> maps = sorted_by_distance(all_maps, center);
    m_vocabularies.keepOnly(maps);
    std::vector<SearchedMap> searched;
    for (const Map &map : maps) {
        const PlaceIndex *index = map.driver().placeIndex();
        if (!index) continue;
        SearchedMap &entry = searched.emplace_back(map.id(), index);
        if (const RegionPackage *package = map.package()) {
            entry.name = package->name();
            entry.package = package;
            entry.region_names = names_of_region(*package, *words);
        }
        else {
            entry.name = QFileInfo(map.options().path).fileName();
        }
        entry.vocabulary = [this, &map, &maps](const SearchStop &stop) {
            /* the others are read while this one is waited for */
            for (const Map &other : maps) {
                if (other.driver().placeIndex()) m_vocabularies.prepare(other, stop);
            }
            return m_vocabularies.get(map, stop);
        };
        index->open(SearchStop(&canceled));
    }
    std::vector<const PlaceIndex *> failed;
    for (const SearchedMap &map : searched) {
        if (map.index->failed()) failed.push_back(map.index);
    }
    const SearchStop stop(&canceled, SearchStop::Clock::now() + time_limit);
    Result ret = find(searched, *words, stop);
    /* A disk was too slow before, and works now. The first questions had no answer from it, so this isn't complete. */
    if (!std::ranges::all_of(failed, &PlaceIndex::failed)) ret = find(searched, *words, stop);
    return canceled ? Result() : ret;
}

PlaceResults TextSearch::find(
    std::span<const Map> maps, const TextRequest &request, const std::atomic<bool> &canceled) {
    const auto find = [&](const auto &searched, const SearchWords &words, const SearchStop &stop) {
        return find_places(request, searched, words, stop);
    };
    return ask<PlaceResults>(maps, request.center, request.time_limit, canceled, find);
}

StreetHouses TextSearch::findHouses(
    std::span<const Map> maps, const StreetHousesRequest &request, const std::atomic<bool> &canceled) {
    const auto find = [&](const auto &searched, const SearchWords &words, const SearchStop &stop) {
        return find_street_houses(request, searched, words, stop);
    };
    return ask<StreetHouses>(maps, request.street.position, request.time_limit, canceled, find);
}

void TextSearch::prepare(std::span<const Map> maps, const std::atomic<bool> &canceled) {
    words(maps);
    std::vector<const PlaceIndex *> indexes;
    for (const Map &map : maps) {
        if (const PlaceIndex *index = map.driver().placeIndex()) indexes.push_back(index);
    }
    /* each one has to be open before more is read of the first one */
    for (const PlaceIndex *index : indexes) {
        if (!canceled) index->open(SearchStop(&canceled));
    }
    for (const PlaceIndex *index : indexes) {
        if (!canceled) index->readAhead(SearchStop(&canceled));
    }
    /* Only then, it would be in the way of the first search. If that one comes earlier the lists are read when a text
     * has a typing error. */
    m_vocabularies.keepOnly(maps);
    for (const Map &map : maps) {
        if (map.driver().placeIndex()) m_vocabularies.prepare(map, SearchStop(&canceled));
    }
}
