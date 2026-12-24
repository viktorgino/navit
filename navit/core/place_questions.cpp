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
        for (qsizetype n = 2; n + 2 <= word.size() && word.size() <= max_split; n++)
            alternatives.push_back({word.first(n) + u' ' + word.sliced(n)});
        /* Together with its neighbours. Each of them gets the same word, so a row with it has all of them at once. */
        for (qsizetype begin = std::max<qsizetype>(i - max_joined + 1, 0); begin <= i; begin++) {
            for (qsizetype end = std::max(i + 1, begin + 2); end <= std::min(begin + max_joined, size); end++) {
                QStringList joined = {query.words.sliced(begin, end - begin).join(QString())};
                /* Bridgend has only one "e" of "bridge end" */
                const QString &first = query.words[begin], &second = query.words[begin + 1];
                if (end == begin + 2 && first.back() == second.front()) joined += first + second.sliced(1);
                for (const QString &text : std::as_const(joined))
                    alternatives.push_back({text, query.last_is_open && end == size});
                ret.joined += joined;
            }
        }
    }
    return ret;
}

const MapRows &PlaceQuestions::find(
    const PlaceQuestion &question, std::optional<PlaceIndex::Type> type, const GeoCoord &center) {
    const auto same = std::ranges::find_if(m_found, [&](const Found &found) {
        return found.type == type && found.center == center && found.question == question;
    });
    if (same != m_found.end()) return same->rows;
    MapRows &ret = m_found.emplace_back(question, type, center).rows;
    for (const SearchedMap &map : m_maps) {
        PlaceIndex::Query query{.words = question.words, .type = type};
        /** @return Whether there may be more */
        const auto ask = [&] {
            if (m_stop.isDue()) return false;
            PlaceIndex::Rows found = map.index->find(query, m_stop);
            add(ret, map, std::move(found.rows));
            return !found.complete;
        };
        if (!ask()) continue;
        if (std::ranges::any_of(ret, [&](const MapRow &found) { return isInTown(found.row, question.joined); })) {
            /* All streets and shops of Bridgend have the word that was made of "bridge end". Without it there is still
             * place for what is really called like this. */
            for (std::vector<PlaceIndex::Word> &alternatives : query.words) {
                std::erase_if(alternatives, [&](const PlaceIndex::Word &word) {
                    return alternatives.size() > 1 && question.joined.contains(word.text);
                });
            }
            if (!ask()) continue;
        }
        query.around = center;
        ask();
    }
    return ret;
}

const MapRows &PlaceQuestions::nearest(const PlaceIndex::Nearest &query) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap &map : m_maps) {
        if (!m_stop.isDue()) add(ret, map, map.index->nearest(query, m_stop).rows);
    }
    std::ranges::stable_sort(
        ret, {}, [&](const MapRow &found) { return meters_between(query.center, found.row.position); });
    if (std::cmp_greater(ret.size(), query.limit)) ret.resize(static_cast<std::size_t>(query.limit));
    return ret;
}

const MapRows &PlaceQuestions::streetsAround(const GeoCoord &center, double distance) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap &map : m_maps) {
        if (!m_stop.isDue()) add(ret, map, map.index->streetsAround(center, distance, m_stop).rows);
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
        if (ids.empty() || m_stop.isDue()) continue;
        for (PlaceIndex::House &house : map.index->houses(ids, m_stop)) {
            const auto street = numbers.find(house.street);
            if (street != numbers.end()) ret.push_back({street->second, std::move(house)});
        }
    }
    return ret;
}

std::optional<PlaceIndex::Postcode> PlaceQuestions::postcode(const QString &code, int length) {
    for (const SearchedMap &map : m_maps) {
        if (m_stop.isDue()) break;
        if (auto found = map.index->postcode(code, length, m_stop)) return found;
    }
    return std::nullopt;
}

double meters_between(const GeoCoord &a, const GeoCoord &b) {
    constexpr double degree = earth_radius * std::numbers::pi / 180;
    const double east = std::remainder(a.lng - b.lng, 360) * std::cos((a.lat + b.lat) / 360 * std::numbers::pi);
    return degree * std::hypot(a.lat - b.lat, east);
}
