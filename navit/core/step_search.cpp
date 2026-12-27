#include "core/step_search.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <string_view>
#include <utility>

#include "core/place_finder.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/search_ranking.h"
#include "core/spelling.h"
#include "core/street_houses.h"
#include "core/text_normaliser.h"

namespace {

using Row = PlaceIndex::Row;
using Type = PlaceIndex::Type;

/** What people call the town of an address. A farm or an island has no streets, and a square is one. */
constexpr std::array<std::string_view, 12> town_tags = {"place=city",     "place=town",          "place=village",
                                                        "place=hamlet",   "place=suburb",        "place=quarter",
                                                        "place=borough",  "place=neighbourhood", "place=municipality",
                                                        "place=district", "place=city_block",    "place=residential"};
/** A town is sometimes there twice: as a point and as an area. In meters. */
constexpr double same_town = 2'000;
/** The words of a map are read in the background, this is only for a slow disk. As in find_places(). */
constexpr std::chrono::seconds max_time_for_vocabulary{3};
/** Several texts can be meant, but not more than the user can look at */
constexpr qsizetype max_corrections = 3;

bool is_town(const Row &row) {
    const QByteArray tag = row.tag.toLatin1();
    return std::ranges::find(town_tags, std::string_view(tag.data(), static_cast<std::size_t>(tag.size()))) !=
           town_tags.end();
}

/** @return The words of a text. Whoever types a space behind the last one has finished it. */
QueryWords words_of(const QString &text) {
    return {.words = normalised_words(text), .last_is_open = !text.isEmpty() && !text.back().isSpace()};
}

class StepSearch {
   public:
    StepSearch(
        const StepRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop)
        : m_request(request), m_maps(maps), m_words(words), m_questions(maps, stop) {}

    StepResults run() {
        switch (m_request.level) {
            case SearchLevel::Country:
                break;
            case SearchLevel::Town:
                findByName(Type::Place);
                break;
            case SearchLevel::Street:
                if (!m_request.parent || !m_request.parent->ref) break;
                m_towns = m_questions.sameIn(m_request.parent->ref, m_request.parent->position);
                if (!m_towns.empty()) findByName(Type::Street);
                break;
            case SearchLevel::HouseNumber:
                if (m_request.parent) findHouses(*m_request.parent);
                /* it has its own questions, and knows itself what has failed */
                return std::move(m_results);
        }
        m_questions.rateMaps();
        m_results.failed = m_request.failed_regions;
        for (const SearchedMap &map : m_maps) {
            if (map.index->failed() || m_questions.isLeftOut(map)) m_results.failed += map.name;
            m_results.is_complete &= m_questions.isComplete(map);
        }
        m_results.failed.removeDuplicates();
        return std::move(m_results);
    }

   private:
    struct Found {
        MapRow row = {};
        NamedResult named = {};
        Rank rank = {};
        bool is_beginning = false; /**< Of a street: its name begins with the text */
        QString name;
        QString text; /**< The corrected one */
    };

    const StepRequest &m_request;
    const std::span<const SearchedMap> m_maps;
    const SearchWords &m_words;
    PlaceQuestions m_questions;
    std::vector<PlaceRef> m_towns; /**< Of the streets: the chosen one in all maps that have it */
    StepResults m_results;

    void findByName(Type type) {
        const QueryWords query = words_of(m_request.text);
        if (query.isEmpty()) return;
        const NameMatcher matcher(query, m_words);
        PlaceQuestion question = to_question(query, m_words, false);
        askForLetters(question, query);
        const PlaceQuestions::StreetRows rows = m_questions.all(question, type, m_towns, m_request.center);
        std::vector<Found> found;
        for (const MapRow &row : rows.rows) {
            if (canBe(row.row) && add(found, row, matcher) && type == Type::Street)
                found.back().is_beginning = beginsWith(found.back().name, query);
        }
        m_results.is_complete = rows.is_complete;
        if (found.empty()) correct(found, query, type);
        show(std::move(found));
    }

