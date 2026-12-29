#include "core/address.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

#include "core/countries.h"
#include "core/geometry.h"
#include "core/region_package.h"
#include "core/text_normaliser.h"
#include "core/translations.h"

/* in meters */
static constexpr double max_house_number_distance = 15;
static constexpr double max_street_distance = 100;
static constexpr double max_near_street_distance = 500;
static constexpr double max_town_distance = 1000;
static constexpr double max_far_town_distance = 10000;
/** The towns are read again if a place is further away than this from the place before */
static constexpr double far_town_margin = 2000;

/**
 * The level of detail that has all towns and villages, but no house numbers and small streets. For a large city this
 * is 5 % of the items.
 */
static constexpr int order_of_towns = 8;
static constexpr int order_of_everything = 18;
/** The same for the tiles of a package, which have all places from there on. More detail would be hundreds of tiles. */
static constexpr int order_of_all_places = 10;

/** In meters. A house or street of another map has to be so much closer than the one of the package that has the place.
 * It is more than the same house or street is apart in two maps. */
static constexpr double package_advantage = 10;

/** To open the index of a package on a slow disk. If that isn't enough the next address can go on with it. */
static constexpr std::chrono::seconds time_to_open(2);
/** For all questions to it together, usually they take some milliseconds. Until then the user only sees the position,
 * and the other maps have to be read as well. */
static constexpr std::chrono::seconds time_for_index(1);
/** More than there are within max_far_town_distance, the closest ones come first */
static constexpr int max_places = 1000;
/** To find the town of a district by its name. The large ones come first, and a small one doesn't reach that far. */
static constexpr int max_towns_with_name = 20;

/** Towns with more inhabitants can have districts and several postal codes */
static constexpr item_type large_town = type_town_label_2e4;

QStringList Address::parts() const {
    const auto join = [](const QString &a, const QString &b) {
        return a.isEmpty() || b.isEmpty() ? a + b : a + ' ' + b;
    };
    const auto near = [](const QString &name) { return Translations::translate("Near %1").arg(name); };
    QStringList ret;
    if (!street.isEmpty()) ret << (near_street ? near(street) : join(street, house_number));
    if (!district.isEmpty() && district != town) ret << district;
    if (const QString name = join(postal, town); !name.isEmpty())
        ret << (near_town && ret.isEmpty() ? near(name) : name);
    if (!country.isEmpty()) ret << country;
    return ret;
}

QString Address::toString() const { return parts().join(", "); }

CoordRect area_around(Point2i center, enum projection pro, double distance) {
    /* the scale of the border that is closer to the pole, so that nothing is missing */
    int radius = std::ceil(distance);
    if (pro == projection_mg)
        radius = std::ceil(distance * mercator_scale(std::abs(static_cast<double>(center.y)) + distance * 1.5));
    return {center.x - radius, center.y - radius, center.x + radius, center.y + radius};
}

namespace {
/** Keeps the text that is closest to the place */
struct Closest {
    QString text;
    double distance = std::numeric_limits<double>::max();

    bool improves(double other, double max) const { return other < distance && other <= max; }
    void set(const QString &other, double other_distance) {
        if (other.isEmpty()) return;
        text = other;
        distance = other_distance;
    }
};

/** Keeps the smallest area with a name that has the place */
struct Boundary {
    QString name;
    PointList line;
    MapId map = MapId::None;
    double size = std::numeric_limits<double>::max();

