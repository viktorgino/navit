#include "core/place_search.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/opening_texts.h"
#include "core/place_details.h"
#include "core/place_finder.h"
#include "core/place_questions.h"
#include "core/place_texts.h"
#include "core/query_parser.h"
#include "core/region_package.h"
#include "core/search_ranking.h"
#include "core/shop_search.h"
#include "core/spelling.h"
#include "core/text_normaliser.h"

namespace {

using Row = PlaceIndex::Row;
using Type = PlaceIndex::Type;
using Kind = QueryReading::Kind;

/* in meters */
/** How far the places of a category may be away from the vehicle */
constexpr double max_distance_of_category = 60'000;
/** The houses with a postcode, around its middle */
constexpr double max_distance_of_postcode = 500;
/** The entrances of a shop, or its building and what is in it. Also a favourite that somebody has put on it. */
constexpr double same_poi = 60;
/** A favourite that was made from a result. Its position went through the one of the map, which is in whole meters. */
constexpr double same_position = 3;

/** The other places of a category are in its own list, see PlaceResults::category */
constexpr std::size_t max_of_category = 20;
/** The same if the text asks for the open ones: in the evening most of the closest ones can be closed */
constexpr std::size_t max_to_find_open = 100;
constexpr std::size_t max_saved = 2;
/** Other texts that the user could have meant */
constexpr std::size_t max_corrections = 3;
/** If a text has less results, and none of them is called like this, it can be an error in the map */
constexpr std::size_t max_rare_results = 5;
/** A place that has at least this is called nearly like the text: not "Billingham Crescent" for "billingham" */
constexpr double similar_name = 0.9;
/** To wait for the words of the maps. That is only needed once, and nobody likes to see the wrong places instead. */
constexpr std::chrono::seconds max_time_for_vocabulary{3};
#pragma region Texts

/** @brief The end of a text, from one of its words on */
struct TextEnd {
    qsizetype begin = 0;
    QStringList words;
};
/** @return The ends that have at most a number of words, the shortest one first. Never the whole text. */
std::vector<TextEnd> endsOf(QStringView text, qsizetype max_words) {
    const auto isPartOfWord = [](QChar c) { return c.isLetterOrNumber() || c.isMark() || c.isSurrogate(); };
    std::vector<TextEnd> ret;
    for (qsizetype i = text.size() - 1; i > 0; i--) {
        if (!isPartOfWord(text[i]) || isPartOfWord(text[i - 1])) continue;
        /* "d'azur" begins twice, but is only one word */
        QStringList words = normalised_words(text.sliced(i));
        if (words.size() > max_words) break;
        ret.push_back({i, std::move(words)});
    }
    return ret;
}

/** @return The text without a "near" at its end: "hotels in", "petrol station in the". The same text if there is
 * nothing before it. */
QStringView withoutNear(QStringView text, const SearchWords &words) {
    constexpr qsizetype max_phrase = 5;
    std::vector<TextEnd> ends = endsOf(text, max_phrase);
    /* the longest one: "close to" */
    for (TextEnd &end : ends | std::views::reverse) {
        while (end.words.size() > 1 && words.small_words.contains(end.words.last()) &&
               !words.near.contains(end.words.join(u' ')))
            end.words.removeLast();
        if (words.near.contains(end.words.join(u' '))) return text.first(end.begin);
    }
    return text;
}

/** @return The lines of the text from its beginning that have all of the words, as the user has written them */
QString firstLinesWith(const QString &text, const QStringList &words) {
    for (qsizetype i = 0; i < text.size(); i++) {
        if (!is_between_lines(text[i])) continue;
        const QString lines = text.first(i);
        const QStringList found = normalised_words(lines);
        if (std::ranges::all_of(words, [&](const QString &word) { return found.contains(word); }))
            return lines.simplified();
    }
    return text.simplified();
}

/** @return The text of the user without some of its words, as he has written it */
QString withoutWords(const QString &text, QStringList left_out, const SearchWords &words) {
    QStringList ret;
    for (const QString &part : text.simplified().split(u' ')) {
        QStringList rest = left_out;
        const QStringList part_words = normalised_words(part);
        const bool is_left_out = !part_words.isEmpty() && std::ranges::all_of(part_words, [&](const QString &word) {
            return rest.removeOne(word);
        });
        if (is_left_out)
            left_out = rest;
        else
            ret += part;
    }
    if (!left_out.isEmpty()) {
        /* they are written in another way, like "menai/bangor" */
        ret = normalised_words(text);
        for (const QString &word : left_out) ret.removeOne(word);
    }
    /* "parking near" */
    const auto isNear = [&](const QString &part) {
        const QString word = normalised_words(part).join(u' ');
        return words.near.contains(word) || words.small_words.contains(word);
    };
    while (ret.size() > 1 && isNear(ret.last())) ret.removeLast();
    QString shorter = ret.join(u' ');
    while (!shorter.isEmpty() && is_between_lines(shorter.back())) shorter.chop(1);
    return shorter;
}

#pragma endregion
#pragma region Search

/** @brief What a text like "restaurant open now" asks for */
OpenFilter filter_of(const QueryReading &reading) {
    return reading.always_open ? OpenFilter::Always : reading.open_now ? OpenFilter::Now : OpenFilter::None;
}

/** @brief The search for one text. For the corrected ones there are others, they share the questions. */
class Search {
   public:
    Search(
        const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words,
        PlaceQuestions &questions)
        : m_request(request), m_words(words), m_maps(maps), m_questions(questions) {}

    PlaceResults run() {
        findAllWords();
        addSavedPlaces();
        if (!m_request.exact) {
            correct();
            if (!m_has_all_words && !m_has_saved_place) findSomeWords();
        }
        m_questions.rateMaps();
        return m_questions.stop().isCanceled() ? PlaceResults() : results();
    }

   private:
    /** @brief A place that something else is searched around */
    struct Center {
        GeoCoord position;
        QString name;
        PlaceOfReading place = {};
        /** Which one of several places is meant: whether its name has all words, whether it has no others, whether it
         * is in the region of the text, whether it is well-known, and the score. Nobody looks for a car park near the
         * hamlet that is called like a mountain. */
        std::tuple<bool, bool, bool, bool, int> rank = {};
    };
    using FoundPostcode = PlaceFinder::FoundPostcode;

    const TextRequest &m_request;
    const SearchWords &m_words;
    const std::span<const SearchedMap> m_maps;
    PlaceQuestions &m_questions;
    PlaceFinder m_finder{m_request, m_words, m_questions};
    QStringView m_text = m_request.text; /**< Without the name of the region, see cutOffRegion() */
    /** The maps of the region in the text, empty if it has none or if they all have the same one: "newport, wales"
     * isn't the one in England */
    std::vector<const SearchedMap *> m_maps_of_region;

