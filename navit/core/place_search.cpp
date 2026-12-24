#include "core/place_search.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "core/countries.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/search_ranking.h"
#include "core/text_normaliser.h"

namespace {

using Row = PlaceIndex::Row;
using Type = PlaceIndex::Type;
using Kind = QueryReading::Kind;

/* in meters */
/** How far the places of a category may be away: from the vehicle, and from a place or postcode in the text */
constexpr double max_distance_of_category = 60'000;
constexpr double max_distance_from_place = 25'000;
/** "tesco near swansea" isn't in the next town */
constexpr double max_distance_of_name = 15'000;
/** "tesco extra western avenue": a street has its position in its middle */
constexpr double max_distance_of_where = 2'000;
/** The entrance or the building of a shop, and the house that has its number */
constexpr double max_distance_of_house = 200;
/** The houses with a postcode, around its middle */
constexpr double max_distance_of_postcode = 500;
/** A street that has a postcode, the other way round. It can be long, but the next town has a High Street as well. */
constexpr double max_distance_of_street = 3'000;
/** The pieces of a street are the same one if they are that close, in the same town or anywhere */
constexpr double same_street_in_town = 1'000;
constexpr double same_street = 200;
/** The entrances of a shop, or its building and what is in it */
constexpr double same_poi = 60;

/** The other places of a category are in its own list, see PlaceResults::category */
constexpr std::size_t max_of_category = 20;
/** Streets whose house numbers are read. The best ones have to be enough, each list takes time. */
constexpr std::size_t max_streets_with_numbers = 40;
constexpr std::size_t max_saved = 2;
/** Streets where a shop is searched, each one can be another question */
constexpr std::size_t max_streets_with_shops = 8;
/** "Tesco, Unit 5, 12 High Street, Cardiff": lines before the address */
constexpr int max_lines_before_address = 3;

/** A place that is meant by "near ..." has at least this similarity. "castle hotel" isn't a hotel in Newcastle. */
constexpr double min_similarity_of_place = 0.8;
/** What has at least this is called like that, perhaps with an abbreviation */
constexpr double same_name = 0.98;
/** For a name near a place. Something worse only has the words somewhere. */
constexpr double min_similarity_near_place = 0.5;

/** Each word more is another question when words are left out */
constexpr qsizetype max_words_to_leave_out = 8;

#pragma region Texts

/** @return Whether there is nothing to ask for: a single letter would find a large part of all rows */
bool isTooShort(const QueryWords &query) {
    constexpr char16_t first_east_asian = 0x2E80; /* one of these can be a whole name */
    return query.isEmpty() || (query.last_is_open && query.words.size() == 1 && query.words.front().size() == 1 &&
                               query.words.front().front() < QChar(first_east_asian));
}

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

/** @brief Whether a house has the number of the user, exactly or as one of several ones */
enum class NumberFit { No, OneOfSeveral, Exact };
NumberFit fitOf(const QString &number, const QString &typed) {
    const QString house = normalised_house_number(number);
    if (house == typed) return NumberFit::Exact;
    const auto range = [](QStringView text) -> std::optional<std::pair<int, int>> {
        const auto sign = std::ranges::find_if(text, [](QChar c) { return c == u'-' || c == QChar(0x2013); });
        if (sign == text.end()) return std::nullopt;
        bool has_first = false, has_last = false;
        const qsizetype size = sign - text.begin();
        const std::pair ret(text.first(size).toInt(&has_first), text.sliced(size + 1).toInt(&has_last));
        return has_first && has_last ? std::optional(ret) : std::nullopt;
    };
    const auto isInRange = [&](QStringView between, QStringView value) {
        const auto numbers = range(between);
        bool is_number = false;
        const int plain = value.toInt(&is_number);
        return numbers && is_number && numbers->first <= plain && plain <= numbers->second;
    };
    /* A slash isn't a range: in some countries it is between two numbers of the same house */
    const auto isSeparator = [](QChar c) { return c == u';' || c == u',' || c == u'/'; };
    for (auto begin = house.begin(); begin != house.end();) {
        const auto end = std::find_if(begin, house.end(), isSeparator);
        const QStringView one(begin, end);
        if (one == typed || isInRange(one, typed) || isInRange(typed, one)) return NumberFit::OneOfSeveral;
        begin = end == house.end() ? end : end + 1;
    }
    return NumberFit::No;
}

#pragma endregion
#pragma region Search

/** @brief The search for one text */
class Search {
   public:
    Search(
        const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop)
        : m_request(request), m_words(words), m_maps(maps), m_questions(maps, stop) {}

    PlaceResults run() {
        const std::vector<std::vector<QueryReading>> tries = this->tries();
        for (const std::vector<QueryReading> &readings : tries) {
            if (!m_has_all_words) answerAll(readings);
        }
        addSavedPlaces(tries.front());
        if (m_found.empty() && !m_request.exact) leaveWordsOut(tries.front());
        m_questions.rateMaps();
        return m_questions.stop().isCanceled() ? PlaceResults() : results();
    }