    void add(MapItem &item, Point2i place) {
        const std::span<const Point2i> coords = item.coords();
        if (coords.empty()) return;
        CoordRect bounds = CoordRect::at(coords.front());
        for (const Point2i &c : coords) bounds.extend(c);
        const double new_size = static_cast<double>(bounds.width()) * bounds.height();
        if (new_size >= size || !bounds.contains(place) || !is_inside(coords, place)) return;
        PointList new_line(coords.begin(), coords.end());
        const QString text = item.text(attr_label);
        if (text.isEmpty()) return;
        for (const PointList &hole : item.holes()) {
            if (is_inside(hole, place)) return;
        }
        name = text;
        line = std::move(new_line);
        map = item.ref().map;
        size = new_size;
    }
};

/** How far a town reaches from its center in meters, estimated from the number of inhabitants that its type has */
double town_radius(ItemType town) {
    const auto first = town.isDistrict() ? type_district_label : type_town_label;
    int step = static_cast<int>(town) - static_cast<int>(first);
    /* the types are for 0, 1, 2, 5, 10, 20 ... inhabitants. A town without a number is like a village. */
    if (step == 0) step = type_town_label_2e3 - type_town_label;
    const double inhabitants = std::pow(10, (step - 2) / 3.0);
    /* a village with 2000 inhabitants has 1 km, and a city with 10 million 30 km */
    return 1000 * std::pow(inhabitants / 2000, 0.4);
}

/** Places that have a name but no inhabitants, like a field or a rock, are in the maps as very small towns */
bool has_inhabitants(ItemType town) { return town == type_town_label || town >= type_town_label_5e0; }
}  // namespace

/** Row::town_id of a district whose town is another one than the index says */
static constexpr qint64 unknown_town = -1;

struct AddressFinder::Surroundings {
    Closest house, street;
    /** The house has none if its number is only estimated, but there is always the street if there is a house */
    QString street_of_house, postal_of_house;
    std::vector<Town> towns;    /**< At least the ones within max_town_distance */
    bool has_far_towns = false; /**< Also all others within max_far_town_distance */
    Boundary town_boundary, district_boundary;
    bool is_complete = true; /**< See Match */

    void addStreet(MapItem &item, Point2i place, enum projection pro) {
        const std::optional<ClosestPoint> closest = closest_point(item.coords(), place);
        if (!closest) return;
        const double distance = map_distance(pro, place, closest->point);
        if (!street.improves(distance, max_near_street_distance)) return;
        /* the streets of the data for routes have no label */
        for (const enum attr_type name : {attr_label, attr_street_name, attr_street_name_systematic}) {
            const QString text = item.text(name);
            if (text.isEmpty()) continue;
            street.set(text, distance);
            return;
        }
    }
};

AddressFinder::AddressFinder(std::vector<Map> maps, const std::atomic<bool> *canceled)
    : m_maps(std::move(maps)), m_canceled(canceled) {}

AddressFinder::AddressFinder(const Map &package, const std::atomic<bool> *canceled)
    : m_canceled(canceled), m_package(package), m_index(package.driver().placeIndex()) {
    if (Map tiles = package.forUse(MapUse::Display)) m_maps.push_back(std::move(tiles));
    m_streets = m_maps;
    if (Map roads = package.forUse(MapUse::Streets)) m_streets.push_back(std::move(roads));
}

std::optional<AddressFinder::Town> AddressFinder::read(MapItem &item) {
    const std::optional<Point2i> position = item.position();
    if (!position) return std::nullopt;
    Town ret{
        .item = item.ref(),
        .position = *position,
        .name = item.text(attr_label),
        .town = item.type().isDistrict() ? item.text(attr_town_name) : QString(),
        .postal = item.text(attr_town_postal),
    };
    /* a district whose town isn't known has its own name there */
    if (ret.town == ret.name) ret.town.clear();
    return ret.name.isEmpty() ? std::nullopt : std::make_optional(std::move(ret));
}

std::optional<AddressFinder::Town> AddressFinder::read(const PlaceIndex::Row &row, enum projection pro) {
    const std::optional<Point2i> position = from_geo(pro, row.position);
    /* also an island or a farm, they have no type */
    if (!position || !row.item.isTown()) return std::nullopt;
    const Country *const country = find_country(row.country.toStdString());
    Town ret{
        .item = {.type = row.item},
        .position = *position,
        .name = row.names.value(0).simplified(),
        .town = row.item.isDistrict() ? row.town.simplified() : QString(),
        .postal = row.postcode.simplified(),
        .country = country ? country->localName() : QString(),
        .has_far_town = row.town_id == unknown_town,
    };
    return ret.name.isEmpty() ? std::nullopt : std::make_optional(std::move(ret));
}

