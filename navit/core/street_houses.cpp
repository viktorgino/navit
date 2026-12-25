#include "core/street_houses.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "core/house_numbers.h"
#include "core/place_details.h"
#include "core/place_finder.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/text_normaliser.h"

namespace {

using House = StreetHouses::House;

/* in meters */
/** The next house of a street can be behind a park, but the one in the next village is further away */
constexpr double max_gap = 300;
/** A building and its entrance, or two maps that have the same house */
constexpr double same_house = 50;
/** An estimated number can be so far away from the real house */
constexpr double same_estimated_house = 300;
/** The same house in two maps is at the same position, but they round it */
constexpr double same_position = 5;
/** No street goes on so far on the other side of a border */
constexpr double max_distance_of_map = 5'000;

/** To find out how close two rows are. Even the longest street doesn't need more. */
constexpr std::size_t max_points = 500;
/** A street has a few names, in several languages */
constexpr std::size_t max_questions = 5;
/** A number that differs by more than this isn't near */
constexpr int max_difference = 50;

bool is_digit(QChar c) { return c >= u'0' && c <= u'9'; }

/** @return Whether it is the number of a road, like A 48 or B4265 */
bool is_road_number(const QStringList &name) {
    const QString text = name.join(QString());
    qsizetype i = 0;
    const auto skip = [&](qsizetype most, auto fits) {
        const qsizetype first = i;
        while (i < text.size() && i - first < most && fits(text[i])) i++;
        return i > first;
    };
    const auto is_letter = [](QChar c) { return c.isLetter(); };
    skip(3, is_letter);
    if (!skip(5, is_digit)) return false;
    skip(1, is_letter);
    return i == text.size();
}

/** @return The names of a street without the number of its road: many streets with their own house numbers are on the
 * A 48. Only if it has no other name that is the one. */
std::vector<QStringList> names_of_street(const QStringList &names) {
    std::vector<QStringList> ret = words_of_names(names), roads;
    std::erase(ret, QStringList());
    std::ranges::copy_if(ret, std::back_inserter(roads), is_road_number);
    if (roads.size() < ret.size()) std::erase_if(ret, is_road_number);
    return ret;
}

/** @brief One row of the index that may belong to the street */
struct Piece {
    MapRow found = {}; /**< Without a map for the street of the user, if its map is gone */
    std::vector<QStringList> names = {};
    std::vector<PlaceIndex::House> houses = {};
    std::vector<GeoCoord> points = {}; /**< Where it is: its middle, and some of the houses */
};

/** @brief Finds the rows of one street, see find_street_houses() */
class StreetPieces {
   public:
    StreetPieces(const FoundPlace &street, const SearchWords &words, PlaceQuestions &questions)
        : m_street(street), m_words(words), m_questions(questions) {}

    /** @return The rows of the street, its own one is the first. Empty if no map has it. */
    std::vector<Piece> find() {
        findRows();
        readHouses();
        const auto own = std::ranges::find_if(m_pieces, [&](const Piece &piece) { return isOwn(piece.found); });
        std::vector<Piece> ret;
        if (own != m_pieces.end()) {
            ret.push_back(std::move(*own));
            m_pieces.erase(own);
        }
        else {
            ret.push_back(streetOfUser());
        }
        for (std::size_t i = 0; i < ret.size(); i++) {
            for (auto other = m_pieces.begin(); other != m_pieces.end();) {
                if (m_questions.stop().isDue()) break;
                if (!isSameStreet(ret[i], *other)) {
                    ++other;
                    continue;
                }
                ret.push_back(std::move(*other));
                other = m_pieces.erase(other);
            }
        }
        if (!ret.front().found.map) ret.erase(ret.begin());
        return ret;
    }

   private:
    const FoundPlace &m_street;
    const SearchWords &m_words;
    PlaceQuestions &m_questions;
    std::vector<Piece> m_pieces;

    bool isOwn(const MapRow &found) const {
        return m_street.ref && found.map->map == m_street.ref.map && found.row.id == m_street.ref.row;
    }

    Piece streetOfUser() const {
        const QStringList names = {m_street.name, m_street.other_name};
        Piece ret{.names = names_of_street(names), .points = {m_street.position}};
        ret.found.row.names = names;
        ret.found.row.town = m_street.address.town;
        ret.found.row.position = m_street.position;
        return ret;
    }

    bool hasName(const Piece &piece, const QStringList &name) const {
        return std::ranges::any_of(
            piece.names, [&](const QStringList &one) { return is_same_name(one, name, m_words); });
    }

