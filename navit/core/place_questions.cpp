#include "core/place_questions.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>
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

/** @return Whether a map knows more about something than the map of its double */
bool isBetter(const MapRow &a, const MapRow &b) {
    const auto rank = [](const MapRow &found) {
        const PlaceIndex::Row &row = found.row;
        const int details = !row.town.isEmpty() + !row.street.isEmpty() + !row.house_number.isEmpty() +
                            !row.brand.isEmpty() + row.has_numbers;
        return std::tuple(
            found.map->distanceTo(row.position) == 0, details, row.names.size(),
            found.map->package ? found.map->package->build : 0);
    };
    return rank(a) > rank(b);
}

/** A map has everything in its area, but also what is up to 100 m outside of it. In meters. */
constexpr double max_outside_of_area = 200;
/** What is further away isn't better than anything else because of that, see search_ranking.cpp */
constexpr double max_distance_around = 60'000;

}  // namespace

bool is_double(const MapRow &a, const MapRow &b) {
    if (a.map == b.map) return a.row.id == b.row.id;
    if (a.row.type != b.row.type) return false;
    if (a.row.osm || b.row.osm) return a.row.osm == b.row.osm;
    constexpr double same_position = 5;
    return a.row.type == PlaceIndex::Type::Street && a.row.names.value(0) == b.row.names.value(0) &&
           meters_between(a.row.position, b.row.position) <= same_position;
}

void add_row(MapRows &rows, MapRow row) {
    const auto same = std::ranges::find_if(rows, [&](const MapRow &other) { return is_double(row, other); });
    if (same == rows.end()) {
        rows.push_back(std::move(row));
        return;
    }
    if (same->map == row.map) return;
    if (isBetter(row, *same)) std::swap(row, *same);
    std::vector<std::pair<const SearchedMap *, qint64>> &doubles = same->doubles_with_numbers;
    if (doubles.empty()) doubles = std::move(row.doubles_with_numbers);
    /* a map is asked again for what is close */
    const std::pair other(row.map, row.row.id);
    if (row.row.has_numbers && std::ranges::find(doubles, other) == doubles.end()) doubles.push_back(other);
}

/** Add what isn't there yet. A map never has something twice in one answer. */
static void add(MapRows &rows, const SearchedMap &map, std::vector<PlaceIndex::Row> found) {
    const bool is_first = rows.empty();
    rows.reserve(rows.size() + found.size());
    for (PlaceIndex::Row &row : found) {
        if (is_first)
            rows.push_back({&map, std::move(row)});
        else
            add_row(rows, {&map, std::move(row)});
    }
}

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

std::vector<const SearchedMap *> PlaceQuestions::mapsAround(const GeoCoord &center, double distance) {
    auto known = std::ranges::find(m_distances, center, &std::pair<GeoCoord, std::vector<double>>::first);
    if (known == m_distances.end()) {
        std::vector<double> distances;
        for (const SearchedMap &map : m_maps) distances.push_back(map.distanceTo(center));
        known = m_distances.emplace(m_distances.end(), center, std::move(distances));
    }
    const std::vector<double> &distances = known->second;
    const auto distanceOf = [&](const SearchedMap *map) {
        return distances[static_cast<std::size_t>(map - m_maps.data())];
    };
    std::vector<const SearchedMap *> ret;
    for (const SearchedMap &map : m_maps) {
        if (distanceOf(&map) <= distance + max_outside_of_area) ret.push_back(&map);
    }
    std::ranges::stable_sort(ret, {}, distanceOf);
    return ret;
}

const MapRows &PlaceQuestions::find(
    const PlaceQuestion &question, std::optional<PlaceIndex::Type> type, const GeoCoord &center) {
    Found &found = everywhere(question, type);
    if (found.incomplete.empty()) return found.rows;
    const auto same = std::ranges::find(found.around, center, &std::pair<GeoCoord, MapRows>::first);
    if (same != found.around.end()) return same->second;
    MapRows &ret = found.around.emplace_back(center, found.rows).second;
    for (const SearchedMap *map : mapsAround(center, max_distance_around)) {
        const auto incomplete =
            std::ranges::find(found.incomplete, map, &std::pair<const SearchedMap *, PlaceIndex::Query>::first);
        if (incomplete == found.incomplete.end()) continue;
        PlaceIndex::Query &query = incomplete->second;
        query.around = center;
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.find(query, stop); };
        add(ret, *map, ask(*map, find).rows);
    }
    return ret;
}

const MapRows &PlaceQuestions::nearest(const PlaceIndex::Nearest &query) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap *map : mapsAround(query.center, query.distance)) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.nearest(query, stop); };
        add(ret, *map, ask(*map, find).rows);
    }
    std::ranges::stable_sort(
        ret, {}, [&](const MapRow &found) { return meters_between(query.center, found.row.position); });
    if (std::cmp_greater(ret.size(), query.limit)) ret.resize(static_cast<std::size_t>(query.limit));
    return ret;
}

const MapRows &PlaceQuestions::streetsAround(const GeoCoord &center, double distance) {
    MapRows &ret = m_around.emplace_back();
    for (const SearchedMap *map : mapsAround(center, distance)) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) {
            return index.streetsAround(center, distance, stop);
        };
        add(ret, *map, ask(*map, find).rows);
    }
    return ret;
}

