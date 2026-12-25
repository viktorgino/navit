#include "core/place_finder.h"

#include <algorithm>
#include <ranges>
#include <set>
#include <tuple>

#include "core/countries.h"
#include "core/text_normaliser.h"

using Row = PlaceIndex::Row;
using Type = PlaceIndex::Type;
using Kind = QueryReading::Kind;

/** Streets whose house numbers are read. The best ones have to be enough, each list takes time. */
static constexpr std::size_t max_streets_with_numbers = 40;
/** A street that has a postcode, in meters. It can be long, but the next town has a High Street as well. */
static constexpr double max_distance_of_street = 3'000;

bool is_too_short(const QueryWords &query) {
    constexpr char16_t first_east_asian = 0x2E80; /* one of these can be a whole name */
    return query.isEmpty() || (query.last_is_open && query.words.size() == 1 && query.words.front().size() == 1 &&
                               query.words.front().front() < QChar(first_east_asian));
}

NumberFit fit_of_number(const QString &number, const QString &typed) {
    return fit_of_normalised_number(normalised_house_number(number), typed);
}

NumberFit fit_of_normalised_number(const QString &house, const QString &typed) {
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

PartOfWords part_of(const QueryWords &all, qsizetype begin, qsizetype end) {
    const bool is_end = end == all.words.size() && begin < end;
    return {
        {all.words.sliced(begin, end - begin), all.last_is_open && is_end},
        all.words.first(begin) + all.words.sliced(end)};
}

QStringList names_of(const Row &row) { return row.brand.isEmpty() ? row.names : row.names + QStringList(row.brand); }

QString name_of(const Row &row, int index) {
    if (row.names.isEmpty()) return row.brand.isEmpty() ? row.operated_by : row.brand;
    return row.names.value(index, row.names.front());
}

std::vector<QStringList> words_of_names(const QStringList &names) {
    constexpr qsizetype max_names = 30, max_letters = 200;
    std::vector<QStringList> ret;
    for (const QString &name : names.first(std::min(names.size(), max_names))) {
        for (const QString &part : name.left(max_letters).split(u'/')) ret.push_back(normalised_words(part));
    }
    return ret;
}

bool is_same_name(const QStringList &a, const QStringList &b, const SearchWords &words) {
    return !a.isEmpty() && std::ranges::equal(a, b, [&](const QString &word, const QString &other) {
        if (word == other) return true;
        const std::vector<PlaceIndex::Word> alternatives = words.alternatives(word);
        return std::ranges::find(alternatives, other, &PlaceIndex::Word::text) != alternatives.end();
    });
}

QString context_of(const QString &district, const QString &town, const QString &county) {
    QStringList ret = {district, town};
    /* a village can be anywhere */
    if (district.isEmpty()) ret += county;
    ret.removeAll(QString());
    ret.removeDuplicates();
    return ret.join(QStringLiteral(", "));
}

void describe_row(FoundPlace &place, const MapRow &found) {
    const Row &row = found.row;
    place.ref = {found.map->map, row.id};
    place.item = row.item;
    place.tag = row.tag;
    if (!row.names.isEmpty() && row.names.front() != place.name) place.other_name = row.names.front();
    place.town_row = row.town_id;
    place.address.district = row.district;
    place.address.town = row.town;
    if (place.address.postal.isEmpty()) place.address.postal = row.postcode;
    if (const Country *country = find_country(row.country.toStdString())) place.address.country = country->localName();
    place.context = context_of(row.district, row.town, row.county);
    /* "Newport" doesn't help for the town */
    if (row.type == Type::Place && (place.context.isEmpty() || place.context == place.name))
        place.context = place.address.country;
    switch (row.type) {
        case Type::Place:
            place.kind = FoundPlace::Kind::Town;
            break;
        case Type::Street:
            if (place.kind != FoundPlace::Kind::House) place.kind = FoundPlace::Kind::Street;
            place.address.street = place.name;
            place.has_numbers = found.hasNumbers();
            break;
        case Type::Poi:
            place.kind = FoundPlace::Kind::Poi;
            place.address.street = row.street;
            place.address.house_number = row.house_number;
            /* without a number it is only the closest one */
            place.address.near_street = !row.street.isEmpty() && row.house_number.isEmpty();
            break;
    }
}

QStringList PlaceFinder::tagsOf(const QStringList &categories) const {
    QStringList ret;
    for (const QString &id : categories) {
        if (const SearchCategory *category = m_words.category(id)) ret += category->tags;
    }
    return ret;
}

const MapRows &PlaceFinder::rowsWith(const QueryWords &words, std::optional<Type> type) {
    return m_questions.find(to_question(words, m_words, m_request.exact), type, m_request.center);
}

Candidates PlaceFinder::named(
    const QueryReading &reading, const QueryWords &asked, const NameMatcher &matcher, const GeoCoord &center,
    double min) {
    const bool is_address = reading.kind == Kind::Address, is_category = reading.kind == Kind::Category;
    const QStringList tags = is_category ? tagsOf(reading.categories) : m_tags_in_names;
    const PlaceQuestion question = to_question(asked, m_words, m_request.exact);
    Candidates ret;
    for (const MapRow &found :
         m_questions.find(question, is_address ? std::optional(Type::Street) : std::nullopt, center)) {
        const Row &row = found.row;
        const bool has_tag = row.type == Type::Poi && tags.contains(row.tag);
        if (is_category && !has_tag) continue;
        const NameMatch match = matcher.match(names_of(row), row.context);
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
        candidate.place.name = name_of(row, match.name);
        candidate.has_numbers = found.hasNumbers();
        rank(candidate, reading);
        ret.push_back(std::move(candidate));
    }
    if (is_address) findNumbers(ret, reading, center);
    return ret;
}

void PlaceFinder::rank(Candidate &candidate, const QueryReading &reading) {
    candidate.rank = {
        .score = score_of(reading, candidate.named),
        .distance = candidate.named.distance.value_or(0),
        .name = candidate.place.name,
        .position = candidate.place.position,
        .id = candidate.row ? candidate.row->row.id : 0};
}

void PlaceFinder::findNumbers(Candidates &streets, const QueryReading &reading, const GeoCoord &center) {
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
        const Best other{fit_of_number(house.number, reading.house_number), meters_between(center, house.position)};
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
        const auto isRead = [&](const SearchedMap *map) {
            return !map->index->failed() && m_questions.isComplete(*map);
        };
        for (const Candidate *street : with_numbers) {
            const auto &doubles = street->row->doubles_with_numbers;
            if (isRead(street->row->map) && std::ranges::all_of(doubles | std::views::keys, isRead))
                is_read.insert(street);
        }
    }
    for (Candidate &street : streets) {
        const bool is_known = !street.has_numbers || is_read.contains(&street);
        if (street.named.number == NamedResult::Number::Missing && is_known)
            street.place.missing_number = reading.house_number;
        rank(street, reading);
    }
}

void PlaceFinder::setHouse(FoundPlace &place, const PlaceIndex::House &house) {
    place.kind = FoundPlace::Kind::House;
    place.position = house.position;
    place.approximate = house.estimated;
    place.address.house_number = house.number;
    place.address.postal = house.postcode;
}

std::optional<PlaceFinder::FoundPostcode> PlaceFinder::postcodeOf(const QueryReading &reading) {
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

Candidates PlaceFinder::near(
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
