#include "core/place_questions.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

#include "core/coordinates.h"
#include "core/text_normaliser.h"

namespace {

/** A name can be written in one word or in several ones: up to this number */
constexpr qsizetype max_joined = 4;
/** A longer word isn't taken apart */
constexpr qsizetype max_split = 16;

/** People leave out the "s" of "St Mary's Church", or write it for "St Mary Street" */
std::optional<QString> withOrWithoutS(const QString &word) {
    const bool is_word = word.size() >= 4 && std::ranges::all_of(word, [](QChar c) { return c.isLetter(); });
    if (!is_word) return std::nullopt;
    return word.endsWith(u's') ? word.chopped(1) : word + u's';
}

/** @return All ways to write a word in two ones. In three only with a small one between them, like "talybont" for
 * Tal-y-bont: there would be too many others. */
QStringList takenApart(const QString &word, const SearchWords &words) {
    constexpr qsizetype max_small = 3, min_beside_small = 3;
    QStringList ret;
    if (word.size() > max_split) return ret;
    for (qsizetype n = 2; n + 2 <= word.size(); n++) {
        const QString first = word.first(n);
        ret += first + u' ' + word.sliced(n);
        for (qsizetype size = 1; size <= max_small && n >= min_beside_small; size++) {
            if (n + size + min_beside_small > word.size()) break;
            const QString small = word.sliced(n, size);
            if (words.small_words.contains(small) || words.near.contains(small))
                ret += first + u' ' + small + u' ' + word.sliced(n + size);
        }
    }
    return ret;
}

/** @return Whether one of the words is the name of the town of a row */
bool isInTown(const PlaceIndex::Row &row, const QStringList &words) {
    return !words.isEmpty() && std::ranges::any_of(row.context, [&](const QString &town) {
        return std::ranges::any_of(normalised_words(town), [&](const QString &word) { return words.contains(word); });
    });
}

/** Add what isn't there yet */
void add(MapRows &rows, const SearchedMap &map, std::vector<PlaceIndex::Row> found) {
    const auto before = static_cast<std::ptrdiff_t>(rows.size());
    for (PlaceIndex::Row &row : found) {
        const auto isSame = [&](const MapRow &other) { return other.map == &map && other.row.id == row.id; };
        if (std::any_of(rows.begin(), rows.begin() + before, isSame)) continue;
        rows.push_back({&map, std::move(row)});
    }
}

}  // namespace

PlaceQuestion to_question(const QueryWords &query, const SearchWords &words, bool exact) {
    PlaceQuestion ret;
    const qsizetype size = query.words.size();
    const auto isSmall = [&](const QString &word) { return words.small_words.contains(word); };
    const bool has_others = !std::ranges::all_of(query.words, isSmall);
    for (qsizetype i = 0; i < size; i++) {
        const QString &word = query.words[i];
        if (has_others && isSmall(word)) continue;
        std::vector<PlaceIndex::Word> &alternatives =
            ret.words.emplace_back(words.alternatives(word, query.last_is_open && i + 1 == size));
        if (exact) continue;
        if (const auto other = withOrWithoutS(word)) alternatives.push_back({*other});
        for (const QString &parts : takenApart(word, words)) alternatives.push_back({parts});
        /* Together with its neighbours. Each of them gets the same word, so a row with it has all of them at once. */
        for (qsizetype begin = std::max<qsizetype>(i - max_joined + 1, 0); begin <= i; begin++) {
            for (qsizetype end = std::max(i + 1, begin + 2); end <= std::min(begin + max_joined, size); end++) {
                QStringList joined = {query.words.sliced(begin, end - begin).join(QString())};
                /* Bridgend has only one "e" of "bridge end" */
                const QString &first = query.words[begin], &second = query.words[begin + 1];
                const bool are_words = first.size() > 1 && second.size() > 1;
                if (end == begin + 2 && are_words && first.back() == second.front()) joined += first + second.sliced(1);
                for (const QString &text : std::as_const(joined))
                    alternatives.push_back({text, query.last_is_open && end == size});
                ret.joined += joined;
            }
        }
    }
    return ret;
}

template <class Question>
std::invoke_result_t<Question, const PlaceIndex &, const SearchStop &> PlaceQuestions::ask(
    const SearchedMap &map, Question question) {
    State &state = m_states[static_cast<std::size_t>(&map - m_maps.data())];
    if (m_stop.isDue() || state.is_left_out) return {};
    const bool has_others = std::ranges::any_of(m_maps, [&](const SearchedMap &other) {
        return &other != &map && !stateOf(other).is_left_out && !other.index->failed();
    });
    const SearchStop stop = has_others ? m_stop.within(m_stop.left() / 2) : m_stop;
    const auto start = SearchStop::Clock::now();
    auto ret = question(*map.index, stop);
    if (m_stop.isCanceled()) return ret;
    state.was_asked = true;
    if (!stop.isDue()) return ret;
    state.was_stopped = true;
    /* Near the end of the time there isn't enough for anybody, that says nothing about this map. But a second slow one,
     * which only has a quarter of the time, has to be noticed. */
    if (SearchStop::Clock::now() - start >= m_time / 5) {
        state.is_slow = true;
        state.is_left_out = has_others;
    }
    return ret;
}

