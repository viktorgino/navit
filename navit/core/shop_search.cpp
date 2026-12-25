#include "core/shop_search.h"

#include <algorithm>
#include <iterator>

#include "core/text_normaliser.h"

using Type = PlaceIndex::Type;
using Kind = QueryReading::Kind;

/** "tesco extra western avenue": a street has its position in its middle. In meters. */
static constexpr double max_distance_of_where = 2'000;
/** The entrance or the building of a shop, and the house that has its number */
static constexpr double max_distance_of_house = 200;
/** Streets where a shop is searched, each one can be another question */
static constexpr std::size_t max_streets_with_shops = 8;
/** "Tesco, Unit 5, 12 High Street, Cardiff": lines before the address */
static constexpr int max_lines_before_address = 3;

Candidates ShopSearch::shopsAt(const Candidates &places, const QueryWords &shop) {
    if (is_too_short(shop)) return {};
    const NameMatcher matcher = m_finder.matcherOf(shop);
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
            m_finder.named({.kind = Kind::Name, .name = shop}, shop, matcher, center, min_similarity_near_place);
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

bool ShopSearch::isAt(const Candidate &shop, const Candidate &place) const {
    if (place.place.kind == FoundPlace::Kind::House)
        return meters_between(shop.place.position, place.place.position) <= max_distance_of_house;
    const QStringList street = normalised_words(shop.row->row.street);
    return std::ranges::any_of(
        place.row->row.names, [&](const QString &name) { return m_finder.isSameName(street, normalised_words(name)); });
}

Candidates ShopSearch::shopsIn(const Candidates &streets, const QueryWords &name) {
    Candidates shops = shopsAt(streets, name);
    const auto isThere = [&](const Candidate &shop) {
        return std::ranges::any_of(streets, [&](const Candidate &street) { return isAt(shop, street); });
    };
    /* the ones that are only close have another address */
    if (shops.empty() || !isThere(shops.front())) return {};
    return shops;
}

std::optional<ShopSearch::Found> ShopSearch::behindName(QStringView text) {
    const auto lineEnd = [](QStringView lines) { return std::ranges::find_if(lines, is_between_lines); };
    QStringView address = text;
    for (int i = 0; i < max_lines_before_address; i++) {
        const auto end = lineEnd(address);
        if (end == address.end()) return std::nullopt;
        address = address.sliced(end - address.begin() + 1);
        for (const QueryReading &reading : parse_query(address, m_finder.words())) {
            const Candidates streets = streetsOf(reading);
            if (streets.empty()) continue;
            const QueryWords name{normalised_words(text.first(lineEnd(text) - text.begin()))};
            if (Candidates shops = shopsIn(streets, name); !shops.empty()) return Found{std::move(shops)};
            /* The first line can also be the town with a typing error: "Porthmadgo, High Street 53" */
            return Found{
                streetsWith(reading, m_finder.matcherOf({normalised_words(text)}), any_similarity),
                address.toString().simplified()};
        }
    }
    return std::nullopt;
}

Candidates ShopSearch::streetsOf(const QueryReading &reading) {
    const bool is_name = reading.kind == Kind::Name && reading.place.isEmpty();
    if (reading.is_first_line || !(is_name || reading.kind == Kind::Address) || is_too_short(reading.name)) return {};
    /* without a number it has to be called like this, "Newport" isn't the Newport Road */
    Candidates ret =
        streetsWith(reading, m_finder.matcherOf(reading.name), is_name ? same_name : min_similarity_of_place);
    std::erase_if(ret, [](const Candidate &candidate) { return !candidate.named.match.has_all_words; });
    std::ranges::sort(ret, comes_before, &Candidate::rank);
    return ret;
}

Candidates ShopSearch::streetsWith(const QueryReading &reading, const NameMatcher &matcher, double min) {
    const auto postcode = m_finder.postcodeOf(reading);
    if (reading.postcode && !postcode) return {};
    const GeoCoord center = postcode ? postcode->place.position : m_finder.center();
    Candidates ret = PlaceFinder::near(postcode, reading, m_finder.named(reading, reading.name, matcher, center, min));
    std::erase_if(ret, [](const Candidate &candidate) { return candidate.named.type != Type::Street; });
    return ret;
}

std::optional<ShopSearch::Found> ShopSearch::whatAndWhere(const QueryReading &reading, const QueryWords &all) {
    for (qsizetype i = 1; i < std::min(all.words.size(), max_words_to_leave_out); i++) {
        const QueryWords begin = part_of(all, 0, i).words, end = part_of(all, i, all.words.size()).words;
        if (is_too_short(begin) || is_too_short(end)) continue;
        /* the longer one is the one that is more likely missing, then the other one isn't needed */
        const bool is_begin_longer = begin.words.size() > end.words.size();
        if (m_finder.rowsWith(is_begin_longer ? begin : end).empty() ||
            m_finder.rowsWith(is_begin_longer ? end : begin).empty())
            continue;
        if (auto found = atStreet(reading, begin, end)) return found;
        if (auto found = atStreet(reading, end, begin)) return found;
    }
    return std::nullopt;
}

std::optional<ShopSearch::Found> ShopSearch::atStreet(
    const QueryReading &reading, const QueryWords &what, const QueryWords &where) {
    Candidates streets = m_finder.named(reading, where, m_finder.matcherOf(where), m_finder.center(), same_name);
    std::erase_if(streets, [](const Candidate &candidate) { return candidate.named.type != Type::Street; });
    std::ranges::sort(streets, comes_before, &Candidate::rank);
    if (Candidates shops = shopsIn(streets, what); !shops.empty()) return Found{std::move(shops)};
    Candidates close = shopsAt(streets, what);
    if (close.empty()) return std::nullopt;
    /* That it is in this street is only assumed, so the user has to see it */
    return Found{.places = std::move(close), .left_out = where.words};
}