PlaceQuestions::StreetRows PlaceQuestions::streets(
    const PlaceQuestion &question, const GeoCoord &center, double distance, const PlaceRef &town) {
    /* many towns have a High Street */
    constexpr int max_rows = 100;
    StreetRows ret;
    for (const SearchedMap *map : mapsAround(center, distance)) {
        /** @return Whether these are all */
        const auto add = [&](PlaceIndex::Query query) {
            query.words = question.words;
            query.type = PlaceIndex::Type::Street;
            query.limit = max_rows;
            const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.find(query, stop); };
            PlaceIndex::Rows found = ask(*map, find);
            for (PlaceIndex::Row &row : found.rows) {
                const bool is_known = std::ranges::any_of(
                    ret.rows, [&](const MapRow &other) { return other.map == map && other.row.id == row.id; });
                if (!is_known) ret.rows.push_back({map, std::move(row)});
            }
            return found.complete;
        };
        /* what is only missing here is far away */
        if (map->map == town.map && town.row) add({.words = {}, .town = town.row});
        ret.is_complete &= add({.words = {}, .around = center});
    }
    return ret;
}

PlaceQuestions::StreetRows PlaceQuestions::streetsWithHouses(const GeoCoord &center, double distance) {
    StreetRows ret;
    for (const SearchedMap *map : mapsAround(center, distance)) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) {
            return index.streetsAround(center, distance, stop);
        };
        PlaceIndex::Rows found = ask(*map, find);
        for (PlaceIndex::Row &row : found.rows) ret.rows.push_back({map, std::move(row)});
        ret.is_complete &= found.complete;
    }
    return ret;
}

PlaceQuestions::StreetRows PlaceQuestions::all(
    const PlaceQuestion &question, PlaceIndex::Type type, std::span<const PlaceRef> towns, const GeoCoord &center) {
    constexpr int first_rows = 100, max_rows = 1000;
    StreetRows ret;
    const auto add = [&](const SearchedMap &map, PlaceIndex::Query query) {
        query.words = question.words;
        query.type = type;
        query.limit = first_rows;
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.find(query, stop); };
        PlaceIndex::Rows found = ask(map, find);
        if (!found.complete && !m_stop.isDue()) {
            /* If the disk is slow the first ones have to be enough. The map can't help it that there are so many. */
            const std::vector<State> states = m_states;
            query.limit = max_rows;
            PlaceIndex::Rows more = ask(map, find);
            if (more.rows.size() > found.rows.size()) found = std::move(more);
            m_states = states;
        }
        ::add(ret.rows, map, std::move(found.rows));
        return found.complete;
    };
    if (type == PlaceIndex::Type::Street) {
        for (const PlaceRef &town : towns) {
            const auto map = std::ranges::find(m_maps, town.map, &SearchedMap::map);
            if (map != m_maps.end()) ret.is_complete &= add(*map, {.words = {}, .town = town.row});
        }
        return ret;
    }
    for (const SearchedMap &map : m_maps) {
        if (add(map, {})) continue;
        ret.is_complete = false;
        if (map.distanceTo(center) <= max_distance_around) add(map, {.words = {}, .around = center});
    }
    return ret;
}

std::vector<PlaceRef> PlaceQuestions::sameIn(const PlaceRef &place, const GeoCoord &position) {
    const auto own = std::ranges::find(m_maps, place.map, &SearchedMap::map);
    if (own == m_maps.end()) return {};
    const PlaceIndex::Rows rows =
        ask(*own, [&](const PlaceIndex &index, const SearchStop &stop) { return index.rows({&place.row, 1}, stop); });
    if (rows.rows.empty()) return {};
    const MapRow wanted{&*own, rows.rows.front()};
    std::vector<PlaceRef> ret{place};
    for (const SearchedMap *map : mapsAround(position, 0)) {
        if (map == wanted.map) continue;
        const PlaceIndex::Nearest around{.center = position, .distance = 100, .type = PlaceIndex::Type::Place};
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) { return index.nearest(around, stop); };
        for (PlaceIndex::Row &row : ask(*map, find).rows) {
            const MapRow other{map, std::move(row)};
            if (is_double(wanted, other)) ret.push_back({map->map, other.row.id});
        }
    }
    return ret;
}

std::vector<PlaceQuestions::House> PlaceQuestions::houses(const std::vector<const MapRow *> &streets) {
    std::vector<House> ret;
    for (const SearchedMap &map : m_maps) {
        std::vector<qint64> ids;
        std::unordered_map<qint64, std::size_t> numbers;
        for (std::size_t i = 0; i < streets.size(); i++) {
            const auto add = [&](const SearchedMap *owner, qint64 id) {
                if (owner != &map) return;
                ids.push_back(id);
                numbers[id] = i;
            };
            if (streets[i]->row.has_numbers) add(streets[i]->map, streets[i]->row.id);
            for (const auto &[owner, id] : streets[i]->doubles_with_numbers) add(owner, id);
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
    std::optional<PlaceIndex::Postcode> ret;
    std::pair<int, bool> best;
    for (const SearchedMap &map : m_maps) {
        const auto find = [&](const PlaceIndex &index, const SearchStop &stop) {
            return index.postcode(code, length, stop);
        };
        auto found = ask(map, find);
        if (!found) continue;
        const std::pair rank(found->count, map.distanceTo(found->position) == 0);
        if (ret && rank <= best) continue;
        ret = std::move(found);
        best = rank;
    }
    return ret;
}

double meters_between(const GeoCoord &a, const GeoCoord &b) {
    constexpr double degree = earth_radius * std::numbers::pi / 180;
    const double east = std::remainder(a.lng - b.lng, 360) * std::cos((a.lat + b.lat) / 360 * std::numbers::pi);
    return degree * std::hypot(a.lat - b.lat, east);
}