   private:
    /** @brief Something that was found, before it is known whether it is shown */
    struct Candidate {
        /** Only what isn't in the #row */
        FoundPlace place = {};
        const MapRow *row = nullptr; /**< `nullptr` for postcodes, coordinates and saved places */
        NamedResult named = {};
        Rank rank = {};
        int category = -1; /**< One of the closest places of this one in #m_categories */
        bool has_numbers = false;
        /** The words of its names, the shown one is the first. For isSame(). */
        std::vector<QStringList> names = {};
        /** Only a part of the text was searched for this one, see PlaceResults::corrected_text */
        QString searched_text = {};
    };
    using Candidates = std::vector<Candidate>;
    /** @brief A place that something else is searched around */
    struct Center {
        GeoCoord position;
        QString name;
        PlaceOfReading place = {};
        /** Which one of several places is meant: whether its name has all words, whether it has no others, whether it
         * is well-known, and the score. Nobody looks for a car park near the hamlet that is called like a mountain. */
        std::tuple<bool, bool, bool, int> rank = {};
    };
    struct FoundPostcode {
        PlaceIndex::Postcode place;
        QString code;
        bool is_part = false; /**< The middle of several ones, which begin with the #code */
    };
    /** @brief The words that are left if some of them are left out */
    struct Part {
        QueryWords words;
        QStringList left_out;
    };

    const TextRequest &m_request;
    const SearchWords &m_words;
    const std::span<const SearchedMap> m_maps;
    PlaceQuestions m_questions;
    QStringView m_text = m_request.text; /**< Without the name of the region, see cutOffRegion() */