    /** A large part of all names has a word that begins with a certain letter, and the index has to put them together
     * from thousands of words. It has them at hand for each two letters. */
    static void askForLetters(PlaceQuestion &question, const QueryWords &query) {
        const QString &letter = query.words.back();
        if (question.words.empty() || !query.last_is_open || letter.size() > 1) return;
        std::vector<PlaceIndex::Word> &alternatives = question.words.back();
        if (!std::erase(alternatives, PlaceIndex::Word{letter, true})) return;
        alternatives.push_back({letter});
        for (const QChar next : QStringView(u"abcdefghijklmnopqrstuvwxyz0123456789"))
            alternatives.push_back({letter + next, true});
    }

    /** Whoever looks for a street in a town mostly begins with the first letter of its name. For a town the size is
     * more important. */
    bool beginsWith(const QString &name, const QueryWords &query) const {
        QStringList words = normalised_words(name);
        while (words.size() > 1 && m_words.small_words.contains(words.front()) && words.front() != query.words.front())
            words.removeFirst();
        return words.join(u' ').startsWith(query.words.join(u' '));
    }

    /** Whether a row can be a result of this step. The index only knows whether it is a place or a street. */
    bool canBe(const Row &row) const {
        if (row.names.isEmpty()) return false;
        if (row.type != Type::Place) return true;
        if (!is_town(row)) return false;
        return m_request.country.isEmpty() || row.country.isEmpty() ||
               row.country.compare(m_request.country, Qt::CaseInsensitive) == 0;
    }

    /** @return Whether the row has the words */
    bool add(std::vector<Found> &found, const MapRow &row, const NameMatcher &matcher, const CorrectedText &text = {})
        const {
        const NameMatch match = matcher.match(row.row.names, row.row.context);
        if (!match.has_all_words || match.similarity < min_similarity) return false;
        Found &ret = found.emplace_back(Found{.row = row, .name = name_of(row.row, match.name), .text = text.text});
        ret.named = {
            .match = match,
            .type = row.row.type,
            .tag = row.row.tag,
            .distance = meters_between(m_request.center, row.row.position)};
        ret.rank = {
            .score = score_with_errors(score_of({}, ret.named), text.penalty),
            .distance = *ret.named.distance,
            .name = ret.name,
            .position = row.row.position,
            .id = row.row.id};
        return true;
    }

    /** Nothing is called like the text, so look for what is similar */
    void correct(std::vector<Found> &found, const QueryWords &query, Type type) {
        const auto can_be_wrong = [](const QString &word) { return allowed_errors(word) > 0; };
        if (m_questions.stop().isDue() || !std::ranges::any_of(query.words, can_be_wrong)) return;
        const std::vector<std::shared_ptr<const Vocabulary>> lists = vocabularies();
        if (lists.empty()) return;
        const Spelling spelling(lists, m_words, m_questions.stop());
        for (const Spelling::Which which : {Spelling::Which::Unknown, Spelling::Which::All}) {
            const std::optional<Spelling::Question> question = spelling.question(query, which);
            if (!question) continue;
            std::map<QStringList, NameMatcher> matchers;
            for (const MapRow &row : m_questions.all(question->question, type, m_towns, m_request.center).rows) {
                if (!canBe(row.row)) continue;
                const std::vector<Spelling::Change> changes = spelling.changesFor(*question, query, row.row);
                if (changes.empty()) continue;
                const QueryWords words = Spelling::apply(query, changes);
                const NameMatcher &matcher = matchers.try_emplace(words.words, words, m_words).first->second;
                add(found, row, matcher, Spelling::apply(m_request.text, query, changes, &row.row));
            }
            if (!found.empty()) break;
        }
        std::ranges::sort(found, comes_before, &Found::rank);
        QStringList texts;
        for (const Found &one : found) {
            if (texts.size() < max_corrections && !texts.contains(one.text, Qt::CaseInsensitive)) texts += one.text;
        }
        std::erase_if(found, [&](const Found &one) { return !texts.contains(one.text, Qt::CaseInsensitive); });
        m_results.corrected_text = texts.value(0);
    }