    Candidates m_found;
    std::vector<PlaceResults::Category> m_categories;
    std::vector<QueryReading> m_readings; /**< The first ones of tries() */
    bool m_has_all_words = false;         /**< Something has all words of the text */
    bool m_is_answered = false;           /**< No other reading can have a better result */
    bool m_has_saved_place = false;       /**< A favourite fits to the text, perhaps with a typing error */
    double m_similarity_of_center = 1;    /**< Of the name of the place that the first category is around */
    /** There are only places around something that has more words in its name, or other ones */
    bool m_has_vague_category = false;
    std::size_t m_named = 0;                    /**< Number of results that have all words */
    double m_similarity = 0;                    /**< Of the best one of these */
    std::optional<ShopSearch::Found> m_address; /**< The text has an address, but what is before it isn't there */
    std::optional<CorrectedText> m_likely_text; /**< With the most likely words, wherever they are */
    bool m_lacks_vocabulary = false;            /**< Typing errors couldn't be corrected */

    /* --- which readings are used */

    /** @return The readings of the text. If the first ones find nothing with all words, there can be others. */
    std::vector<std::vector<QueryReading>> tries() {
        const bool is_town = cutOffRegion();
        std::vector<QueryReading> all = parse_query(m_request.text, m_words);
        if (m_text.size() == m_request.text.size()) return {std::move(all)};
        std::vector<QueryReading> ret = parse_query(m_text, m_words);
        const auto name = std::ranges::find_if(all, [](const QueryReading &reading) {
            return reading.kind == Kind::Name && !reading.leaves_words_out && !reading.postcode;
        });
        if (is_town || (name != all.end() && isCalled(allWordsOf(*name)))) return {std::move(all), std::move(ret)};
        /* "national museum wales" */
        if (name != all.end()) ret.push_back(*name);
        return {std::move(ret)};
    }

    /** @return Whether something has exactly this name: "Caffi Cymru" isn't just any café in Wales */
    bool isCalled(const QueryWords &name) {
        const NameMatcher matcher = m_finder.matcherOf(name);
        return std::ranges::any_of(m_finder.rowsWith(name), [&](const MapRow &found) {
            const NameMatch match = matcher.match(names_of(found.row), found.row.context);
            return match.is_all_in_name && match.similarity >= same_name;
        });
    }