    Candidates m_found;
    std::vector<PlaceResults::Category> m_categories;
    /** Tags of the categories that may only be a part of a name: "cardiff castle" */
    QStringList m_tags_in_names;
    std::optional<std::pair<QueryReading::Postcode, std::optional<FoundPostcode>>> m_postcode;
    bool m_has_all_words = false; /**< Something has all words of the text */
    bool m_is_answered = false;   /**< No other reading can have a better result */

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
        const NameMatcher matcher = matcherOf(name);
        return std::ranges::any_of(rowsWith(name), [&](const MapRow &found) {
            const NameMatch match = matcher.match(namesOf(found.row), found.row.context);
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
        std::vector<QStringList> names;
        qsizetype longest = 0;
        for (const SearchedMap &map : m_maps) {
            for (const QString &name : map.region_names) {
                QStringList words = normalised_words(name);
                /* "12 a" is a house number, whatever the country is called */
                if (words.size() == 1 && words.front().size() == 1) continue;
                longest = std::max(longest, words.size());
                names.push_back(std::move(words));
            }
        }
        while (true) {
            const std::vector<TextEnd> ends = endsOf(m_text, longest);
            /* the longest one: "Great Britain" and not only "Britain" */
            const auto region = std::find_if(ends.rbegin(), ends.rend(), [&](const TextEnd &end) {
                return !end.words.isEmpty() && std::ranges::find(names, end.words) != names.end();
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
            is_town |= townOf({region->words}).has_value();
        }
    }

    void answerAll(const std::vector<QueryReading> &readings) {
        for (const QueryReading &reading : readings) collectNamesOfCategories(reading);
        for (const QueryReading &reading : readings) {
            if (!reading.is_first_line && isNeeded(reading)) answer(reading);
        }
        if (m_has_all_words || m_request.exact) return;
        /* the comma of coordinates isn't between lines */
        if (std::ranges::find(readings, Kind::Coordinates, &QueryReading::kind) == readings.end())
            addAddressBehindName();
        for (const QueryReading &reading : readings) {
            if (!reading.is_first_line || !isNeeded(reading)) continue;
            const std::size_t before = m_found.size();
            answer(reading);
            /* the postcode says where the address is, the town isn't needed */
            if (!reading.postcode) setSearchedText(before, firstLinesWith(m_request.text, reading.name.words));
        }
    }

    bool isNeeded(const QueryReading &reading) const {
        if (m_questions.stop().isDue()) return false;
        if (reading.leaves_words_out && (m_has_all_words || m_request.exact)) return false;
        /* was asked for already */
        if (reading.kind == Kind::Postcode) return true;
        return !m_is_answered;
    }

    /** This is what is asked for each reading, the readings are in the order of parse_query() */
    void answer(const QueryReading &reading) {
        const std::optional<FoundPostcode> postcode = postcodeOf(reading);
        if (reading.postcode && !postcode) return;
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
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
                    add(near(postcode, reading, named(reading, reading.name, matcherOf(reading.name), center)));
                break;
            case Kind::Category:
                answerCategory(reading, postcode);
                break;
            case Kind::Name:
                answerName(reading, postcode);
                break;
        }
    }

    /** The next town has the same streets and shops, perhaps even with the number. But the postcode says which one is
     * meant. If there is nothing close to it, the postcode itself is a better result. */
    static Candidates near(
        const std::optional<FoundPostcode> &postcode, const QueryReading &reading, Candidates found) {
        if (!postcode) return found;
        const double limit = postcode->is_part               ? max_distance_from_place
                             : reading.kind == Kind::Address ? max_distance_of_street
                                                             : max_distance_of_name;
        std::erase_if(found, [&](const Candidate &candidate) {
            if (meters_between(postcode->place.position, candidate.place.position) > limit) return true;
            if (!postcode->is_part) return false;
            /* a part is for a large area, but it can be compared */
            const QString &of_house = candidate.place.address.postal;
            const QString own = QString(of_house.isEmpty() ? candidate.row->row.postcode : of_house).remove(u' ');
            return !own.isEmpty() &&
                   (own.size() != reading.postcode->length || !own.startsWith(postcode->code, Qt::CaseInsensitive));
        });
        return found;
    }

    void answerName(const QueryReading &reading, const std::optional<FoundPostcode> &postcode) {
        const QueryWords all = allWordsOf(reading);
        if (isTooShort(all)) return;
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        /* most places know their town, so "tesco near swansea" is a single question */
        Candidates found = near(postcode, reading, named(reading, all, matcherOf(all), center));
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
        found = named(reading, reading.name, matcherOf(reading.name), place->position);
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

    NameMatcher matcherOf(const QueryWords &query) const { return {query, m_words}; }
    static QueryWords allWordsOf(const QueryReading &reading) {
        if (reading.place.isEmpty()) return reading.name;
        return {reading.name.words + reading.place.words, reading.place.last_is_open};
    }

    void collectNamesOfCategories(const QueryReading &reading) {
        if (!reading.place.isEmpty() && !reading.place_is_sure) m_tags_in_names += tagsOf(reading.categories);
    }
    QStringList tagsOf(const QStringList &categories) const {
        QStringList ret;
        for (const QString &id : categories) {
            if (const SearchCategory *category = m_words.category(id)) ret += category->tags;
        }
        return ret;
    }

    /**
     * @brief Find the streets of an address, the places of a category that have a name, or anything
     *
     * @param asked What the rows need to have
     * @param matcher For the words that they should have, that can be more
     * @param center The closer the better
     */
    Candidates named(
        const QueryReading &reading, const QueryWords &asked, const NameMatcher &matcher, const GeoCoord &center,
        double min = min_similarity) {
        const bool is_address = reading.kind == Kind::Address, is_category = reading.kind == Kind::Category;
        const QStringList tags = is_category ? tagsOf(reading.categories) : m_tags_in_names;
        const PlaceQuestion question = to_question(asked, m_words, m_request.exact);
        Candidates ret;
        for (const MapRow &found :
             m_questions.find(question, is_address ? std::optional(Type::Street) : std::nullopt, center)) {
            const Row &row = found.row;
            const bool has_tag = row.type == Type::Poi && tags.contains(row.tag);
            if (is_category && !has_tag) continue;
            const NameMatch match = matcher.match(namesOf(row), row.context);
            if (match.similarity < min) continue;
            Candidate candidate{
                .row = &found,
                .named = {
                    .match = match,
                    .type = row.type,
                    .tag = row.tag,
                    .distance = meters_between(center, row.position),
                    .is_of_category = reading.kind == Kind::Name && has_tag}};
            if (is_address) candidate.named.number = NamedResult::Number::Missing;
            candidate.place.position = row.position;
            candidate.place.name = nameOf(row, match.name);
            candidate.has_numbers = row.has_numbers;
            rank(candidate, reading);
            ret.push_back(std::move(candidate));
        }
        if (is_address) findNumbers(ret, reading, center);
        return ret;
    }

    static void rank(Candidate &candidate, const QueryReading &reading) {
        candidate.rank = {
            .score = score_of(reading, candidate.named),
            .distance = candidate.named.distance.value_or(0),
            .name = candidate.place.name,
            .position = candidate.place.position,
            .id = candidate.row ? candidate.row->row.id : 0};
    }

    /** The house itself instead of its street, if the map has it */
    void findNumbers(Candidates &streets, const QueryReading &reading, const GeoCoord &center) {
        std::ranges::sort(streets, comes_before, &Candidate::rank);
        std::vector<const MapRow *> rows;
        std::vector<Candidate *> with_numbers;
        for (Candidate &street : streets) {
            if (!street.has_numbers || rows.size() == max_streets_with_numbers) continue;
            rows.push_back(street.row);
            with_numbers.push_back(&street);
        }
        struct Best {
            NumberFit fit = NumberFit::No;
            double distance = 0;
        };
        std::vector<Best> best(rows.size());
        for (const auto &[i, house] : m_questions.houses(rows)) {
            const Best other{fitOf(house.number, reading.house_number), meters_between(center, house.position)};
            if (other.fit == NumberFit::No ||
                std::tuple(other.fit, -other.distance) <= std::tuple(best[i].fit, -best[i].distance))
                continue;
            best[i] = other;
            setHouse(with_numbers[i]->place, house);
            with_numbers[i]->named.number = NamedResult::Number::Found;
            with_numbers[i]->named.distance = other.distance;
        }
        /* Nobody knows whether the others have the number */
        std::set<const Candidate *> is_read;
        if (!m_questions.stop().isDue()) {
            for (const Candidate *street : with_numbers) {
                const SearchedMap &map = *street->row->map;
                if (!map.index->failed() && m_questions.isComplete(map)) is_read.insert(street);
            }
        }
        for (Candidate &street : streets) {
            const bool is_known = !street.has_numbers || is_read.contains(&street);
            if (street.named.number == NamedResult::Number::Missing && is_known)
                street.place.missing_number = reading.house_number;
            rank(street, reading);
        }
    }
    static void setHouse(FoundPlace &place, const PlaceIndex::House &house) {
        place.kind = FoundPlace::Kind::House;
        place.position = house.position;
        place.approximate = house.estimated;
        place.address.house_number = house.number;
        place.address.postal = house.postcode;
    }

    /** "shell garage"
     * @return Whether there is one that is really called like this */
    bool addNamesInCategory(const QueryReading &reading, const GeoCoord &center) {
        Candidates found = named(reading, reading.place, matcherOf(reading.place), center);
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
                /* "7 trees" isn't the house in the street "High Trees" */
                m_is_answered |= candidate.named.number == NamedResult::Number::Found &&
                                 candidate.named.match.similarity >= same_name;
            }
            m_found.push_back(std::move(candidate));
        }
    }

    /** They aren't in any map */
    void addSavedPlaces(const std::vector<QueryReading> &readings) {
        const auto name = std::ranges::find(readings, Kind::Name, &QueryReading::kind);
        if (name == readings.end() || m_request.saved.isEmpty()) return;
        const NameMatcher matcher = matcherOf(allWordsOf(*name));
        const PlaceQuestion exact = to_question(allWordsOf(*name), m_words, true);
        std::size_t count = 0;
        for (qsizetype i = 0; i < m_request.saved.size() && count < max_saved; i++) {
            const SavedPlace &saved = m_request.saved[i];
            Candidate candidate;
            candidate.named.match = matcher.match({saved.label});
            candidate.named.type = Type::Poi;
            if (!candidate.named.match.is_all_in_name) continue;
            if (m_request.exact && !hasWords(normalised_words(saved.label), exact)) continue;
            candidate.named.distance = meters_between(m_request.center, saved.geo);
            candidate.place.kind = FoundPlace::Kind::Saved;
            candidate.place.name = saved.label;
            candidate.place.position = saved.geo;
            candidate.place.saved = static_cast<int>(i);
            rank(candidate, *name);
            m_found.push_back(std::move(candidate));
            count++;
        }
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

    /** Take a row instead of `best` if it is more likely the place with the words of the matcher */
    void improve(std::optional<Center> &best, const Row &row, const NameMatcher &matcher) const {
        const NameMatch match = matcher.match(namesOf(row), row.context);
        if (match.similarity < min_similarity_of_place) return;
        const NamedResult result{
            .match = match,
            .type = row.type,
            .tag = row.tag,
            .distance = meters_between(m_request.center, row.position)};
        const std::tuple rank(
            match.is_all_in_name, match.similarity >= same_name, is_well_known(row.type, row.tag),
            score_of({}, result));
        if (best && rank <= best->rank) return;
        best = Center{row.position, nameOf(row, match.name), {0, row.type == Type::Place, match.similarity}, rank};
    }

    const MapRows &rowsWith(const QueryWords &words, std::optional<Type> type = {}) {
        return m_questions.find(to_question(words, m_words, m_request.exact), type, m_request.center);
    }

    /** @return A town with exactly this name. Nothing else with it is more likely, so nothing else has to be asked. */
    std::optional<Center> townOf(const QueryWords &place) {
        static const QStringList large = {
            QStringLiteral("place=city"), QStringLiteral("place=town"), QStringLiteral("place=village"),
            QStringLiteral("place=suburb")};
        if (isTooShort(place)) return std::nullopt;
        const NameMatcher matcher = matcherOf(place);
        std::optional<Center> ret;
        for (const MapRow &found : rowsWith(place, Type::Place)) {
            if (large.contains(found.row.tag)) improve(ret, found.row, matcher);
        }
        return ret && ret->place.similarity >= same_name && std::get<0>(ret->rank) ? ret : std::nullopt;
    }

    /** @param is_sure It was behind a "near", and not only beside a category */
    std::optional<Center> centerOf(const QueryWords &place, bool is_sure) {
        if (is_sure) {
            if (const auto closest = closestOfKind(place)) return closest;
        }
        if (const auto town = townOf(place)) return town;
        if (isTooShort(place)) return std::nullopt;
        const NameMatcher matcher = matcherOf(place);
        std::optional<Center> ret;
        /* there can be too many others with the words of a village */
        for (const MapRow &found : rowsWith(place, Type::Place)) improve(ret, found.row, matcher);
        for (const MapRow &found : rowsWith(place)) improve(ret, found.row, matcher);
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
        const MapRows &rows =
            m_questions.nearest({.center = center, .distance = distance, .tags = tagsOf(categories), .limit = 1});
        if (rows.empty()) return std::nullopt;
        const QString name = nameOf(rows.front().row);
        return Center{rows.front().row.position, name.isEmpty() ? words.join(u' ') : name};
    }

    /* --- the other kinds of results */

    void addClosest(const QueryReading &reading, const Center &center) {
        const bool is_near_place = !reading.place.isEmpty() || reading.postcode;
        const int limit = static_cast<int>(std::min(max_of_category, m_request.limit));
        const MapRows &rows = m_questions.nearest(
            {.center = center.position,
             .distance = is_near_place ? max_distance_from_place : max_distance_of_category,
             .tags = tagsOf(reading.categories),
             .limit = limit});
        if (rows.empty()) return;
        m_categories.push_back({reading.categories, center.name, center.position});
        int position = 0;
        for (const MapRow &found : rows) {
            Candidate candidate{.row = &found, .category = static_cast<int>(m_categories.size()) - 1};
            candidate.place.name = nameOf(found.row);
            candidate.place.position = found.row.position;
            candidate.named.distance = meters_between(center.position, found.row.position);
            rank(candidate, reading);
            candidate.rank.score = score_in_category(reading, position++, center.place);
            m_found.push_back(std::move(candidate));
        }
        if (!reading.is_unlikely && !reading.is_corrected) m_has_all_words = true;
        if (reading.place_is_sure && is_near_place && !reading.is_corrected) m_is_answered = true;
    }

    /** @return Nothing if the text has none, or if no map has it or one that begins like it */
    std::optional<FoundPostcode> postcodeOf(const QueryReading &reading) {
        if (!reading.postcode) return std::nullopt;
        if (m_postcode && m_postcode->first == *reading.postcode) return m_postcode->second;
        const auto &[code, length] = *reading.postcode;
        /* the last letters are for a few houses. If they are missing in the map, the others are close enough. */
        const qsizetype shortest = code.size() < length ? code.size() : std::max<qsizetype>(code.size() - 2, 1);
        std::optional<FoundPostcode> ret;
        for (qsizetype size = code.size(); size >= shortest && !ret; size--) {
            if (auto found = m_questions.postcode(code.first(size), length))
                ret = {std::move(*found), code.first(size), size < length};
        }
        m_postcode = {*reading.postcode, ret};
        return ret;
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
        candidate.place.context = contextOf(postcode.place.district, postcode.place.town, postcode.place.county);
        rank(candidate, reading);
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
                fitOf(house.number, reading.house_number) == NumberFit::No)
                continue;
            Candidate candidate{.row = streets[i], .has_numbers = true};
            setHouse(candidate.place, house);
            candidate.place.name = nameOf(streets[i]->row);
            candidate.named.distance = meters_between(center, house.position);
            rank(candidate, reading);
            candidate.rank.score = score_of_postcode(reading);
            m_found.push_back(std::move(candidate));
            m_has_all_words = true;
        }
    }