    /** @return The words of all maps that can be read. Waiting for them doesn't count. */
    std::vector<std::shared_ptr<const Vocabulary>> vocabularies() {
        const auto start = SearchStop::Clock::now();
        const SearchStop stop = m_questions.stop().onlyCanceled().within(max_time_for_vocabulary);
        std::vector<std::shared_ptr<const Vocabulary>> ret;
        for (const SearchedMap &map : m_maps) {
            if (map.index->failed()) continue;
            if (auto words = map.vocabulary ? map.vocabulary(stop) : Vocabulary::read(*map.index, stop))
                ret.push_back(std::move(words));
            else
                m_results.is_complete = false;
        }
        m_questions.addTime(SearchStop::Clock::now() - start);
        return ret;
    }

    /** Whether the user would take two results for the same place */
    bool isSame(const Found &a, const Found &b) const {
        const Row &row = a.row.row, &other = b.row.row;
        const double distance = meters_between(row.position, other.position);
        if (row.type == Type::Place) {
            if (distance > same_town) return false;
        }
        else {
            const bool is_same_town =
                a.row.map == b.row.map ? row.town_id == other.town_id : !row.town.isEmpty() && row.town == other.town;
            if (distance > (is_same_town ? same_street_in_town : same_street)) return false;
        }
        const std::vector<QStringList> name = words_of_names({a.name}), other_name = words_of_names({b.name});
        return is_same_name(name.front(), other_name.front(), m_words);
    }

    void show(std::vector<Found> found) {
        std::ranges::sort(found, comes_before, &Found::rank);
        std::ranges::stable_partition(found, &Found::is_beginning);
        std::vector<Found> shown;
        for (Found &one : found) {
            const auto same = std::ranges::find_if(shown, [&](const Found &other) { return isSame(one, other); });
            if (same != shown.end()) {
                /* the numbers of all pieces are read together, wherever the search for them begins */
                same->row.row.has_numbers |= one.row.hasNumbers();
            }
            else if (shown.size() < m_request.limit) {
                shown.push_back(std::move(one));
            }
            else {
                m_results.is_complete = false;
                break;
            }
        }
        for (const Found &one : shown) {
            FoundPlace place;
            place.name = one.name;
            place.position = one.row.row.position;
            describe_row(place, one.row);
            place.distance = static_cast<int>(*one.named.distance);
            m_results.places.push_back(std::move(place));
        }
    }

    void findHouses(const FoundPlace &street) {
        const StreetHouses found = find_street_houses(
            {.street = street, .failed_regions = m_request.failed_regions, .time_limit = m_request.time_limit}, m_maps,
            m_words, m_questions.stop());
        const HouseFilter filter(m_request.text);
        std::vector<const StreetHouses::House *> fitting;
        for (const StreetHouses::House &house : found.houses) {
            if (filter.matches(house)) fitting.push_back(&house);
        }
        /* 1 is before 1a and 10 anyway, but 12 comes behind 10-14 */
        if (!filter.isEmpty()) {
            std::ranges::stable_sort(fitting, {}, [&](const StreetHouses::House *house) {
                return filter.isExactly(*house) ? 0 : filter.isMeant(*house) ? 1 : 2;
            });
        }
        for (const StreetHouses::House *house : fitting) {
            FoundPlace &place = m_results.places.emplace_back(found.placeOf(*house));
            place.context = house->hint;
        }
        m_results.is_complete = found.is_complete;
        m_results.failed = found.failed;
    }
};

}  // namespace

StepResults find_step(
    const StepRequest &request, std::span<const SearchedMap> maps, const SearchWords &words, const SearchStop &stop) {
    return StepSearch(request, maps, words, stop).run();
}
