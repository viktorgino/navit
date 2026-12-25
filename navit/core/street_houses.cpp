#include "core/street_houses.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <set>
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
/** The same if they have different postcodes, then one of these is an error */
constexpr double same_house_with_other_postcode = 15;
/** An estimated number can be so far away from the real house */
constexpr double same_estimated_house = 300;
/** The same house in two maps is at the same position, but they round it */
constexpr double same_position = 5;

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
    bool is_from_user = false;         /**< No search has found it, so only what is in the result is known */
};

/** @brief Finds the rows of one street, see find_street_houses() */
class StreetPieces {
   public:
    StreetPieces(
        const FoundPlace &street, std::span<const SearchedMap> maps, const SearchWords &words,
        PlaceQuestions &questions)
        : m_street(street),
          m_words(words),
          m_questions(questions),
          m_names(names_of_street(signsOfUser())),
          m_own_names(m_names) {
        const auto own = std::ranges::find(maps, street.ref.map, &SearchedMap::map);
        if (street.ref && own != maps.end()) m_own_map = &*own;
    }

    /** @return The rows of the street, its own one is the first. Empty if no map has it. */
    std::vector<Piece> find() {
        std::vector<Piece> ret, others;
        std::vector<Piece> found = findByName();
        const auto own = std::ranges::find_if(found, [&](const Piece &piece) { return isOwn(piece.found); });
        if (own != found.end()) {
            ret.push_back(std::move(*own));
            found.erase(own);
        }
        else {
            ret.push_back(streetOfUser());
        }
        readHouses(ret);
        for (std::size_t i = 0; i < ret.size(); i++) {
            if (m_has_too_many) findAround(ret[i], found);
            std::erase_if(found, [&](const Piece &piece) { return !hasRightName(piece); });
            readHouses(found);
            std::ranges::move(found, std::back_inserter(others));
            found.clear();
            for (auto other = others.begin(); other != others.end();) {
                if (m_questions.stop().isDue()) break;
                if (!isSameStreet(ret[i], *other)) {
                    ++other;
                    continue;
                }
                ret.push_back(std::move(*other));
                other = others.erase(other);
            }
        }
        const Piece &first = ret.front();
        if (!first.found.map || (first.is_from_user && first.found.map->index->failed())) ret.erase(ret.begin());
        return ret;
    }
    /** @return Whether there can't be other pieces, unless a map has failed or there was no time */
    bool isComplete() const { return m_is_complete; }

   private:
    const FoundPlace &m_street;
    const SearchWords &m_words;
    PlaceQuestions &m_questions;
    const SearchedMap *m_own_map = nullptr;
    const std::vector<QStringList> m_names; /**< What the user sees: the chosen one, and the one on the signs */
    std::vector<QStringList> m_own_names;   /**< All that the map has for his row, if it was found */
    std::set<std::pair<const SearchedMap *, qint64>> m_known; /**< What was found already */
    bool m_has_too_many = false;                              /**< The search for the name had a limit */
    bool m_is_complete = true;

    bool isOwn(const MapRow &found) const { return found.map == m_own_map && found.row.id == m_street.ref.row; }

    /** The one on the signs is the first */
    QStringList signsOfUser() const {
        return m_street.other_name.isEmpty() ? QStringList{m_street.name}
                                             : QStringList{m_street.other_name, m_street.name};
    }

    /** If its map is still there the houses can be read, whatever a search for the name finds */
    Piece streetOfUser() const {
        Piece ret{.names = m_names, .points = {m_street.position}, .is_from_user = true};
        ret.found.map = m_own_map;
        ret.found.row.id = m_street.ref.row;
        ret.found.row.type = PlaceIndex::Type::Street;
        ret.found.row.names = signsOfUser();
        ret.found.row.town = m_street.address.town;
        ret.found.row.town_id = m_street.town_row;
        ret.found.row.position = m_street.position;
        ret.found.row.has_numbers = m_own_map != nullptr;
        return ret;
    }