    /** Each name of the street is another question, a piece of it can have only one of them */
    void findRows() {
        std::vector<QStringList> names;
        const auto add = [&](const std::vector<QStringList> &others) {
            for (const QStringList &name : others) {
                if (!name.isEmpty() && std::ranges::find(names, name) == names.end()) names.push_back(name);
            }
        };
        add(streetOfUser().names);
        const PlaceRef town{.map = m_street.ref.map, .row = m_street.town_row};
        for (std::size_t i = 0; i < std::min(names.size(), max_questions); i++) {
            const QStringList name = names[i];
            const PlaceQuestion question = to_question({.words = name}, m_words, true);
            for (MapRow &found : m_questions.streets(question, m_street.position, max_distance_of_map, town)) {
                Piece piece{.names = names_of_street(found.row.names)};
                if (!hasName(piece, name)) continue;
                const bool is_known = std::ranges::any_of(m_pieces, [&](const Piece &other) {
                    return other.found.map == found.map && other.found.row.id == found.row.id;
                });
                if (is_known) continue;
                if (isOwn(found)) add(piece.names);
                piece.found = std::move(found);
                m_pieces.push_back(std::move(piece));
            }
        }
    }

    /** Only of the rows that can belong to the street: there is a High Street in each town */
    void readHouses() {
        std::vector<const MapRow *> rows;
        std::vector<Piece *> pieces;
        for (Piece &piece : m_pieces) {
            const PlaceIndex::Row &row = piece.found.row;
            const bool is_in_town = !row.town.isEmpty() && row.town == m_street.address.town;
            piece.points = {row.position};
            if (!row.has_numbers) continue;
            if (!is_in_town && meters_between(row.position, m_street.position) > max_distance_of_map) continue;
            rows.push_back(&piece.found);
            pieces.push_back(&piece);
        }
        for (auto &[i, house] : m_questions.houses(rows)) pieces[i]->houses.push_back(std::move(house));
        for (Piece *piece : pieces) {
            const std::size_t step = piece->houses.size() / max_points + 1;
            for (std::size_t i = 0; i < piece->houses.size(); i += step)
                piece->points.push_back(piece->houses[i].position);
        }
    }

    bool isSameStreet(const Piece &a, const Piece &b) const {
        if (std::ranges::none_of(a.names, [&](const QStringList &name) { return hasName(b, name); })) return false;
        const PlaceIndex::Row &row = a.found.row, &other = b.found.row;
        const double distance = meters_between(row.position, other.position);
        /* the same in the list of the results, where only one of them is shown */
        if (distance <= same_street) return true;
        const bool is_same_map = a.found.map == b.found.map;
        const bool is_same_town =
            is_same_map ? row.town_id && row.town_id == other.town_id : !row.town.isEmpty() && row.town == other.town;
        if (is_same_town && (distance <= same_street_in_town || goesOn(a, b))) return true;
        /* without the town on the other side of the border a map can think that the street is in another one */
        return !is_same_map && compareHouses(a, b).same > 0;
    }

    /** Whether the numbers go on from one piece to the other. Two villages in the area of a town can both have a Main
     * Street, but then each of them begins with 1. */
    static bool goesOn(const Piece &a, const Piece &b) {
        const bool is_close = std::ranges::any_of(a.points, [&](const GeoCoord &one) {
            return std::ranges::any_of(
                b.points, [&](const GeoCoord &other) { return meters_between(one, other) <= max_gap; });
        });
        if (!is_close) return false;
        const auto [both, same] = compareHouses(a, b);
        return same > 0 || both < 3 || both * 3 < std::min(a.houses.size(), b.houses.size());
    }