/** Below 1 if a place is as close to the center of a town as most of its houses are */
double AddressFinder::relativeDistance(const Town &town, Point2i place, enum projection pro) {
    return map_distance(pro, place, town.position) / town_radius(town.item.type);
}

const AddressFinder::Town *AddressFinder::closestDistrict(
    const std::vector<Town> &towns, Point2i place, enum projection pro, const QString &name) {
    const Town *ret = nullptr;
    double best = max_town_distance;
    for (const Town &town : towns) {
        if (!town.isDistrict() || (!name.isEmpty() && town.name != name)) continue;
        const double distance = map_distance(pro, place, town.position);
        if (distance > best) continue;
        best = distance;
        ret = &town;
    }
    return ret;
}

/** Get the town that a place belongs to most likely. The next village isn't always the right one if there is a city. */
const AddressFinder::Town *AddressFinder::likelyTown(
    const std::vector<Town> &towns, Point2i place, enum projection pro, double max_distance) {
    const Town *ret = nullptr;
    double best = std::numeric_limits<double>::max();
    for (const Town &town : towns) {
        if (town.isDistrict() || !has_inhabitants(town.item.type)) continue;
        if (map_distance(pro, place, town.position) > max_distance) continue;
        const double distance = relativeDistance(town, place, pro);
        if (distance >= best) continue;
        best = distance;
        ret = &town;
    }
    return ret;
}

/**
 * @brief Check whether a place can belong to the closest district
 *
 * @param boundary The one of the town that has the place, empty if it isn't known
 */
bool AddressFinder::canHaveDistrict(
    const Town &district, const std::vector<Town> &towns, std::span<const Point2i> boundary, Point2i place,
    enum projection pro) {
    if (!boundary.empty()) return is_inside(boundary, district.position);
    /* the district may be the one of a city that begins behind the village */
    const Town *const town = likelyTown(towns, place, pro, map_distance(pro, place, district.position));
    if (!town || relativeDistance(*town, place, pro) >= relativeDistance(district, place, pro)) return true;
    return district.town.isEmpty() ? town->item.type >= large_town : town->name == district.town;
}

/**
 * @brief Find the town if the map doesn't tell which one it is
 *
 * @param nearby The towns within max_town_distance. That isn't enough: the center of the city can be further away than
 * the one of a hamlet that is a part of it.
 */
const AddressFinder::Town *AddressFinder::guessTown(
    const std::vector<Town> &nearby, Point2i place, enum projection pro) {
    const Town *const near = likelyTown(nearby, place, pro, max_town_distance);
    const CoordRect needed = area_around(place, pro, max_far_town_distance);
    const CoordRect &known = m_towns.area;
    const bool is_known = pro == m_towns.pro && known.contains({needed.left, needed.bottom}) &&
                          known.contains({needed.right, needed.top});
    int known_order = is_known ? m_towns.order : 0;
    /* the small places are only needed where nothing else is, and there are not many items then */
    for (const int order : {order_of_towns, m_package ? order_of_all_places : order_of_everything}) {
        if (known_order < order) {
            m_towns = {area_around(place, pro, max_far_town_distance + far_town_margin), pro, order, {}};
            known_order = order;
            MapCursor cursor(m_maps, {.area = m_towns.area, .pro = pro, .order = order}, m_canceled);
            while (MapItem *item = cursor.next()) {
                if (!item->type().isTown()) continue;
                if (std::optional<Town> town = read(*item)) m_towns.towns.push_back(std::move(*town));
            }
        }
        const Town *const far = likelyTown(m_towns.towns, place, pro, max_far_town_distance);
        if (near && far) return relativeDistance(*far, place, pro) < relativeDistance(*near, place, pro) ? far : near;
        if (near || far) return near ? near : far;
    }
    return nullptr;
}

