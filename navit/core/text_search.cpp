#include "core/text_search.h"

#include <algorithm>
#include <vector>

#include <QFileInfo>
#include <QLocale>

#include "core/countries.h"
#include "core/place_search.h"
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

PlaceResults TextSearch::find(
    std::span<const Map> maps, const TextRequest &request, const std::atomic<bool> &canceled) {
    const std::shared_ptr<const SearchWords> words = this->words(maps);
    std::vector<SearchedMap> searched;
    for (const Map &map : maps) {
        const PlaceIndex *index = map.driver().placeIndex();
        if (!index) continue;
        SearchedMap &entry = searched.emplace_back(map.id(), index);
        if (const RegionPackage *package = map.package()) {
            entry.name = package->name();
            entry.region_names = names_of_region(*package, *words);
        }
        else {
            entry.name = QFileInfo(map.options().path).fileName();
        }
        index->open(SearchStop(&canceled));
    }
    std::vector<const PlaceIndex *> failed;
    for (const SearchedMap &map : searched) {
        if (map.index->failed()) failed.push_back(map.index);
    }
    const SearchStop stop(&canceled, SearchStop::Clock::now() + request.time_limit);
    PlaceResults ret = find_places(request, searched, *words, stop);
    /* A disk was too slow before, and works now. The first questions had no answer from it, so this isn't complete. */
    if (!std::ranges::all_of(failed, &PlaceIndex::failed)) ret = find_places(request, searched, *words, stop);
    return canceled ? PlaceResults() : ret;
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
}