    struct Comparison {
        std::size_t both = 0; /**< How many numbers of the second one are also in the first one */
        std::size_t same = 0; /**< How many of these are the same house */
    };
    static Comparison compareHouses(const Piece &a, const Piece &b) {
        std::unordered_multimap<QString, GeoCoord> numbers;
        for (const PlaceIndex::House &house : a.houses) numbers.emplace(house.number, house.position);
        Comparison ret;
        for (const PlaceIndex::House &house : b.houses) {
            const auto [first, last] = numbers.equal_range(house.number);
            if (first == last) continue;
            ret.both++;
            /* there are only many of them if somebody made the file on purpose */
            int left = 100;
            for (auto other = first; other != last && left > 0; ++other, left--) {
                if (meters_between(other->second, house.position) > same_position) continue;
                ret.same++;
                break;
            }
        }
        return ret;
    }
};

/** @return Nothing if nobody could read it */
std::optional<House> to_house(const PlaceIndex::House &found, std::size_t street) {
    /* nearly all are, and it is much faster */
    const bool is_plain = found.number.size() < 10 && std::ranges::all_of(found.number, [](QChar c) {
                              return is_digit(c) || (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
                          });
    House ret;
    ret.number = is_plain ? found.number : clean_text(found.number);
    ret.postcode = found.postcode;
    ret.position = found.position;
    ret.estimated = found.estimated;
    ret.street = street;
    ret.key = normalised_house_number(ret.number);
    if (ret.key.isEmpty()) return std::nullopt;
    if (!is_digit(ret.key.front())) {
        const QStringList words = normalised_words(ret.number);
        ret.words = u' ' + (words.isEmpty() ? ret.key : words.join(u' '));
    }
    return ret;
}

/** @return The part of a house number before a letter, like `12` of `12a`. Nothing if it doesn't begin with a digit, or
 * if that can't be a real one. */
std::optional<int> number_of(QStringView text) {
    qsizetype digits = 0;
    while (digits < text.size() && is_digit(text[digits])) digits++;
    if (!digits || digits > 9) return std::nullopt;
    return text.first(digits).toInt();
}

/** @return Whether there is a word in a house number, like in `4th Floor` or `1 Priory Court`. Nobody finds a number
 * near these. 12bis and 12ter are normal numbers. */
bool has_word(QStringView text) {
    int letters = 0;
    return std::ranges::any_of(text, [&](QChar c) { return (letters = c.isLetter() ? letters + 1 : 0) > 3; });
}

/** @brief How far away a house is from a number that isn't in the map, the smallest one is the closest */
struct Distance {
    bool is_other_side = true;
    int difference = std::numeric_limits<int>::max();

    auto operator<=>(const Distance &) const = default;
};

/** @param key One or several numbers, like `10`, `10-14` or `10;12` */
Distance distance_between(QStringView key, int number) {
    Distance ret;
    const auto add = [&](int value) {
        const int difference = std::abs(value - number);
        if (difference <= max_difference) ret = std::min(ret, Distance{difference % 2 != 0, difference});
    };
    const auto find = [](QStringView text, auto is_sign) {
        qsizetype i = 0;
        while (i < text.size() && !is_sign(text[i])) i++;
        return i;
    };
    while (!key.isEmpty()) {
        const QStringView one = key.first(find(key, [](QChar c) { return c == u';' || c == u',' || c == u'/'; }));
        key = key.sliced(std::min(one.size() + 1, key.size()));
        const std::optional<int> first = number_of(one);
        if (!first || has_word(one)) continue;
        add(*first);
        const qsizetype sign = find(one, [](QChar c) { return c == u'-' || c == QChar(0x2013); });
        if (sign == one.size()) continue;
        if (const std::optional<int> last = number_of(one.sliced(sign + 1)); last && *last > *first) add(*last);
    }
    return ret;
}

}  // namespace

FoundPlace StreetHouses::placeOf(const House &house) const {
    FoundPlace ret = streets.at(house.street);
    const QString postal = ret.address.postal;
    PlaceFinder::setHouse(
        ret, {.number = house.number,
              .position = house.position,
              .postcode = house.postcode.isEmpty() ? postal : house.postcode,
              .estimated = house.estimated});
    ret.has_numbers = false;
    ret.missing_number.clear();
    ret.distance.reset();
    return ret;
}

StreetHouses find_street_houses(
    const StreetHousesRequest &request, std::span<const SearchedMap> maps, const SearchWords &words,
    const SearchStop &stop) {
    PlaceQuestions questions(maps, stop);
    const std::vector<Piece> pieces = StreetPieces(request.street, words, questions).find();
    StreetHouses ret;
    ret.is_known = !pieces.empty();

    /** With what decides which one of two is better, the best one is the first */
    struct Candidate {
        House house;
        std::tuple<bool, bool, std::size_t> rank;
    };
    std::vector<Candidate> found;
    for (const Piece &piece : pieces) {
        /* all of them have the name that the user has chosen */
        FoundPlace &street = ret.streets.emplace_back();
        street.name = request.street.name;
        street.position = piece.found.row.position;
        describe_row(street, piece.found);
        const std::size_t number = ret.streets.size() - 1;
        for (const PlaceIndex::House &one : piece.houses) {
            if (questions.stop().isDue()) break;
            std::optional<House> house = to_house(one, number);
            if (!house) continue;
            /* the map that has it in its area knows where it is */
            const bool is_outside = maps.size() > 1 && piece.found.map->distanceTo(house->position) > 0;
            found.push_back({std::move(*house), {one.estimated, is_outside, number}});
        }
        if (questions.stop().isCanceled()) return {};
    }
    std::ranges::sort(found, [](const Candidate &a, const Candidate &b) {
        if (a.house.isNumber() != b.house.isNumber()) return a.house.isNumber();
        if (const int order = compare_house_numbers(a.house.key, b.house.key)) return order < 0;
        const auto place = [](const Candidate &one) {
            return std::tuple(one.rank, one.house.position.lat, one.house.position.lng, one.house.number);
        };
        return place(a) < place(b);
    });
    for (std::size_t i = 0; i < found.size() && !questions.stop().isDue();) {
        const std::size_t first = ret.houses.size();
        const QString key = found[i].house.key;
        for (; i < found.size() && found[i].house.key == key && !questions.stop().isDue(); i++) {
            House &house = found[i].house;
            const double limit = house.estimated ? same_estimated_house : same_house;
            /* the last ones are enough, no street has so many houses with the same number */
            constexpr std::size_t max_compared = 20;
            const std::size_t count = std::min(ret.houses.size() - first, max_compared);
            const bool is_there = std::any_of(
                ret.houses.end() - std::ptrdiff_t(count), ret.houses.end(),
                [&](const House &other) { return meters_between(other.position, house.position) <= limit; });
            if (!is_there) ret.houses.push_back(std::move(house));
        }
        const std::span same(ret.houses.begin() + std::ptrdiff_t(first), ret.houses.end());
        if (same.size() < 2) continue;
        const auto postcode_of = [](const House &house) { return house.postcode; };
        const auto district_of = [&](const House &house) {
            const Address &address = ret.streets[house.street].address;
            return address.district.isEmpty() ? address.town : address.district;
        };
        const auto differ = [&](const auto &text) {
            return std::ranges::any_of(same, [&](const House &house) { return text(house) != text(same.front()); });
        };
        if (differ(postcode_of)) {
            for (House &house : same) house.hint = postcode_of(house);
        }
        else if (differ(district_of)) {
            for (House &house : same) house.hint = district_of(house);
        }
    }

    questions.rateMaps();
    ret.is_complete = !questions.stop().isDue();
    for (const SearchedMap &map : maps) {
        if (map.distanceTo(request.street.position) > max_distance_of_map) continue;
        const bool has_failed = map.index->failed() || questions.isLeftOut(map);
        if (has_failed) ret.failed += map.name;
        ret.is_complete = ret.is_complete && !has_failed && questions.isComplete(map);
    }
    return questions.stop().isCanceled() ? StreetHouses() : ret;
}

HouseFilter::HouseFilter(const QString &typed) : m_key(normalised_house_number(typed)) {
    const QStringList words = normalised_words(typed);
    if (!words.isEmpty()) m_words = u' ' + words.join(u' ');
}

bool HouseFilter::matches(const House &house) const {
    if (isEmpty()) return true;
    if (!house.isNumber()) return !m_words.isEmpty() && house.words.contains(m_words);
    return house.key.startsWith(m_key) || fit_of_normalised_number(house.key, m_key) != NumberFit::No;
}

bool HouseFilter::isMeant(const House &house) const {
    if (isEmpty()) return false;
    return house.isNumber() ? fit_of_normalised_number(house.key, m_key) != NumberFit::No : house.words == m_words;
}

bool HouseFilter::isExactly(const House &house) const {
    return !isEmpty() && (house.isNumber() ? house.key == m_key : house.words == m_words);
}

std::optional<std::size_t> HouseFilter::closest(std::span<const House> houses) const {
    const std::optional<int> number = number_of(m_key);
    if (!number) return std::nullopt;
    std::optional<std::size_t> ret;
    /* a real one is better than an estimated one, otherwise the lower one */
    std::pair<Distance, bool> best;
    for (std::size_t i = 0; i < houses.size() && houses[i].isNumber(); i++) {
        const std::pair rank(distance_between(houses[i].key, *number), houses[i].estimated);
        if (rank.first.difference > max_difference || (ret && rank >= best)) continue;
        ret = i;
        best = rank;
    }
    return ret;
}