/** @return The name of the country of a map that has a single one, like most of them. Empty if it has several ones. */
QString AddressFinder::countryOf(MapId map) const {
    const auto ids = m_country_ids.find(map);
    if (ids == m_country_ids.end()) return {};
    const int id = ids->second.front();
    if (std::ranges::any_of(ids->second, [id](int other) { return other != id; })) return {};
    const Country *country = find_country(id);
    return country ? country->localName() : QString();
}

/** @return The name of the country that a town belongs to, empty if the map doesn't tell it */
QString AddressFinder::country(const Town &town, enum projection pro) {
    if (!town.country.isEmpty()) return town.country;
    const auto known = m_countries.find(town.item);
    if (known != m_countries.end()) return known->second;
    QString name = countryOf(town.item.map);
    if (name.isEmpty()) {
        const auto map = std::ranges::find(m_maps, town.item.map, &Map::id);
        const auto ids = m_country_ids.find(town.item.map);
        if (map != m_maps.end() && ids != m_country_ids.end()) {
            if (const Country *found = find_country(findCountry(*map, ids->second, town, pro)))
                name = found->localName();
        }
    }
    return m_countries[town.item] = name;
}

/** Look for a town in the index of the map, which has the towns of each country. There is nothing else that tells it.
 */
int AddressFinder::findCountry(
    const Map &map, const std::vector<int> &ids, const Town &town, enum projection pro) const {
    for (const int id : ids) {
        const std::unique_ptr<ItemReader> reader = map.driver().search(
            {.level = SearchLevel::Town, .parent = {0, id}, .text = town.name.toStdString(), .partial = false});
        if (!reader) continue;
        MapItem item(*reader, map.projection(), pro);
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
            if (m_canceled && *m_canceled) return 0;
            if (step == ItemReader::Step::Item && item.position() == town.position) return id;
        }
    }
    return 0;
}

void AddressFinder::readItems(Surroundings &around, Point2i place, enum projection pro) {
    Closest &house = around.house;
    m_country_ids.clear();
    MapCursor cursor(m_maps, {.area = area_around(place, pro, max_town_distance), .pro = pro}, m_canceled);
    while (MapItem *item = cursor.next()) {
        const ItemType type = item->type();
        if (type == type_house_number) {
            const std::optional<Point2i> c = item->position();
            if (!c) continue;
            const double distance = map_distance(pro, place, *c);
            if (!house.improves(distance, max_house_number_distance)) continue;
            /* it isn't useful without the name of the street */
            const QString name = item->text(attr_street_name);
            if (name.isEmpty()) continue;
            QString number = item->text(attr_house_number);
            if (number.isEmpty()) number = item->text(attr_label);
            if (number.isEmpty()) continue;
            house.set(number, distance);
            around.street_of_house = name;
            around.postal_of_house = item->text(attr_postal);
        }
        else if (type.isStreet())
            around.addStreet(*item, place, pro);
        else if (type.isTown()) {
            if (std::optional<Town> town = read(*item)) around.towns.push_back(std::move(*town));
        }
        else if (type >= type_poly_place3 && type <= type_poly_place6)
            around.town_boundary.add(*item, place);
        else if (type == type_poly_place1)
            around.district_boundary.add(*item, place);
        else if (type == type_countryindex) {
            if (const std::optional<int> id = item->number(attr_country_id))
                m_country_ids[item->ref().map].push_back(*id);
        }
    }
}

/**
 * @brief Take the town away from the districts close to a place if it is too far away to be the right one
 *
 * The index gives a district the closest town that it has. At the border of the map that can be a wrong one, if the
 * right one is on the other side.
 *
 * @param places Everything within max_far_town_distance, so most of the towns are there
 */