    /**
     * @brief Cut off the names of the region and its country at the end of #m_text, and the "in" before them
     *
     * "University of Wales" keeps it.
     *
     * @return Whether one of them is also a town. The region Berlin is a city, and "hotels in berlin" are there.
     */
    bool cutOffRegion() {
        bool is_town = false;
        /* parse_query() only reads the beginning of a longer one */
        if (m_text.size() > 1'000) return is_town;
        std::vector<std::pair<QStringList, const SearchedMap *>> names;
        std::vector<const SearchedMap *> maps;
        for (const SearchedMap &map : m_maps) maps.push_back(&map);
        qsizetype longest = 0;
        for (const SearchedMap &map : m_maps) {
            for (const QString &name : map.region_names) {
                QStringList words = normalised_words(name);
                /* "12 a" is a house number, whatever the country is called */
                if (words.size() == 1 && words.front().size() == 1) continue;
                longest = std::max(longest, words.size());
                names.emplace_back(std::move(words), &map);
            }
        }
        while (true) {
            const std::vector<TextEnd> ends = endsOf(m_text, longest);
            /* the longest one: "Great Britain" and not only "Britain" */
            const auto region = std::find_if(ends.rbegin(), ends.rend(), [&](const TextEnd &end) {
                return !end.words.isEmpty() &&
                       std::ranges::find(names, end.words, &decltype(names)::value_type::first) != names.end();
            });
            if (region == ends.rend()) return is_town;
            const QStringView shorter = withoutNear(m_text.first(region->begin), m_words);
            const QStringList before = normalised_words(shorter);
            if (before.isEmpty()) return is_town;
            /* "9 a, wales" is a house number again */
            const bool is_number =
                before.size() > 1 && before.last().size() == 1 && before[before.size() - 2][0].isDigit();
            if (m_words.small_words.contains(before.last()) && !is_number) return is_town;
            m_text = shorter;
            /* "cardiff, wales, uk": all maps are in the UK, but only one has Wales */
            std::erase_if(maps, [&](const SearchedMap *map) {
                return std::ranges::find(names, std::pair(region->words, map)) == names.end();
            });
            m_maps_of_region = maps.size() < m_maps.size() ? maps : std::vector<const SearchedMap *>();
            is_town |= townOf({region->words}).has_value();
        }
    }

    /** Find what has all words of the text, exactly as they were typed */
    void findAllWords() {
        std::vector<std::vector<QueryReading>> tries = this->tries();
        for (const std::vector<QueryReading> &readings : tries) {
            if (!m_has_all_words) answerAll(readings);
            /* "Caffi Cymru" is a name, and can be anywhere */
            if (m_has_all_words && &readings != &tries.back()) m_maps_of_region.clear();
        }
        preferRegion(0);
        m_readings = std::move(tries.front());
    }

    void answerAll(const std::vector<QueryReading> &readings) {
        for (const QueryReading &reading : readings) {
            if (!reading.place.isEmpty() && !reading.place_is_sure) m_finder.addCategoriesInNames(reading.categories);
        }
        for (const QueryReading &reading : readings) {
            if (!reading.is_first_line && isNeeded(reading)) answer(reading);
        }
        if (m_has_all_words || m_request.exact) return;
        /* the comma of coordinates isn't between lines */
        if (std::ranges::find(readings, Kind::Coordinates, &QueryReading::kind) == readings.end()) {
            /* "Costa, 53 High Street, Porthmadog" */
            m_address = ShopSearch(m_finder).behindName(m_text);
            if (m_address && m_address->address.isEmpty()) add(std::move(std::exchange(m_address, {})->places));
        }
        /* the postcode says where the address is, the town isn't needed */
        if (!m_address) answerFirstLines(readings, true);
    }

    /** The first line of an address. The rest had the town, so without a postcode it can be anywhere. */
    void answerFirstLines(const std::vector<QueryReading> &readings, bool has_postcode) {
        for (const QueryReading &reading : readings) {
            if (!reading.is_first_line || reading.postcode.has_value() != has_postcode || !isNeeded(reading)) continue;
            const std::size_t before = m_found.size();
            answer(reading);
            if (!has_postcode) setSearchedText(before, firstLinesWith(m_request.text, reading.name.words));
        }
    }

    bool isNeeded(const QueryReading &reading) const {
        if (m_questions.stop().isDue()) return false;
        if (reading.leaves_words_out && (m_has_all_words || m_request.exact)) return false;
        if (reading.is_corrected && m_request.exact) return false;
        /* was asked for already */
        if (reading.kind == Kind::Postcode) return true;
        return !m_is_answered;
    }

    /** This is what is asked for each reading, the readings are in the order of parse_query() */
    void answer(const QueryReading &reading) {
        const std::optional<FoundPostcode> postcode = m_finder.postcodeOf(reading);
        if (reading.postcode && !postcode) return;
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        const std::size_t before = m_found.size();
        switch (reading.kind) {
            case Kind::Coordinates:
                addCoordinates(reading);
                break;
            case Kind::Postcode:
                addPostcode(reading, *postcode);
                break;
            case Kind::Address:
                if (reading.name.isEmpty())
                    addHousesOf(reading, center);
                else
                    add(PlaceFinder::near(
                        postcode, reading,
                        m_finder.named(reading, reading.name, m_finder.matcherOf(reading.name), center)));
                break;
            case Kind::Category:
                answerCategory(reading, postcode);
                break;
            case Kind::Name:
                answerName(reading, postcode);
                break;
        }
        setFilter(before, reading);
    }

    /** For everything that was found from a number on */
    void setFilter(std::size_t first, const QueryReading &reading) {
        for (Candidate &candidate : m_found | std::views::drop(first)) candidate.open = filter_of(reading);
    }

    void answerName(const QueryReading &reading, const std::optional<FoundPostcode> &postcode) {
        const QueryWords all = allWordsOf(reading);
        if (is_too_short(all)) return;
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        /* most places know their town, so "tesco near swansea" is a single question */
        Candidates found =
            PlaceFinder::near(postcode, reading, m_finder.named(reading, all, m_finder.matcherOf(all), center));
        const bool is_near = std::ranges::any_of(found, [](const Candidate &candidate) {
            return candidate.named.match.has_all_words && candidate.named.match.similarity >= min_similarity_near_place;
        });
        add(std::move(found));
        if (!reading.place_is_sure) return;
        /* the word "near" isn't in a name */
        if (is_near) {
            m_is_answered = true;
            return;
        }
        const std::optional<Center> place = centerOf(reading.place, true);
        if (!place) return;
        found = m_finder.named(reading, reading.name, m_finder.matcherOf(reading.name), place->position);
        std::erase_if(found, [](const Candidate &candidate) { return candidate.rank.distance > max_distance_of_name; });
        add(std::move(found));
    }

    void answerCategory(const QueryReading &reading, const std::optional<FoundPostcode> &postcode) {
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        if (postcode || reading.place.isEmpty()) {
            addClosest(reading, {center, postcode ? postcode->place.name : QString()});
            if (!reading.place.isEmpty()) addNamesInCategory(reading, center);
            return;
        }
        const std::optional<Center> town = townOf(reading.place);
        /* "shell garage" isn't about a place. With a town the names have its words, and are found as names. */
        const bool is_name = !town && !reading.place_is_sure && addNamesInCategory(reading, center);
        if (const auto place = town || is_name ? town : centerOf(reading.place, reading.place_is_sure))
            addClosest(reading, *place);
    }

    /* --- what is found by its name */

    static QueryWords allWordsOf(const QueryReading &reading) {
        if (reading.place.isEmpty()) return reading.name;
        return {reading.name.words + reading.place.words, reading.place.last_is_open};
    }

    /** "shell garage"
     * @return Whether there is one that is really called like this */
    bool addNamesInCategory(const QueryReading &reading, const GeoCoord &center) {
        Candidates found = m_finder.named(reading, reading.place, m_finder.matcherOf(reading.place), center);
        const bool ret = std::ranges::any_of(found, [](const Candidate &candidate) {
            return candidate.named.match.similarity >= min_similarity_of_place;
        });
        add(std::move(found));
        return ret;
    }

    void add(Candidates found) {
        for (Candidate &candidate : found) {
            if (candidate.named.match.has_all_words) {
                m_has_all_words = true;
                m_named++;
                m_similarity = std::max(m_similarity, candidate.named.match.similarity);
                /* "7 trees" isn't the house in the street "High Trees" */
                m_is_answered |= candidate.named.number == NamedResult::Number::Found &&
                                 candidate.named.match.similarity >= same_name;
            }
            m_found.push_back(std::move(candidate));
        }
    }

    /** They aren't in any map */
    void addSavedPlaces() {
        const auto name = std::ranges::find(m_readings, Kind::Name, &QueryReading::kind);
        if (name == m_readings.end() || m_request.saved.isEmpty()) return;
        const NameMatcher matcher = m_finder.matcherOf(allWordsOf(*name));
        const PlaceQuestion exact = to_question(allWordsOf(*name), m_words, true);
        Candidates saved_places;
        for (qsizetype i = 0; i < m_request.saved.size(); i++) {
            const SavedPlace &saved = m_request.saved[i];
            Candidate candidate;
            candidate.named.match = matcher.match({saved.label});
            /* the rest is its address, which is no part of the name that somebody types */
            if (const auto [first, rest] = split_label(saved.label); !rest.isEmpty()) {
                const NameMatch match = matcher.match({first}, {rest});
                if (match.is_all_in_name && match.similarity > candidate.named.match.similarity)
                    candidate.named.match = match;
            }
            candidate.named.type = Type::Poi;
            candidate.named.is_saved = true;
            if (!candidate.named.match.is_all_in_name) continue;
            const bool has_words = hasWords(normalised_words(saved.label), exact);
            if (m_request.exact && !has_words) continue;
            candidate.named.distance = meters_between(m_request.center, saved.geo);
            candidate.place.kind = FoundPlace::Kind::Saved;
            candidate.place.name = saved.label;
            candidate.place.position = saved.geo;
            candidate.place.saved = static_cast<int>(i);
            PlaceFinder::rank(candidate, *name);
            saved_places.push_back(std::move(candidate));
            /* "swnasea" can also be the city, and not only "Mum Swansea" */
            m_has_all_words |= has_words;
        }
        m_has_saved_place = !saved_places.empty();
        std::ranges::stable_sort(saved_places, comes_before, &Candidate::rank);
        if (saved_places.size() > max_saved)
            saved_places.erase(saved_places.begin() + static_cast<std::ptrdiff_t>(max_saved), saved_places.end());
        std::ranges::move(saved_places, std::back_inserter(m_found));
    }

    /** The maps do the same with their rows */
    static bool hasWords(const QStringList &name, const PlaceQuestion &question) {
        const auto has = [&](const PlaceIndex::Word &wanted) {
            return std::ranges::any_of(name, [&](const QString &word) {
                return word == wanted.text || (wanted.open && word.startsWith(wanted.text));
            });
        };
        return std::ranges::all_of(
            question.words, [&](const auto &alternatives) { return std::ranges::any_of(alternatives, has); });
    }

    /* --- where a place in the text is */

    /** Whether something can be in the region of the text */
    bool isInRegion(const MapRow &found) const {
        return m_maps_of_region.empty() || std::ranges::find(m_maps_of_region, found.map) != m_maps_of_region.end();
    }

    /**
     * @brief Leave out what is like something in the region of the text, but in another one
     *
     * "newport, wales" isn't the one in England. But close to a border people often name the wrong region: the town in
     * "chester, wales" stays although there is a Chester Road in Wales.
     *
     * @param first The first one of #m_found that this is for. The results for a corrected text come from its own
     * search, which has done this.
     */
    void preferRegion(std::size_t first) {
        if (m_maps_of_region.empty()) return;
        /** Only something of the same class is a replacement: whether it is a town, and has the house number */
        const auto classOf = [](const Candidate &candidate) {
            return std::pair(candidate.named.type == Type::Place, candidate.named.number == NamedResult::Number::Found);
        };
        const auto similarityOf = [](const Candidate &candidate) {
            return std::min(candidate.named.match.similarity, same_name);
        };
        /* the closest petrol station to "chepstow, wales" can be on the other side of the border */
        const auto hasName = [](const Candidate &candidate) { return candidate.row && candidate.category < 0; };
        std::map<std::pair<bool, bool>, double> best;
        for (const Candidate &candidate : m_found | std::views::drop(first)) {
            if (!hasName(candidate) || !isInRegion(*candidate.row)) continue;
            double &similarity = best.try_emplace(classOf(candidate), 0).first->second;
            similarity = std::max(similarity, similarityOf(candidate));
        }
        const auto hasReplacement = [&](const Candidate &candidate) {
            const auto [is_town, has_number] = classOf(candidate);
            return std::ranges::any_of(best, [&](const auto &other) {
                return (other.first.first || !is_town) && (other.first.second || !has_number) &&
                       other.second >= similarityOf(candidate);
            });
        };
        const auto others = std::remove_if(
            m_found.begin() + static_cast<std::ptrdiff_t>(first), m_found.end(), [&](const Candidate &candidate) {
                return hasName(candidate) && !isInRegion(*candidate.row) && hasReplacement(candidate);
            });
        m_found.erase(others, m_found.end());
    }

    /** Take a row instead of `best` if it is more likely the place with the words of the matcher */
    void improve(std::optional<Center> &best, const MapRow &found, const NameMatcher &matcher) const {
        const Row &row = found.row;
        const NameMatch match = matcher.match(names_of(row), row.context);
        if (match.similarity < min_similarity_of_place) return;
        const NamedResult result{
            .match = match,
            .type = row.type,
            .tag = row.tag,
            .distance = meters_between(m_request.center, row.position)};
        const std::tuple rank(
            match.is_all_in_name, match.similarity >= same_name, isInRegion(found), is_well_known(row.type, row.tag),
            score_of({}, result));
        if (best && rank <= best->rank) return;
        best = Center{row.position, name_of(row, match.name), {0, row.type == Type::Place, match.similarity}, rank};
    }

    /** @return A town with exactly this name. Nothing else with it is more likely, so nothing else has to be asked. */
    std::optional<Center> townOf(const QueryWords &place) {
        static const QStringList large = {
            QStringLiteral("place=city"), QStringLiteral("place=town"), QStringLiteral("place=village"),
            QStringLiteral("place=suburb")};
        if (is_too_short(place)) return std::nullopt;
        const NameMatcher matcher = m_finder.matcherOf(place);
        std::optional<Center> ret;
        for (const MapRow &found : m_finder.rowsWith(place, Type::Place)) {
            if (large.contains(found.row.tag)) improve(ret, found, matcher);
        }
        return ret && ret->place.similarity >= same_name && std::get<0>(ret->rank) ? ret : std::nullopt;
    }

    /** @param is_sure It was behind a "near", and not only beside a category */
    std::optional<Center> centerOf(const QueryWords &place, bool is_sure) {
        if (is_sure) {
            if (const auto closest = closestOfKind(place)) return closest;
        }
        if (const auto town = townOf(place)) return town;
        if (is_too_short(place)) return std::nullopt;
        const NameMatcher matcher = m_finder.matcherOf(place);
        std::optional<Center> ret;
        /* there can be too many others with the words of a village */
        for (const MapRow &found : m_finder.rowsWith(place, Type::Place)) improve(ret, found, matcher);
        for (const MapRow &found : m_finder.rowsWith(place)) improve(ret, found, matcher);
        return ret || !is_sure ? ret : closestOfKindIn(place);
    }

    /** "parking near train station": the closest one, and not a place with this name */
    std::optional<Center> closestOfKind(const QueryWords &place) {
        QStringList words = place.words;
        words.removeIf([&](const QString &word) { return m_words.small_words.contains(word); });
        const auto phrase = m_words.category_phrases.find(words.join(u' '));
        if (phrase == m_words.category_phrases.end()) return std::nullopt;
        return closestOf(phrase->second, m_request.center, max_distance_of_category, words);
    }
    /** "parking near tenby train station": the station only has the name of the town */
    std::optional<Center> closestOfKindIn(const QueryWords &place) {
        for (const QueryReading &reading : parse_query(place.words.join(u' '), m_words)) {
            if (reading.kind != Kind::Category || reading.is_unlikely || reading.is_corrected) continue;
            const std::optional<Center> town = townOf(reading.place);
            if (!town) continue;
            if (const auto closest = closestOf(reading.categories, town->position, max_distance_of_name, place.words))
                return closest;
        }
        return std::nullopt;
    }
    /** @param words What the user calls it. Most car parks have no name, and without any it would be "near me". */
    std::optional<Center> closestOf(
        const QStringList &categories, const GeoCoord &center, double distance, const QStringList &words) {
        const MapRows &rows = m_questions.nearest(
            {.center = center, .distance = distance, .tags = m_finder.tagsOf(categories), .limit = 1});
        if (rows.empty()) return std::nullopt;
        const QString name = name_of(rows.front().row);
        return Center{rows.front().row.position, name.isEmpty() ? words.join(u' ') : name};
    }

    /* --- the other kinds of results */

    void addClosest(const QueryReading &reading, const Center &center) {
        const bool is_near_place = !reading.place.isEmpty() || reading.postcode;
        const bool is_filtered =
            filter_of(reading) != OpenFilter::None && std::ranges::any_of(m_maps, [this](const SearchedMap &map) {
                return map.package && map.index->hasHours(m_questions.stop());
            });
        const int limit = static_cast<int>(is_filtered ? max_to_find_open : std::min(max_of_category, m_request.limit));
        const MapRows &rows = m_questions.nearest(
            {.center = center.position,
             .distance = is_near_place ? max_distance_from_place : max_distance_of_category,
             .tags = m_finder.tagsOf(reading.categories),
             .limit = limit});
        if (rows.empty()) return;
        m_categories.push_back({reading.categories, center.name, center.position});
        if (m_categories.size() == 1) {
            m_similarity_of_center = center.place.similarity;
            m_has_vague_category = !reading.place_is_sure && center.place.similarity < same_name;
        }
        int position = 0;
        for (const MapRow &found : rows) {
            Candidate candidate{.row = &found, .category = static_cast<int>(m_categories.size()) - 1};
            candidate.place.name = name_of(found.row);
            candidate.place.position = found.row.position;
            candidate.named.distance = meters_between(center.position, found.row.position);
            PlaceFinder::rank(candidate, reading);
            candidate.rank.score = score_in_category(reading, position, center.place);
            /* the ones that are only there to find an open one have the order of their distance */
            position = std::min(position + 1, static_cast<int>(max_of_category) - 1);
            m_found.push_back(std::move(candidate));
        }
        if (!reading.is_unlikely && !reading.is_corrected) m_has_all_words = true;
        if (reading.place_is_sure && is_near_place && !reading.is_corrected) m_is_answered = true;
    }

    void addPostcode(const QueryReading &reading, const FoundPostcode &postcode) {
        Candidate candidate;
        candidate.place.kind = FoundPlace::Kind::Postcode;
        candidate.place.name = postcode.place.name;
        candidate.place.position = postcode.place.position;
        candidate.place.approximate = postcode.is_part;
        candidate.place.address.district = postcode.place.district;
        candidate.place.address.town = postcode.place.town;
        if (!postcode.is_part) candidate.place.address.postal = postcode.place.name;
        candidate.place.context = context_of(postcode.place.district, postcode.place.town, postcode.place.county);
        PlaceFinder::rank(candidate, reading);
        candidate.rank.score = score_of_postcode(reading);
        m_found.push_back(std::move(candidate));
        /* no name has the words of a whole one */
        if (std::cmp_equal(reading.postcode->code.size(), reading.postcode->length)) m_is_answered = true;
    }

    /** "12 CF24 1LU" */
    void addHousesOf(const QueryReading &reading, const GeoCoord &center) {
        std::vector<const MapRow *> streets;
        for (const MapRow &street : m_questions.streetsAround(center, max_distance_of_postcode))
            streets.push_back(&street);
        for (const auto &[i, house] : m_questions.houses(streets)) {
            if (QString(house.postcode).remove(u' ').compare(reading.postcode->code, Qt::CaseInsensitive) != 0 ||
                fit_of_number(house.number, reading.house_number) == NumberFit::No)
                continue;
            Candidate candidate{.row = streets[i], .has_numbers = true};
            PlaceFinder::setHouse(candidate.place, house);
            candidate.place.name = name_of(streets[i]->row);
            candidate.named.distance = meters_between(center, house.position);
            PlaceFinder::rank(candidate, reading);
            candidate.rank.score = score_of_postcode(reading);
            m_found.push_back(std::move(candidate));
            m_has_all_words = true;
        }
    }

    void addCoordinates(const QueryReading &reading) {
        Candidate candidate;
        candidate.place.kind = FoundPlace::Kind::Coordinates;
        candidate.place.position = *reading.position;
        candidate.place.name = reading.position_name;
        /* If there is something else, it is the name in a link, and this is only what the link shows around it */
        candidate.rank.position = *reading.position;
        m_found.push_back(std::move(candidate));
    }

    /* --- typing errors */

    /** @brief Another text that has something with all of its words */
    struct Correction {
        CorrectedText text;
        int score = 0; /**< Of the best row for it */
    };

    /** Search for the texts that the user could have meant */
    void correct() {
        if (m_questions.stop().isDue() || !canHaveErrors()) return;
        /* "Carmathen Close" is an error in the map. Who only types "carmathen" wants to go to Carmarthen. */
        const bool is_rare =
            m_categories.empty() && m_named > 0 && m_named < max_rare_results && m_similarity < similar_name;
        /* "conway castle" isn't about the castles around the Conway Road, if there is a Conwy Castle */
        const bool is_vague = m_named == 0 && m_has_vague_category;
        if (!is_rare && !is_vague && (m_has_all_words || !m_categories.empty())) return;
        const std::vector<std::shared_ptr<const Vocabulary>> lists = vocabularies();
        if (lists.empty()) return;
        const Spelling spelling(lists, m_words, m_questions.stop());
        if (is_rare) return addSimilarPlaces(spelling);
        const double min = is_vague ? same_name : min_similarity;
        if (findCorrected(spelling, Spelling::Which::Unknown, min)) return;

        const auto name = std::ranges::find(m_readings, Kind::Name, &QueryReading::kind);
        if (name != m_readings.end() && !is_vague) {
            const QueryWords all = allWordsOf(*name);
            if (addWhatAndWhere(*name, all)) return;
            /* The words are only together in the text: "tesco westen avenue" */
            if (const auto changes = spelling.mostLikely(all); !changes.empty()) {
                m_likely_text = Spelling::apply(m_request.text, all, changes, nullptr);
                Attempt attempt(*this, *m_likely_text);
                attempt.search->findAllWords();
                if (!attempt.search->m_has_all_words && name->kind == Kind::Name) attempt.search->addWhatAndWhere();
                if (attempt.isGood()) return take(attempt);
                if (attempt.search->m_has_all_words) m_likely_text.reset();
            }
        }
        /* If a map couldn't be asked, it can be the one that has all of the words */
        if (std::ranges::all_of(m_maps, [this](const SearchedMap &map) {
                return !map.index->failed() && !m_questions.isLeftOut(map) && m_questions.isComplete(map);
            }))
            findCorrected(spelling, Spelling::Which::All, min);
    }

    /** Numbers and short words are never corrected, then the words of the maps aren't needed */
    bool canHaveErrors() const {
        return std::ranges::any_of(m_readings, [&](const QueryReading &reading) {
            const QStringList words = allWordsOf(reading).words;
            return allowed_errors(words.join(QString())) > 0 ||
                   std::ranges::any_of(words, [](const QString &word) { return allowed_errors(word) > 0; });
        });
    }

    /** @return The lists of the maps that can be read */
    std::vector<std::shared_ptr<const Vocabulary>> vocabularies() {
        const auto start = SearchStop::Clock::now();
        const SearchStop stop = m_questions.stop().onlyCanceled().within(max_time_for_vocabulary);
        std::vector<std::shared_ptr<const Vocabulary>> ret;
        for (const SearchedMap &map : m_maps) {
            if (map.index->failed()) continue;
            if (auto words = map.vocabulary ? map.vocabulary(stop) : Vocabulary::read(*map.index, stop))
                ret.push_back(std::move(words));
            else
                m_lacks_vocabulary = true;
        }
        m_questions.addTime(SearchStop::Clock::now() - start);
        return ret;
    }

    /** @brief The search for a corrected text */
    struct Attempt {
        CorrectedText text;
        TextRequest request;
        std::unique_ptr<Search> search; /**< A class can't have itself as a member */

        Attempt(const Search &parent, CorrectedText corrected)
            : text(std::move(corrected)),
              request{.text = text.text, .center = parent.m_request.center, .limit = parent.m_request.limit},
              search(std::make_unique<Search>(request, parent.m_maps, parent.m_words, parent.m_questions)) {}

        /** Whether there is something with all words. "hotels in birmingham" aren't the ones around Billingham
         * Crescent: the place of a category isn't in the list, so nobody would see that it is only a similar one. */
        bool isGood() const {
            return search->m_has_all_words && (search->m_named > 0 || search->m_similarity_of_center >= similar_name);
        }
    };
    /** Use what was found for a corrected text */
    void take(Attempt &attempt) {
        for (Candidate &candidate : attempt.search->m_found) {
            candidate.rank.score = score_with_errors(candidate.rank.score, attempt.text.penalty);
            if (candidate.searched_text.isEmpty()) candidate.searched_text = attempt.text.text;
            if (candidate.category >= 0) candidate.category += static_cast<int>(m_categories.size());
            m_found.push_back(std::move(candidate));
        }
        std::ranges::move(attempt.search->m_categories, std::back_inserter(m_categories));
        m_has_all_words |= attempt.search->m_has_all_words;
    }

    /** Nobody can tell a rare name from an error in the map. So only a town can be before what was typed. A village
     * comes behind it, and other things aren't there at all: "breach" isn't a beach, and "playgroup" isn't a
     * playground. */
    void addSimilarPlaces(const Spelling &spelling) {
        const auto isPlace = [](const Candidate &candidate) {
            return candidate.named.type == Type::Place && candidate.named.match.similarity >= same_name;
        };
        const auto isTown = [&](const Candidate &candidate) {
            return isPlace(candidate) && (candidate.named.tag == QLatin1StringView("place=city") ||
                                          candidate.named.tag == QLatin1StringView("place=town"));
        };
        const auto score = [](const Candidate &candidate) { return candidate.rank.score; };
        const int worst = std::ranges::min(m_found | std::views::transform(score));
        for (Correction &correction : correctionsFor(spelling, Spelling::Which::Rare)) {
            if (m_questions.stop().isDue()) return;
            Attempt attempt(*this, std::move(correction.text));
            attempt.search->findAllWords();
            Candidates &found = attempt.search->m_found;
            /* with a town, what is in it is worth to be shown as well */
            if (std::ranges::none_of(found, isTown)) std::erase_if(found, std::not_fn(isPlace));
            const auto others = std::ranges::partition(found, isTown);
            if (!others.empty()) {
                const int too_good = std::ranges::max(others | std::views::transform(score)) - worst + 1;
                for (Candidate &candidate : others) candidate.rank.score -= std::max(too_good, 0);
            }
            take(attempt);
        }
    }

    /**
     * @param min How similar the best name has to be to the corrected text
     * @return Whether there is something
     */
    bool findCorrected(const Spelling &spelling, Spelling::Which which, double min) {
        bool ret = false;
        for (Correction &correction : correctionsFor(spelling, which)) {
            if (m_questions.stop().isDue()) break;
            Attempt attempt(*this, std::move(correction.text));
            attempt.search->findAllWords();
            if (!attempt.isGood() || (min > min_similarity && attempt.search->m_similarity < min)) continue;
            take(attempt);
            ret = true;
        }
        return ret;
    }

    /** @return The best ones first, not more than #max_corrections. For each of them something has all words. */
    std::vector<Correction> correctionsFor(const Spelling &spelling, Spelling::Which which) {
        std::vector<Correction> corrections;
        for (const QueryReading &reading : m_readings) {
            if (m_questions.stop().isDue()) return {};
            if (reading.kind == Kind::Coordinates || reading.kind == Kind::Postcode || reading.leaves_words_out ||
                reading.is_corrected)
                continue;
            collectCorrections(corrections, spelling, reading, which);
        }
        std::ranges::sort(corrections, [](const Correction &a, const Correction &b) {
            return std::tuple(-a.score, QStringView(a.text.text)) < std::tuple(-b.score, QStringView(b.text.text));
        });
        if (corrections.size() > max_corrections)
            corrections.erase(corrections.begin() + static_cast<std::ptrdiff_t>(max_corrections), corrections.end());
        return corrections;
    }

    void collectCorrections(
        std::vector<Correction> &corrections, const Spelling &spelling, const QueryReading &reading,
        Spelling::Which which) {
        const QueryWords query = reading.kind == Kind::Category ? reading.place : allWordsOf(reading);
        const std::optional<Spelling::Question> question = spelling.question(query, which);
        const std::optional<FoundPostcode> postcode = m_finder.postcodeOf(reading);
        if (!question || (reading.postcode && !postcode)) return;
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        const auto type = reading.kind == Kind::Address ? std::optional(Type::Street) : std::nullopt;
        std::map<QStringList, NameMatcher> matchers;
        for (const MapRow &found : m_questions.find(question->question, type, center)) {
            const Row &row = found.row;
            const std::vector<Spelling::Change> changes = spelling.changesFor(*question, query, row);
            if (changes.empty()) continue;
            /* the wrong town, and nobody would see it: "hotels in berlin" aren't in Bedlinog */
            if (reading.kind == Kind::Category && std::ranges::any_of(changes, &Spelling::Change::is_longer)) continue;
            const QueryWords words = Spelling::apply(query, changes);
            const NameMatcher &matcher = matchers.try_emplace(words.words, words, m_words).first->second;
            const NamedResult named{
                .match = matcher.match(names_of(row), row.context),
                .type = row.type,
                .tag = row.tag,
                .distance = meters_between(center, row.position)};
            if (named.match.similarity < min_similarity) continue;
            CorrectedText text = Spelling::apply(m_request.text, query, changes, &row);
            const int score = score_with_errors(score_of({}, named), text.penalty);
            const auto same = std::ranges::find_if(corrections, [&](const Correction &other) {
                return other.text.text.compare(text.text, Qt::CaseInsensitive) == 0;
            });
            if (same == corrections.end())
                corrections.push_back({std::move(text), score});
            else if (score > same->score)
                *same = {std::move(text), score};
        }
    }

    /* --- nothing has all words */

    /** An empty list is the worst answer. PlaceResults::corrected_text tells what was searched instead. */
    void findSomeWords() {
        if (m_likely_text) {
            Attempt attempt(*this, *std::exchange(m_likely_text, {}));
            attempt.search->findAllWords();
            attempt.search->findSomeWords();
            if (!attempt.search->m_found.empty()) return take(attempt);
        }
        if (m_address) {
            const std::size_t before = m_found.size();
            add(std::move(m_address->places));
            preferRegion(before);
            setSearchedText(before, m_address->address);
            return;
        }
        const std::size_t before = m_found.size();
        answerFirstLines(m_readings, false);
        for (const QueryReading &reading : m_readings) {
            if (m_questions.stop().isDue() || !m_found.empty()) break;
            if (reading.postcode) continue;
            if (reading.kind == Kind::Category && !reading.is_unlikely)
                leaveOutOfPlace(reading);
            else if (reading.kind == Kind::Name || reading.kind == Kind::Address)
                leaveOutOfName(reading);
            setFilter(before, reading);
        }
        preferRegion(before);
    }

    /** "tesco extra western avenue", see ShopSearch */
    bool addWhatAndWhere(const QueryReading &reading, const QueryWords &all) {
        auto found = ShopSearch(m_finder).whatAndWhere(reading, all);
        if (!found) return false;
        const std::size_t before = m_found.size();
        add(std::move(found->places));
        setFilter(before, reading);
        preferRegion(before);
        if (!found->left_out.isEmpty()) setLeftOut(before, found->left_out);
        return true;
    }
    void addWhatAndWhere() {
        const auto name = std::ranges::find(m_readings, Kind::Name, &QueryReading::kind);
        if (name != m_readings.end()) addWhatAndWhere(*name, allWordsOf(*name));
    }

    /** @return All ways to leave out one word */
    std::vector<PartOfWords> partsOf(const QueryWords &all) const {
        std::vector<PartOfWords> ret;
        for (qsizetype i = 0; i < std::min(all.words.size(), max_words_to_leave_out) && all.words.size() > 1; i++) {
            if (m_words.small_words.contains(all.words[i])) continue;
            ret.push_back(part_of(all, 0, i));
            const PartOfWords end = part_of(all, i + 1, all.words.size());
            ret.back().words.words += end.words.words;
            ret.back().words.last_is_open = end.words.last_is_open;
            ret.back().left_out = {all.words[i]};
        }
        return ret;
    }
    void leaveOutOfPlace(const QueryReading &reading) {
        /* The place has all words that are left, so the longer they are the better: "mount snowdon" is Snowdon and not
         * a village called Mount. */
        std::optional<Center> best;
        QStringList left_out;
        for (const PartOfWords &part : partsOf(reading.place)) {
            const bool is_longer = !best || part.left_out.front().size() < left_out.front().size();
            if (!is_longer && part.left_out.front().size() > left_out.front().size()) continue;
            const std::optional<Center> center = centerOf(part.words, false);
            if (!center || (!is_longer && center->rank <= best->rank)) continue;
            best = center;
            left_out = part.left_out;
        }
        QueryReading shorter = reading;
        if (!best) {
            /* a kind of place that is close is better than nothing */
            left_out = std::exchange(shorter.place, {}).words;
            best = Center{m_request.center, {}};
        }
        addClosest(shorter, *best);
        setLeftOut(0, left_out);
    }

    void leaveOutOfName(const QueryReading &reading) {
        const QueryWords all = allWordsOf(reading);
        if (useBest(reading, all, partsOf(all))) return;
        /* the longest beginning or end that is something */
        for (qsizetype size = std::min(all.words.size() - 2, max_words_to_leave_out); size > 0; size--) {
            if (useBest(reading, all, {part_of(all, 0, size), part_of(all, all.words.size() - size, all.words.size())}))
                return;
        }
    }

    /** @brief Take the results of the part whose best one fits best to all words
     * @return Whether there are any */
    bool useBest(const QueryReading &reading, const QueryWords &all, const std::vector<PartOfWords> &parts) {
        const NameMatcher matcher = m_finder.matcherOf(all);
        Candidates best;
        QStringList left_out;
        for (const PartOfWords &part : parts) {
            if (is_too_short(part.words)) continue;
            /* they lack a word, so they can't be that similar */
            Candidates found = m_finder.named(reading, part.words, matcher, m_request.center, any_similarity);
            if (found.empty()) continue;
            std::ranges::sort(found, comes_before, &Candidate::rank);
            if (!best.empty() && !comes_before(found.front().rank, best.front().rank)) continue;
            best = std::move(found);
            left_out = part.left_out;
        }
        if (best.empty()) return false;
        add(std::move(best));
        setLeftOut(0, left_out);
        return true;
    }

    /** @param first The first one of #m_found that this is for */
    void setSearchedText(std::size_t first, const QString &text) {
        for (Candidate &candidate : m_found | std::views::drop(first)) {
            candidate.searched_text = text;
            candidate.leaves_words_out = true;
        }
    }
    void setLeftOut(std::size_t first, const QStringList &words) {
        setSearchedText(first, withoutWords(m_request.text, words, m_words));
    }

    /* --- what the user gets */

    /** @return The words of all names */
    static std::vector<QStringList> wordsOfNames(const Candidate &candidate) {
        std::vector<QStringList> ret = {normalised_words(candidate.place.name)};
        if (candidate.row->row.type != Type::Street) return ret;
        std::ranges::move(words_of_names(candidate.row->row.names), std::back_inserter(ret));
        return ret;
    }
    /** @brief Whether the user would take two results for the same place */
    bool isSame(const Candidate &a, const Candidate &b) const {
        /* the user can have several ones in a street */
        if (a.place.saved && b.place.saved) return false;
        if (a.row && b.row && isSameRow(a, b)) return true;
        if (a.place.saved) return isSavedPlace(a, b);
        if (b.place.saved) return isSavedPlace(b, a);
        /* a postcode that was found again for the corrected text */
        return !a.row && !b.row && a.place.kind == b.place.kind && a.place.name == b.place.name &&
               a.place.position == b.place.position;
    }

    /** Whether the user has saved the other place. He can have given it another name. */
    bool isSavedPlace(const Candidate &saved, const Candidate &other) const {
        const double distance = meters_between(saved.place.position, other.place.position);
        if (!other.row || distance > same_poi) return false;
        if (distance <= same_position) return true;
        const QStringList name = normalised_words(split_label(saved.place.name).first);
        const QStringList number = normalised_words(other.place.address.house_number);
        return std::ranges::any_of(other.names, [&](const QStringList &one) {
            return m_finder.isSameName(one + number, name) || (!number.isEmpty() && number + one == name);
        });
    }

    bool isSameRow(const Candidate &a, const Candidate &b) const {
        const Row &row = a.row->row, &other = b.row->row;
        if (is_double(*a.row, *b.row)) return true;
        if (row.type != other.type) return false;
        const double distance = meters_between(row.position, other.position);
        if (row.type == Type::Poi)
            return distance <= same_poi && row.tag == other.tag &&
                   m_finder.isSameName(a.names.front(), b.names.front());
        if (row.type != Type::Street) return false;
        /* another map has other ids. With the same name this close it is the same town. */
        const bool is_same_town =
            a.row->map == b.row->map ? row.town_id == other.town_id : !row.town.isEmpty() && row.town == other.town;
        if (distance > (is_same_town ? same_street_in_town : same_street)) return false;
        const auto hasName = [&](const Candidate &street, const QStringList &name) {
            return std::ranges::any_of(
                street.names, [&](const QStringList &one) { return m_finder.isSameName(one, name); });
        };
        return hasName(a, b.names.front()) || hasName(b, a.names.front());
    }

    /** @brief Two results are the same place, use the best of both
     *
     * A street has several rows, one of them can be a short piece with another spelling: "Great Darkgate St." The
     * position and everything else is the one of the most important row, but a house is better than any street. At a
     * border the row of the map that has the street in its area is better. */
    static void merge(Candidate &shown, const Candidate &same) {
        if (same.place.saved && !shown.place.saved) {
            /* the user knows it by this name, and it stays where the better one of both is */
            shown.place = same.place;
            return;
        }
        if (shown.place.saved || !shown.row || !same.row) return;
        shown.has_numbers |= same.has_numbers;
        const auto isStreet = [](const Candidate &candidate) {
            return candidate.row->row.type == Type::Street && candidate.place.kind != FoundPlace::Kind::House;
        };
        if (!isStreet(shown) || !isStreet(same)) return;
        const auto isInArea = [](const MapRow &found) { return found.map->distanceTo(found.row.position) == 0; };
        const bool is_better = shown.row->map == same.row->map ? shown.row->row.id > same.row->row.id
                                                               : !isInArea(*shown.row) && isInArea(*same.row);
        if (!is_better) return;
        shown.row = same.row;
        shown.place.position = same.place.position;
    }

    /** Give the saved places the row of the place that they are for, if it was found as well. The other pieces of a
     * street and the other entrances of a shop are the same place as that row, but not close enough to the favourite.
     */
    void findRowsOfSavedPlaces() {
        for (Candidate &saved : m_found) {
            if (!saved.place.saved) continue;
            const auto same = std::ranges::find_if(
                m_found, [&](const Candidate &other) { return !other.place.saved && isSavedPlace(saved, other); });
            if (same == m_found.end()) continue;
            saved.row = same->row;
            saved.names = same->names;
            saved.category = same->category;
        }
    }

    PlaceResults results() {
        PlaceResults ret;
        for (Candidate &candidate : m_found) {
            if (candidate.row) candidate.names = wordsOfNames(candidate);
        }
        findRowsOfSavedPlaces();
        std::ranges::sort(m_found, comes_before, &Candidate::rank);
        Candidates best;
        const bool is_filtered =
            std::ranges::any_of(m_found, [](const Candidate &candidate) { return candidate.open != OpenFilter::None; });
        const std::size_t limit = is_filtered ? std::max(m_request.limit, max_to_find_open) : m_request.limit;
        for (Candidate &candidate : m_found) {
            const auto same =
                std::ranges::find_if(best, [&](const Candidate &other) { return isSame(other, candidate); });
            if (same != best.end())
                merge(*same, candidate);
            else if (best.size() < limit)
                best.push_back(std::move(candidate));
        }
        if (!best.empty() && best.front().category >= 0)
            ret.category = m_categories[static_cast<std::size_t>(best.front().category)];
        if (!best.empty()) {
            ret.corrected_text = best.front().searched_text;
            ret.leaves_words_out = best.front().leaves_words_out;
        }
        if (readHours(best) && is_filtered) ret.open = leaveOutClosed(best);
        if (best.size() > m_request.limit)
            best.erase(best.begin() + static_cast<std::ptrdiff_t>(m_request.limit), best.end());
        for (Candidate &candidate : best) ret.places.push_back(toPlace(candidate));
        const bool is_from_route = std::ranges::any_of(m_readings, &QueryReading::from_route);
        for (FoundPlace &place : ret.places) place.from_route = is_from_route;
        putClosedLast(ret);
        ret.is_complete = !m_questions.stop().isDue() && !m_lacks_vocabulary;
        for (const SearchedMap &map : m_maps) {
            const bool has_failed = map.index->failed() || m_questions.isLeftOut(map);
            (has_failed ? ret.failed : ret.searched) += map.name;
            ret.is_complete = ret.is_complete && m_questions.isComplete(map);
        }
        ret.failed += m_request.failed_regions;
        return ret;
    }

    static bool isPoi(const Candidate &candidate) { return candidate.row && candidate.row->row.type == Type::Poi; }

    /** If there is no time any more they are missing, the places are more important
     * @return Whether one of the maps with these places has any */
    bool readHours(Candidates &places) const {
        bool ret = false;
        for (const SearchedMap &map : m_maps) {
            const auto isInMap = [&](const Candidate &place) { return isPoi(place) && place.row->map->map == map.map; };
            std::vector<qint64> ids;
            for (const Candidate &place : places) {
                if (isInMap(place)) ids.push_back(place.row->row.id);
            }
            if (ids.empty() || !map.package || !map.index->hasHours(m_questions.stop())) continue;
            ret = true;
            for (const PlaceIndex::Detail &detail : map.index->details(ids, m_questions.stop())) {
                if (detail.key != QLatin1String("hours")) continue;
                const auto place = std::ranges::find_if(
                    places, [&](const Candidate &one) { return isInMap(one) && one.row->row.id == detail.poi; });
                if (place != places.end()) place->place.hours = place_hours(detail.value, map.package);
            }
        }
        return ret;
    }

    /**
     * @brief For a text like "restaurant open now", see PlaceResults::open
     *
     * What isn't a point of interest stays where it is, and also what has all words of the text in its name: a "24 Hour
     * Gym" is what somebody looks for, whatever its hours are.
     */
    static OpenFilter leaveOutClosed(Candidates &places) {
        OpenFilter ret = OpenFilter::None;
        OpeningTexts now(Clock::now());
        const auto isAskedFor = [](const Candidate &place) { return isPoi(place) && place.open != OpenFilter::None; };
        Candidates wanted, unknown;
        for (const Candidate &place : places) {
            if (!isAskedFor(place)) continue;
            if (ret == OpenFilter::None) ret = place.open;
            const OpeningState state = now.state(place.place.hours);
            if (state.kind == OpeningState::Kind::Unknown)
                unknown.push_back(place);
            else if (is_wanted(place.open, state))
                wanted.push_back(place);
        }
        std::ranges::move(unknown, std::back_inserter(wanted));
        /* "closed, opens at 9:00" is of more use than nothing */
        if (wanted.empty()) return ret;
        Candidates left;
        auto next = wanted.begin();
        for (Candidate &place : places) {
            if (!isAskedFor(place))
                left.push_back(std::move(place));
            else if (next != wanted.end())
                left.push_back(std::move(*next++));
        }
        places = std::move(left);
        return ret;
    }

    void putClosedLast(PlaceResults &results) const {
        if (!results.category) return;
        /* the same order as in the list with all places of the category */
        QStringList tags;
        for (const QString &id : results.category->ids) {
            const SearchCategory *category = m_words.category(id);
            if (!category || !category->open_first) return;
            tags += category->tags;
        }
        std::vector<FoundPlace> closed;
        OpeningTexts now(Clock::now());
        std::erase_if(results.places, [&](const FoundPlace &place) {
            const bool is_closed =
                tags.contains(place.tag) && now.state(place.hours).kind == OpeningState::Kind::Closed;
            if (is_closed) closed.push_back(place);
            return is_closed;
        });
        const auto last = std::ranges::find_if(
            results.places.rbegin(), results.places.rend(),
            [&](const FoundPlace &place) { return tags.contains(place.tag); });
        results.places.insert(last.base(), closed.begin(), closed.end());
    }

    FoundPlace toPlace(Candidate &candidate) const {
        FoundPlace ret = std::move(candidate.place);
        const GeoCoord from = m_request.vehicle.value_or(m_request.center);
        ret.distance = static_cast<int>(std::lround(meters_between(from, ret.position)));
        if (!candidate.row) return ret;

        if (ret.saved) return ret;
        describe_row(ret, *candidate.row);
        if (candidate.row->row.type == Type::Street) ret.has_numbers = candidate.has_numbers;
        return ret;
    }
};

#pragma endregion

}  // namespace

PlaceResults find_places(
    const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop) {
    PlaceQuestions questions(maps, stop);
    return Search(request, maps, words, questions).run();
}