    void addCoordinates(const QueryReading &reading) {
        Candidate candidate;
        candidate.place.kind = FoundPlace::Kind::Coordinates;
        candidate.place.position = *reading.position;
        /* If there is something else, it is the name in a link, and this is only what the link shows around it */
        candidate.rank.position = *reading.position;
        m_found.push_back(std::move(candidate));
    }

    /* --- a shop and where it is */

    /**
     * @brief Look for a shop at one of some streets or houses, the best ones are the first
     *
     * An index has the shops only with their town, so nothing has the words of both.
     *
     * @return The ones that have the first of these addresses that any has. Otherwise the ones that are only close to
     * one of them.
     */
    Candidates shopsAt(const Candidates &places, const QueryWords &shop) {
        if (isTooShort(shop)) return {};
        const NameMatcher matcher = matcherOf(shop);
        Candidates close;
        std::vector<GeoCoord> asked;
        for (const Candidate &place : places) {
            const GeoCoord center = place.place.position;
            if (std::ranges::any_of(
                    asked, [&](const GeoCoord &other) { return meters_between(center, other) < same_street_in_town; }))
                continue;
            if (asked.size() == max_streets_with_shops) break;
            asked.push_back(center);
            /* a chain can have hundreds of them, so they have to be asked for around the street */
            Candidates found =
                named({.kind = Kind::Name, .name = shop}, shop, matcher, center, min_similarity_near_place);
            std::erase_if(found, [&](const Candidate &candidate) {
                return candidate.named.type != Type::Poi || candidate.rank.distance > max_distance_of_where;
            });
            Candidates there;
            std::ranges::copy_if(
                found, std::back_inserter(there), [&](const Candidate &candidate) { return isAt(candidate, place); });
            if (!there.empty()) return there;
            /* the address doesn't confirm these */
            std::erase_if(found, [](const Candidate &candidate) {
                return candidate.named.match.similarity < min_similarity_of_place;
            });
            if (close.empty()) close = std::move(found);
        }
        return close;
    }
    /** Whether a shop is in a house or a street, as far as the map knows. It has to be close to it already. */
    bool isAt(const Candidate &shop, const Candidate &place) const {
        if (place.place.kind == FoundPlace::Kind::House)
            return meters_between(shop.place.position, place.place.position) <= max_distance_of_house;
        const QStringList street = normalised_words(shop.row->row.street);
        return std::ranges::any_of(
            place.row->row.names, [&](const QString &name) { return isSameName(street, normalised_words(name)); });
    }