void AddressFinder::checkTowns(
    std::vector<PlaceIndex::Row> &places, Point2i place, enum projection pro, const SearchStop &stop) const {
    const auto distance = [pro](Point2i from, const PlaceIndex::Row &row) {
        const std::optional<Point2i> position = from_geo(pro, row.position);
        return position ? map_distance(pro, from, *position) : std::numeric_limits<double>::max();
    };
    for (PlaceIndex::Row &district : places) {
        if (!district.item.isDistrict() || district.town.isEmpty()) continue;
        if (distance(place, district) > max_town_distance) continue;
        if (std::ranges::find(places, district.town_id, &PlaceIndex::Row::id) != places.end()) continue;
        /* the middle of a very large city can be further away */
        PlaceIndex::Query query{.words = {}, .type = PlaceIndex::Type::Place, .limit = max_towns_with_name};
        for (const QString &word : normalised_words(district.town)) query.words.push_back({{.text = word}});
        const std::vector<PlaceIndex::Row> towns = m_index->find(query, stop).rows;
        const auto town = std::ranges::find(towns, district.town_id, &PlaceIndex::Row::id);
        const std::optional<Point2i> center = from_geo(pro, district.position);
        if (town != towns.end() && center && town->item.isTown() &&
            distance(*center, *town) <= std::max(max_far_town_distance, 2 * town_radius(town->item)))
            continue;
        district.town.clear();
        district.town_id = unknown_town;
    }
}

/** Get the closest house and the towns. What the index can't tell completely isn't used at all: another house could be
 * closer, or a city could be missing. */
void AddressFinder::readIndex(Surroundings &around, Point2i place, enum projection pro) const {
    m_index->open(SearchStop(m_canceled).within(time_to_open));
    const SearchStop stop = SearchStop(m_canceled).within(time_for_index);
    const auto has_answer = [&] { return !stop.isDue() && !m_index->failed(); };
    const GeoCoord center = to_geo(pro, place);

    const PlaceIndex::Rows streets = m_index->streetsAround(center, max_house_number_distance, stop);
    std::vector<qint64> ids;
    for (const PlaceIndex::Row &row : streets.rows) ids.push_back(row.id);
    std::vector<PlaceIndex::House> houses =
        streets.complete ? m_index->houses(ids, stop) : std::vector<PlaceIndex::House>();
    if (has_answer()) {
        /* if there are two at the same place the number of the other one is certain */
        std::ranges::stable_partition(houses, [](const PlaceIndex::House &house) { return !house.estimated; });
        for (const PlaceIndex::House &house : houses) {
            if (house.number.isEmpty()) continue;
            const std::optional<Point2i> position = from_geo(pro, house.position);
            if (!position) continue;
            const double distance = map_distance(pro, place, *position);
            if (!around.house.improves(distance, max_house_number_distance)) continue;
            const auto street = std::ranges::find(streets.rows, house.street, &PlaceIndex::Row::id);
            if (street == streets.rows.end() || street->names.value(0).isEmpty()) continue;
            around.house.set(house.number.simplified(), distance);
            around.street_of_house = street->names[0].simplified();
            around.postal_of_house = house.postcode.simplified();
            /* Nobody has seen this number, and an address can't say that it is only a guess. The one of the next house
             * would be wrong. */
            if (house.estimated) around.house.text = around.postal_of_house = QString();
        }
    }

    PlaceIndex::Rows places = m_index->nearest(
        {.center = center,
         .distance = max_far_town_distance,
         .type = PlaceIndex::Type::Place,
         .tags = {},
         .limit = max_places},
        stop);
    if (has_answer()) {
        checkTowns(places.rows, place, pro, stop);
        for (const PlaceIndex::Row &row : places.rows) {
            if (std::optional<Town> town = read(row, pro)) around.towns.push_back(std::move(*town));
        }
        around.has_far_towns = true;
    }
    around.is_complete = has_answer();
    if (stop.isCanceled()) return;
    /* it can't notice itself that it is too slow */
    m_index->rate(!stop.isDue());
}

/** Get what the index doesn't have: the closest street, and the towns if it can't be read */
void AddressFinder::readStreets(Surroundings &around, Point2i place, enum projection pro) {
    const double distance = around.has_far_towns ? max_near_street_distance : max_town_distance;
    MapCursor cursor(m_streets, {.area = area_around(place, pro, distance), .pro = pro}, m_canceled);
    while (MapItem *item = cursor.next()) {
        if (item->type().isStreet())
            around.addStreet(*item, place, pro);
        else if (item->type().isTown() && !around.has_far_towns) {
            if (std::optional<Town> town = read(*item)) around.towns.push_back(std::move(*town));
        }
    }
}