    bool contains(const std::vector<QStringList> &names, const QStringList &name) const {
        return std::ranges::any_of(names, [&](const QStringList &one) { return is_same_name(one, name, m_words); });
    }

    /** Streets beside each other can share an old name or one in another language, but they are different ones. So it
     * has to have a name that the user sees, or its signs only have another name of his street. */
    bool hasRightName(const Piece &piece) const {
        if (std::ranges::any_of(m_names, [&](const QStringList &name) { return contains(piece.names, name); }))
            return true;
        const QStringList &names = piece.found.row.names;
        return std::ranges::any_of(
            names_of_street(names.first(std::min<qsizetype>(names.size(), 1))),
            [&](const QStringList &sign) { return contains(m_own_names, sign); });
    }

    void addOwnNames(const std::vector<QStringList> &names) {
        for (const QStringList &name : names) {
            if (std::ranges::find(m_own_names, name) == m_own_names.end()) m_own_names.push_back(name);
        }
    }

    /** Each name of the street is another question, a piece of it can have only one of them */
    std::vector<Piece> findByName() {
        std::vector<Piece> ret;
        const PlaceRef town{.map = m_street.ref.map, .row = m_street.town_row};
        for (std::size_t i = 0; i < std::min(m_own_names.size(), max_questions); i++) {
            const QStringList name = m_own_names[i];
            const PlaceQuestion question = to_question({.words = name}, m_words, true);
            PlaceQuestions::StreetRows found =
                m_questions.streets(question, m_street.position, max_distance_of_map, town);
            if (!found.is_complete) m_has_too_many = true;
            for (MapRow &row : found.rows) {
                Piece piece{.names = names_of_street(row.row.names)};
                if (!contains(piece.names, name) || !m_known.emplace(row.map, row.row.id).second) continue;
                if (isOwn(row)) addOwnNames(piece.names);
                piece.found = std::move(row);
                ret.push_back(std::move(piece));
            }
        }
        return ret;
    }

    /** @brief The same if too many streets have the words of the name: all streets with houses beside a piece are read
     * @param ret Gets the ones that aren't known yet, with any name */
    void findAround(Piece &piece, std::vector<Piece> &ret) {
        const GeoCoord center = piece.found.row.position;
        double distance = same_street_in_town;
        for (const GeoCoord &point : piece.points) distance = std::max(distance, meters_between(center, point));
        PlaceQuestions::StreetRows found = m_questions.streetsWithHouses(center, distance + max_gap);
        if (!found.is_complete) m_is_complete = false;
        for (MapRow &row : found.rows) {
            const std::vector<QStringList> names = names_of_street(row.row.names);
            if (piece.is_from_user && isOwn(row)) {
                addOwnNames(names);
                piece.names = names;
                piece.found = std::move(row);
                piece.is_from_user = false;
            }
            else if (!isOwn(row) && m_known.emplace(row.map, row.row.id).second) {
                ret.push_back({.found = std::move(row), .names = names});
            }
        }
    }