void PlaceQuestions::rateMaps() const {
    if (m_stop.isCanceled()) return;
    for (const SearchedMap &map : m_maps) {
        const State &state = stateOf(map);
        if (state.is_slow)
            map.index->rate(false);
        else if (state.was_asked && !state.was_stopped)
            map.index->rate(true);
    }
}

PlaceQuestions::Found &PlaceQuestions::everywhere(const PlaceQuestion &question, std::optional<PlaceIndex::Type> type) {
    const auto same = std::ranges::find_if(
        m_found, [&](const Found &found) { return found.type == type && found.question == question; });
    if (same != m_found.end()) return *same;
    Found &ret = m_found.emplace_back(question, type);
    for (const SearchedMap &map : m_maps) {
        PlaceIndex::Query query{.words = question.words, .type = type};
        /** @return Whether there may be more */
        const auto hasMore = [&] {
            PlaceIndex::Rows found =
                ask(map, [&](const PlaceIndex &index, const SearchStop &stop) { return index.find(query, stop); });
            add(ret.rows, map, std::move(found.rows));
            return !found.complete;
        };
        if (!hasMore()) continue;
        if (std::ranges::any_of(ret.rows, [&](const MapRow &found) { return isInTown(found.row, question.joined); })) {
            /* All streets and shops of Bridgend have the word that was made of "bridge end". Without it there is still
             * place for what is really called like this. The first one is the word of the user. */
            for (std::vector<PlaceIndex::Word> &alternatives : query.words) {
                const auto isJoined = [&](const PlaceIndex::Word &word) { return question.joined.contains(word.text); };
                alternatives.erase(
                    std::remove_if(alternatives.begin() + 1, alternatives.end(), isJoined), alternatives.end());
            }
            if (!hasMore()) continue;
        }
        ret.incomplete.emplace_back(&map, std::move(query));
    }
    return ret;
}

const MapRows &PlaceQuestions::find(
    const PlaceQuestion &question, std::optional<PlaceIndex::Type> type, const GeoCoord &center) {
    Found &found = everywhere(question, type);
    if (found.incomplete.empty()) return found.rows;
    const auto same = std::ranges::find(found.around, center, &std::pair<GeoCoord, MapRows>::first);
    if (same != found.around.end()) return same->second;
    MapRows &ret = found.around.emplace_back(center, found.rows).second;
    for (auto &[map, query] : found.incomplete) {
        query.around = center;
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.find(query, stop); };
        add(ret, *map, ask(*map, find).rows);
    }
    return ret;
}

const MapRows &PlaceQuestions::nearest(const PlaceIndex::Nearest &query) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap &map : m_maps) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.nearest(query, stop); };
        add(ret, map, ask(map, find).rows);
    }
    std::ranges::stable_sort(
        ret, {}, [&](const MapRow &found) { return meters_between(query.center, found.row.position); });
    if (std::cmp_greater(ret.size(), query.limit)) ret.resize(static_cast<std::size_t>(query.limit));
    return ret;
}

const MapRows &PlaceQuestions::streetsAround(const GeoCoord &center, double distance) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap &map : m_maps) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) {
            return index.streetsAround(center, distance, stop);
        };
        add(ret, map, ask(map, find).rows);
    }
    return ret;
}

std::vector<PlaceQuestions::House> PlaceQuestions::houses(const std::vector<const MapRow *> &streets) {
    std::vector<House> ret;
    for (const SearchedMap &map : m_maps) {
        std::vector<qint64> ids;
        std::unordered_map<qint64, std::size_t> numbers;
        for (std::size_t i = 0; i < streets.size(); i++) {
            if (streets[i]->map != &map || !streets[i]->row.has_numbers) continue;
            ids.push_back(streets[i]->row.id);
            numbers[streets[i]->row.id] = i;
        }
        if (ids.empty()) continue;
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.houses(ids, stop); };
        for (PlaceIndex::House &house : ask(map, find)) {
            const auto street = numbers.find(house.street);
            if (street != numbers.end()) ret.push_back({street->second, std::move(house)});
        }
    }
    return ret;
}

std::optional<PlaceIndex::Postcode> PlaceQuestions::postcode(const QString &code, int length) {
    for (const SearchedMap &map : m_maps) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) {
            return index.postcode(code, length, stop);
        };
        if (auto found = ask(map, find)) return found;
    }
    return std::nullopt;
}

double meters_between(const GeoCoord &a, const GeoCoord &b) {
    constexpr double degree = earth_radius * std::numbers::pi / 180;
    const double east = std::remainder(a.lng - b.lng, 360) * std::cos((a.lat + b.lat) / 360 * std::numbers::pi);
    return degree * std::hypot(a.lat - b.lat, east);
}