AddressFinder::Match AddressFinder::match(Point2i place, enum projection pro) {
    Surroundings around;
    if (m_package) {
        if (m_index)
            readIndex(around, place, pro);
        else
            around.is_complete = false;
        /* the street of a house is known, it doesn't have to be the closest one */
        if (around.street_of_house.isEmpty() || !around.has_far_towns) readStreets(around, place, pro);
    }
    else {
        readItems(around, place, pro);
    }
    const Closest &house = around.house, &street = around.street;
    const std::vector<Town> &towns = around.towns;
    const Boundary &town_boundary = around.town_boundary, &district_boundary = around.district_boundary;
    const bool has_house = !around.street_of_house.isEmpty();

    Address ret;
    ret.house_number = house.text;
    ret.street = has_house ? around.street_of_house : street.text;
    ret.near_street = !has_house && street.distance > max_street_distance;
    const Town *district = closestDistrict(towns, place, pro, district_boundary.name);
    if (district && district_boundary.name.isEmpty() &&
        !canHaveDistrict(*district, towns, town_boundary.line, place, pro))
        district = nullptr;
    ret.district = district ? district->name : district_boundary.name;

    /* the label tells more about the town than its name */
    const auto find_label = [&](const auto &matches) {
        const Town *label = nullptr;
        double best = std::numeric_limits<double>::max();
        for (const Town &town : towns) {
            const double distance = map_distance(pro, place, town.position);
            if (distance >= best || !matches(town)) continue;
            best = distance;
            label = &town;
        }
        return label;
    };
    const Town *label = nullptr, *in_country = nullptr;
    if (!town_boundary.name.isEmpty()) {
        ret.town = town_boundary.name;
        const auto is_in_town = [&](const Town &town) { return is_inside(town_boundary.line, town.position); };
        label = find_label([&](const Town &town) { return town.name == ret.town && is_in_town(town); });
        in_country = label ? label : find_label(is_in_town);
        if (!in_country) ret.country = countryOf(town_boundary.map);
    }
    else if (district && (!district->town.isEmpty() || district->has_far_town)) {
        ret.town = district->town;
        in_country = district;
    }
    else {
        label =
            around.has_far_towns ? likelyTown(towns, place, pro, max_far_town_distance) : guessTown(towns, place, pro);
        ret.near_town = label && relativeDistance(*label, place, pro) > 1;
        if (label) ret.town = label->name;
        in_country = label;
    }
    if (in_country) ret.country = country(*in_country, pro);

    if (has_house) ret.postal = around.postal_of_house;
    /* the map has only one of the postal codes of a town */
    if (ret.postal.isEmpty() && label && !ret.near_town && label->item.type < large_town) ret.postal = label->postal;

    double distance = 0;
    if (!ret.street.isEmpty())
        distance = has_house ? house.distance : street.distance;
    else if (const Town *const center = district ? district : label;
             center && town_boundary.name.isEmpty() && district_boundary.name.isEmpty())
        distance = map_distance(pro, place, center->position);
    return {.address = std::move(ret), .distance = distance, .is_complete = around.is_complete};
}

namespace {

/** Maps that are used together for an address */
struct AddressSource {
    std::vector<Map> maps; /**< Only one if it is a package */
    bool is_package = false;
    bool has_place = false; /**< The place is in the area of the package */
};

constexpr int quality_of_town = 2, quality_of_near_street = 3;

/** @return Higher for a better address, 0 if there is none */
int quality(const Address &address) {
    if (!address.house_number.isEmpty()) return 5;
    if (!address.street.isEmpty()) return address.near_street ? quality_of_near_street : 4;
    if (!address.town.isEmpty() || !address.district.isEmpty()) return address.near_town ? 1 : quality_of_town;
    return 0;
}

/** An address of one source */
struct Candidate {
    AddressFinder::Match match;
    bool has_place = false; /**< See AddressSource */