    /** Only of the rows that can belong to the street: there is a High Street in each town */
    void readHouses(std::vector<Piece> &all) {
        std::vector<const MapRow *> rows;
        std::vector<Piece *> pieces;
        for (Piece &piece : all) {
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
        /* there are only many with the same number if somebody made the file on purpose */
        constexpr std::size_t max_compared = 100;
        std::unordered_map<QString, std::vector<GeoCoord>> numbers;
        for (const PlaceIndex::House &house : a.houses) {
            std::vector<GeoCoord> &positions = numbers[house.number];
            if (positions.size() < max_compared) positions.push_back(house.position);
        }
        Comparison ret;
        for (const PlaceIndex::House &house : b.houses) {
            const auto found = numbers.find(house.number);
            if (found == numbers.end()) continue;
            ret.both++;
            const bool is_there = std::ranges::any_of(found->second, [&](const GeoCoord &other) {
                return meters_between(other, house.position) <= same_position;
            });
            if (is_there) ret.same++;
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

/** @brief How far away a house is from a number that isn't in the map, the smallest one is the closest */
struct Distance {
    bool is_other_side = true;
    int difference = std::numeric_limits<int>::max();

    auto operator<=>(const Distance &) const = default;
};

/** @param key One or several numbers, like `10`, `10-14` or `10;12`. Nobody finds a number near `4th Floor`. */
Distance distance_between(const QString &key, int number) {
    Distance ret;
    const auto add = [&](int value) {
        const int difference = std::abs(value - number);
        if (difference <= max_difference) ret = std::min(ret, Distance{difference % 2 != 0, difference});
    };
    for (const HouseNumbers &one : split_house_numbers(key)) {
        add(one.first.number);
        add(one.last.number);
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
    StreetPieces finder(request.street, maps, words, questions);
    const std::vector<Piece> pieces = finder.find();
    StreetHouses ret;
    ret.is_known = !pieces.empty();

    /** With what decides which one of two is better, the best one is the first */
    struct Candidate {
        House house;
        std::tuple<bool, bool, std::size_t> rank;
    };
    std::vector<Candidate> found;
    const std::vector<QStringList> chosen = words_of_names({request.street.name});
    const auto isChosen = [&](const QStringList &name) {
        return std::ranges::any_of(chosen, [&](const QStringList &one) { return is_same_name(one, name, words); });
    };
    for (const Piece &piece : pieces) {
        FoundPlace &street = ret.streets.emplace_back();
        if (piece.is_from_user) {
            street = request.street;
        }
        else {
            /* the one that the user has chosen, if it is a name of this piece: the address has to exist */
            const QStringList &names = piece.found.row.names;
            street.name = std::ranges::any_of(words_of_names(names), isChosen) ? request.street.name : names.value(0);
            street.position = piece.found.row.position;
            describe_row(street, piece.found);
        }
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
            return std::tie(one.rank, one.house.position.lat, one.house.position.lng, one.house.number);
        };
        return place(a) < place(b);
    });
    for (std::size_t i = 0; i < found.size() && !questions.stop().isDue();) {
        const std::size_t first = ret.houses.size();
        const QString key = found[i].house.key;
        for (; i < found.size() && found[i].house.key == key && !questions.stop().isDue(); i++) {
            House &house = found[i].house;
            const auto isSame = [&](const House &other) {
                const bool has_other_postcode =
                    !house.postcode.isEmpty() && !other.postcode.isEmpty() && house.postcode != other.postcode;
                const double limit = house.estimated      ? same_estimated_house
                                     : has_other_postcode ? same_house_with_other_postcode
                                                          : same_house;
                return meters_between(other.position, house.position) <= limit;
            };
            /* the last ones are enough, no street has so many houses with the same number */
            constexpr std::size_t max_compared = 20;
            const std::size_t count = std::min(ret.houses.size() - first, max_compared);
            const bool is_there = std::any_of(ret.houses.end() - std::ptrdiff_t(count), ret.houses.end(), isSame);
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
    ret.failed = request.failed_regions;
    ret.is_complete = ret.is_known && ret.failed.isEmpty() && finder.isComplete() && !questions.stop().isDue();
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
    if (house.key.startsWith(m_key) || fit_of_normalised_number(house.key, m_key) != NumberFit::No) return true;
    /* 15 can also become a part of 13 & 150 */
    const auto begins = [&](const HouseNumber &one) {
        return QString::number(one.number).append(one.letters).startsWith(m_key);
    };
    const bool is_plain = std::ranges::all_of(house.key, is_digit);
    return !is_plain && std::ranges::any_of(split_house_numbers(house.key), [&](const HouseNumbers &numbers) {
        return begins(numbers.first) || begins(numbers.last);
    });
}

bool HouseFilter::isMeant(const House &house) const {
    if (isEmpty()) return false;
    return house.isNumber() ? fit_of_normalised_number(house.key, m_key) >= NumberFit::OneOfSeveral
                            : house.words == m_words;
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