    /** "Costa, 53 High Street, Porthmadog", or the name of a house before its address */
    void addAddressBehindName() {
        const auto lineEnd = [](QStringView text) { return std::ranges::find_if(text, is_between_lines); };
        QStringView address = m_text;
        for (int i = 0; i < max_lines_before_address; i++) {
            const auto end = lineEnd(address);
            if (end == address.end()) return;
            address = address.sliced(end - address.begin() + 1);
            for (const QueryReading &reading : parse_query(address, m_words)) {
                const Candidates streets = streetsOf(reading);
                if (streets.empty()) continue;
                const QueryWords name{normalised_words(m_text.first(lineEnd(m_text) - m_text.begin()))};
                if (addShopsIn(streets, name)) return;
                /* The first line can also be the town with a typing error: "Porthmadgo, High Street 53" */
                const std::size_t before = m_found.size();
                add(streetsWith(reading, matcherOf({normalised_words(m_text)}), 0.01));
                setSearchedText(before, address.toString().simplified());
                m_has_all_words = true; /* the name alone could be anywhere */
                return;
            }
        }
    }
    bool addShopsIn(const Candidates &streets, const QueryWords &name) {
        Candidates shops = shopsAt(streets, name);
        const auto isThere = [&](const Candidate &shop) {
            return std::ranges::any_of(streets, [&](const Candidate &street) { return isAt(shop, street); });
        };
        /* the ones that are only close have another address */
        if (shops.empty() || !isThere(shops.front())) return false;
        add(std::move(shops));
        return true;
    }
    /** @return The houses or streets that are really meant by an address, the best ones first */
    Candidates streetsOf(const QueryReading &reading) {
        const bool is_name = reading.kind == Kind::Name && reading.place.isEmpty();
        if (reading.is_first_line || !(is_name || reading.kind == Kind::Address) || isTooShort(reading.name)) return {};
        /* without a number it has to be called like this, "Oxford" isn't the Oxford Street */
        Candidates ret = streetsWith(reading, matcherOf(reading.name), is_name ? same_name : min_similarity_of_place);
        std::erase_if(ret, [](const Candidate &candidate) { return !candidate.named.match.has_all_words; });
        std::ranges::sort(ret, comes_before, &Candidate::rank);
        return ret;
    }
    Candidates streetsWith(const QueryReading &reading, const NameMatcher &matcher, double min) {
        const std::optional<FoundPostcode> postcode = postcodeOf(reading);
        if (reading.postcode && !postcode) return {};
        const GeoCoord center = postcode ? postcode->place.position : m_request.center;
        Candidates ret = near(postcode, reading, named(reading, reading.name, matcher, center, min));
        std::erase_if(ret, [](const Candidate &candidate) { return candidate.named.type != Type::Street; });
        return ret;
    }