    /**
     * The package that has the place in its area has everything there. It wins if both are equally good, but the
     * closest street that it knows can also be another one, because the name of the right one is missing in it.
     */
    bool isBetterThan(const Candidate &other) const {
        const int good = quality(match.address), other_good = quality(other.match.address);
        if (good != other_good) return good > other_good;
        const double advantage = good > quality_of_town ? package_advantage : max_far_town_distance;
        return handicapped(advantage) < other.handicapped(advantage);
    }
    double handicapped(double advantage) const {
        /* a package whose index can't be read may not even know that there is a house */
        if (!match.is_complete) return match.distance + 2 * advantage;
        return match.distance + (has_place ? 0 : advantage);
    }
};

/**
 * @brief Whether an address is worse than the one of the package that has the place, although it may tell more
 *
 * What isn't right at the place can be on the other side of the border: a town that is closer, even if the place is
 * within its radius, and a street further away with its town.
 */
bool is_elsewhere(const Address &address, const Address &local) {
    if (quality(local) == 0 || quality(address) > quality_of_near_street) return false;
    return quality(address) <= quality_of_town || address.town != local.town;
}

/** The packages that have the place come first. One that is too far away is left out, so that nobody opens its index.
 */
std::vector<AddressSource> address_sources(const std::vector<Map> &maps, Point2i place, enum projection pro) {
    const GeoCoord position = to_geo(pro, place);
    const std::optional<Point2i> on_tiles = from_geo(projection_mg, position);
    std::vector<AddressSource> ret;
    AddressSource others;
    for (const Map &map : maps) {
        if (!map.driver().placeIndex() && !map.package()) {
            others.maps.push_back(map);
            continue;
        }
        const RegionPackage *const package = map.package();
        if (package && on_tiles && !package->bounds.isEmpty()) {
            const CoordRect near = area_around(*on_tiles, projection_mg, max_far_town_distance);
            if (!near.intersects(package->bounds)) continue;
        }
        ret.push_back({.maps = {map}, .is_package = true, .has_place = package && package->contains(position)});
    }
    const auto behind = std::ranges::stable_partition(ret, &AddressSource::has_place);
    if (!others.maps.empty()) ret.insert(behind.begin(), std::move(others));
    return ret;
}

}  // namespace

Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled) {
    Candidate best;
    std::optional<Address> local; /* the best one of the packages that have the place */
    const std::vector<AddressSource> sources = address_sources(maps, place, pro);
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        const AddressSource &source = *it;
        AddressFinder finder =
            source.is_package ? AddressFinder(source.maps[0], canceled) : AddressFinder(source.maps, canceled);
        Candidate found{.match = finder.match(place, pro), .has_place = source.has_place};
        if (canceled && *canceled) return {};
        if (!source.has_place && local && is_elsewhere(found.match.address, *local)) continue;
        if (source.has_place && found.match.is_complete && (!local || quality(found.match.address) > quality(*local)))
            local = found.match.address;
        if (found.isBetterThan(best)) best = std::move(found);
        /* Stop if no other map can have a better one, reading it can take much longer than all of this. A second
         * package that has the place can have a closer house. */
        const auto next = std::next(it);
        const double least = next != sources.end() && next->has_place ? 0 : package_advantage;
        if (!best.match.address.house_number.isEmpty() && best.handicapped(package_advantage) <= least) break;
    }
    return std::move(best.match.address);
}

std::vector<Map> address_maps(const MapCollection &maps) {
    std::vector<Map> ret;
    for (const Map &map : maps.all()) {
        if (!map.isEnabled(MapUse::Search)) continue;
        Map usable = map.forUse(MapUse::Search);
        if (!usable && map.package()) usable = map.forUse(MapUse::Display);
        if (usable) ret.push_back(std::move(usable));
    }
    return ret;
}