    /* --- nothing has all words */

    /** An empty list is the worst answer. PlaceResults::corrected_text tells what was searched instead. */
    void leaveWordsOut(const std::vector<QueryReading> &readings) {
        for (const QueryReading &reading : readings) {
            if (m_questions.stop().isDue() || !m_found.empty()) return;
            if (reading.postcode) continue;
            if (reading.kind == Kind::Category && !reading.is_unlikely)
                leaveOutOfPlace(reading);
            else if (reading.kind == Kind::Name || reading.kind == Kind::Address)
                leaveOutOfName(reading);
        }
    }

    /** @return All ways to leave out one word */
    std::vector<Part> partsOf(const QueryWords &all) const {
        std::vector<Part> ret;
        for (qsizetype i = 0; i < std::min(all.words.size(), max_words_to_leave_out) && all.words.size() > 1; i++) {
            if (m_words.small_words.contains(all.words[i])) continue;
            ret.push_back(partOf(all, 0, i));
            const Part end = partOf(all, i + 1, all.words.size());
            ret.back().words.words += end.words.words;
            ret.back().words.last_is_open = end.words.last_is_open;
            ret.back().left_out = {all.words[i]};
        }
        return ret;
    }
    static Part partOf(const QueryWords &all, qsizetype begin, qsizetype end) {
        const bool is_end = end == all.words.size() && begin < end;
        return {
            {all.words.sliced(begin, end - begin), all.last_is_open && is_end},
            all.words.first(begin) + all.words.sliced(end)};
    }

    void leaveOutOfPlace(const QueryReading &reading) {
        /* The place has all words that are left, so the longer they are the better: "mount snowdon" is Snowdon and not
         * a village called Mount. */
        std::optional<Center> best;
        QStringList left_out;
        for (const Part &part : partsOf(reading.place)) {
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
        setLeftOut(left_out);
    }

    void leaveOutOfName(const QueryReading &reading) {
        const QueryWords all = allWordsOf(reading);
        if (reading.kind == Kind::Name && addWhatAndWhere(reading, all)) return;
        if (useBest(reading, all, partsOf(all))) return;
        /* the longest beginning or end that is something */
        for (qsizetype size = std::min(all.words.size() - 2, max_words_to_leave_out); size > 0; size--) {
            if (useBest(reading, all, {partOf(all, 0, size), partOf(all, all.words.size() - size, all.words.size())}))
                return;
        }
    }

    /** @brief Take the results of the part whose best one fits best to all words
     * @return Whether there are any */
    bool useBest(const QueryReading &reading, const QueryWords &all, const std::vector<Part> &parts) {
        const NameMatcher matcher = matcherOf(all);
        Candidates best;
        QStringList left_out;
        for (const Part &part : parts) {
            if (isTooShort(part.words)) continue;
            /* they lack a word, so they can't be that similar */
            Candidates found = named(reading, part.words, matcher, m_request.center, 0.01);
            if (found.empty()) continue;
            std::ranges::sort(found, comes_before, &Candidate::rank);
            if (!best.empty() && !comes_before(found.front().rank, best.front().rank)) continue;
            best = std::move(found);
            left_out = part.left_out;
        }
        if (best.empty()) return false;
        add(std::move(best));
        setLeftOut(left_out);
        return true;
    }

    /** @param first The first one of #m_found that this is for */
    void setSearchedText(std::size_t first, const QString &text) {
        for (Candidate &candidate : m_found | std::views::drop(first)) candidate.searched_text = text;
    }
    void setLeftOut(const QStringList &words) { setSearchedText(0, withoutWords(m_request.text, words, m_words)); }

    /** "tesco extra western avenue". Both have to be called like that, otherwise there would nearly always be
     * something.
     * @return Whether there is one */
    bool addWhatAndWhere(const QueryReading &reading, const QueryWords &all) {
        for (qsizetype i = 1; i < std::min(all.words.size(), max_words_to_leave_out); i++) {
            const QueryWords begin = partOf(all, 0, i).words, end = partOf(all, i, all.words.size()).words;
            if (isTooShort(begin) || isTooShort(end)) continue;
            /* the longer one is the one that is more likely missing, then the other one isn't needed */
            const bool is_begin_longer = begin.words.size() > end.words.size();
            if (rowsWith(is_begin_longer ? begin : end).empty() || rowsWith(is_begin_longer ? end : begin).empty())
                continue;
            if (addAtStreet(reading, begin, end) || addAtStreet(reading, end, begin)) return true;
        }
        return false;
    }
    bool addAtStreet(const QueryReading &reading, const QueryWords &what, const QueryWords &where) {
        Candidates streets = named(reading, where, matcherOf(where), m_request.center, same_name);
        std::erase_if(streets, [](const Candidate &candidate) { return candidate.named.type != Type::Street; });
        std::ranges::sort(streets, comes_before, &Candidate::rank);
        if (addShopsIn(streets, what)) return true;
        Candidates found = shopsAt(streets, what);
        if (found.empty()) return false;
        add(std::move(found));
        /* That it is in this street is only assumed, so the user has to see it */
        setLeftOut(where.words);
        return true;
    }

    /* --- what the user gets */

    static QStringList namesOf(const Row &row) {
        return row.brand.isEmpty() ? row.names : row.names + QStringList(row.brand);
    }
    /** @param index In namesOf(). The brand is only a name if there is no other one. */
    static QString nameOf(const Row &row, int index = 0) {
        if (row.names.isEmpty()) return row.brand.isEmpty() ? row.operated_by : row.brand;
        return row.names.value(index, row.names.front());
    }
    static QString contextOf(const QString &district, const QString &town, const QString &county) {
        QStringList ret = {district, town};
        /* a village can be anywhere */
        if (district.isEmpty()) ret += county;
        ret.removeAll(QString());
        ret.removeDuplicates();
        return ret.join(QStringLiteral(", "));
    }

    /** @return The words of all names. They come from the map, so there can be any number of them. */
    static std::vector<QStringList> wordsOfNames(const Candidate &candidate) {
        constexpr qsizetype max_names = 30, max_letters = 200;
        std::vector<QStringList> ret = {normalised_words(candidate.place.name)};
        if (candidate.row->row.type != Type::Street) return ret;
        for (const QString &name :
             candidate.row->row.names.first(std::min(candidate.row->row.names.size(), max_names))) {
            /* "Y Stryd Fawr / Great Darkgate Street" */
            for (const QString &part : name.left(max_letters).split(u'/')) ret.push_back(normalised_words(part));
        }
        return ret;
    }
    /** Whether two names are the same, however they are abbreviated */
    bool isSameName(const QStringList &a, const QStringList &b) const {
        return !a.isEmpty() && std::ranges::equal(a, b, [&](const QString &word, const QString &other) {
            if (word == other) return true;
            const std::vector<PlaceIndex::Word> alternatives = m_words.alternatives(word);
            return std::ranges::find(alternatives, other, &PlaceIndex::Word::text) != alternatives.end();
        });
    }

    /** @brief Whether the user would take two results for the same place */
    bool isSame(const Candidate &a, const Candidate &b) const {
        if (!a.row || !b.row) return false;
        const Row &row = a.row->row, &other = b.row->row;
        const bool is_same_map = a.row->map == b.row->map;
        if (is_same_map && row.id == other.id) return true;
        if (row.type != other.type) return false;
        const double distance = meters_between(row.position, other.position);
        if (row.type == Type::Poi)
            return distance <= same_poi && row.tag == other.tag && isSameName(a.names.front(), b.names.front());
        if (row.type != Type::Street) return false;
        const bool is_same_town = is_same_map && row.town_id == other.town_id;
        if (distance > (is_same_town ? same_street_in_town : same_street)) return false;
        const auto hasName = [&](const Candidate &street, const QStringList &name) {
            return std::ranges::any_of(street.names, [&](const QStringList &one) { return isSameName(one, name); });
        };
        return hasName(a, b.names.front()) || hasName(b, a.names.front());
    }

    /** A street has several rows, one of them can be a short piece with another spelling: "Great Darkgate St." The
     * position and everything else is the one of the most important row, but a house is better than any street. */
    static void merge(Candidate &shown, const Candidate &same) {
        shown.has_numbers |= same.has_numbers;
        const auto isStreet = [](const Candidate &candidate) {
            return candidate.row->row.type == Type::Street && candidate.place.kind != FoundPlace::Kind::House;
        };
        if (!isStreet(shown) || !isStreet(same) || shown.row->map != same.row->map ||
            shown.row->row.id <= same.row->row.id)
            return;
        shown.row = same.row;
        shown.place.position = same.place.position;
    }

    PlaceResults results() {
        PlaceResults ret;
        std::ranges::sort(m_found, comes_before, &Candidate::rank);
        Candidates best;
        for (Candidate &candidate : m_found) {
            if (candidate.row) candidate.names = wordsOfNames(candidate);
            const auto same =
                std::ranges::find_if(best, [&](const Candidate &other) { return isSame(other, candidate); });
            if (same != best.end())
                merge(*same, candidate);
            else if (best.size() < m_request.limit)
                best.push_back(std::move(candidate));
        }
        for (Candidate &candidate : best) ret.places.push_back(toPlace(candidate));
        if (!best.empty() && best.front().category >= 0)
            ret.category = m_categories[static_cast<std::size_t>(best.front().category)];
        if (!best.empty()) ret.corrected_text = best.front().searched_text;
        ret.is_complete = !m_questions.stop().isDue();
        for (const SearchedMap &map : m_maps) {
            const bool has_failed = map.index->failed() || m_questions.isLeftOut(map);
            (has_failed ? ret.failed : ret.searched) += map.name;
            ret.is_complete = ret.is_complete && m_questions.isComplete(map);
        }
        return ret;
    }

    FoundPlace toPlace(Candidate &candidate) const {
        FoundPlace ret = std::move(candidate.place);
        const GeoCoord from = m_request.vehicle.value_or(m_request.center);
        ret.distance = static_cast<int>(std::lround(meters_between(from, ret.position)));
        if (!candidate.row) return ret;

        const Row &row = candidate.row->row;
        ret.ref = {candidate.row->map->map, row.id};
        ret.item = row.item;
        ret.tag = row.tag;
        if (!row.names.isEmpty() && row.names.front() != ret.name) ret.other_name = row.names.front();
        ret.town_row = row.town_id;
        ret.address.district = row.district;
        ret.address.town = row.town;
        if (ret.address.postal.isEmpty()) ret.address.postal = row.postcode;
        if (const Country *country = find_country(row.country.toStdString()))
            ret.address.country = country->localName();
        ret.context = contextOf(row.district, row.town, row.county);
        /* "Newport" doesn't help for the town */
        if (row.type == Type::Place && (ret.context.isEmpty() || ret.context == ret.name))
            ret.context = ret.address.country;
        switch (row.type) {
            case Type::Place:
                ret.kind = FoundPlace::Kind::Town;
                break;
            case Type::Street:
                if (ret.kind != FoundPlace::Kind::House) ret.kind = FoundPlace::Kind::Street;
                ret.address.street = ret.name;
                ret.has_numbers = candidate.has_numbers;
                break;
            case Type::Poi:
                ret.kind = FoundPlace::Kind::Poi;
                ret.address.street = row.street;
                ret.address.house_number = row.house_number;
                /* without a number it is only the closest one */
                ret.address.near_street = !row.street.isEmpty() && row.house_number.isEmpty();
                break;
        }
        return ret;
    }
};

#pragma endregion

}  // namespace

PlaceResults find_places(
    const TextRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop) {
    return Search(request, maps, words, stop).run();
}
