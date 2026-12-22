#include "core/address.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QStringList>

#include "core/countries.h"
#include "core/geometry.h"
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

QString Address::toString() const {
    const auto join = [](const QString &a, const QString &b) {
        return a.isEmpty() || b.isEmpty() ? a + b : a + ' ' + b;
    };
    const auto near = [](const QString &name) { return Translations::translate("Near %1").arg(name); };
    QStringList parts;
    if (!street.isEmpty()) parts << (near_street ? near(street) : join(street, house_number));
    if (!district.isEmpty() && district != town) parts << district;
    if (const QString name = join(postal, town); !name.isEmpty())
        parts << (near_town && parts.isEmpty() ? near(name) : name);
    if (!country.isEmpty()) parts << country;
    return parts.join(", ");
}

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

AddressFinder::AddressFinder(std::vector<Map> maps, const std::atomic<bool> *canceled)
    : m_maps(std::move(maps)), m_canceled(canceled) {}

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

/**
 * @brief Get the town that a place belongs to most likely
 *
 * A large town reaches further than a small one, so that it isn't always the closest one.
 */
const AddressFinder::Town *AddressFinder::closest(
    const std::vector<Town> &towns, Point2i place, enum projection pro, double max_distance, bool districts) {
    const Town *ret = nullptr;
    double best = std::numeric_limits<double>::max();
    for (const Town &town : towns) {
        if (town.isDistrict() != districts || (!districts && !has_inhabitants(town.item.type))) continue;
        const double distance = map_distance(pro, place, town.position);
        if (distance > max_distance) continue;
        const double relative = districts ? distance : distance / town_radius(town.item.type);
        if (relative >= best) continue;
        best = relative;
        ret = &town;
    }
    return ret;
}

/** Find a town for a place that has none within max_town_distance */
const AddressFinder::Town *AddressFinder::townFarAway(Point2i place, enum projection pro) {
    const CoordRect needed = area_around(place, pro, max_far_town_distance);
    const CoordRect &known = m_towns.area;
    const bool is_known = pro == m_towns.pro && known.contains({needed.left, needed.bottom}) &&
                          known.contains({needed.right, needed.top});
    int known_order = is_known ? m_towns.order : 0;
    /* the small places are only needed where nothing else is, and there are not many items then */
    for (const int order : {order_of_towns, order_of_everything}) {
        if (known_order < order) {
            m_towns = {area_around(place, pro, max_far_town_distance + far_town_margin), pro, order, {}};
            known_order = order;
            MapCursor cursor(m_maps, {.area = m_towns.area, .pro = pro, .order = order}, m_canceled);
            while (MapItem *item = cursor.next()) {
                if (!item->type().isTown()) continue;
                if (std::optional<Town> town = read(*item)) m_towns.towns.push_back(std::move(*town));
            }
        }
        if (const Town *town = closest(m_towns.towns, place, pro, max_far_town_distance, false)) return town;
    }
    return nullptr;
}

/** @return The name of the country that a town belongs to, empty if the map doesn't tell it */
QString AddressFinder::country(const Town &town, enum projection pro) {
    const auto known = m_countries.find(town.item);
    if (known != m_countries.end()) return known->second;
    const auto map = std::ranges::find(m_maps, town.item.map, [](const Map &m) { return &m.driver(); });
    const auto ids = m_country_ids.find(town.item.map);
    int id = 0;
    if (map != m_maps.end() && ids != m_country_ids.end()) {
        /* most of the maps have a single one */
        const bool is_single = std::ranges::all_of(ids->second, [&](int i) { return i == ids->second.front(); });
        id = is_single ? ids->second.front() : findCountry(*map, ids->second, town, pro);
    }
    const Country *found = find_country(id);
    return m_countries[town.item] = found ? found->localName() : QString();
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

Address AddressFinder::find(Point2i place, enum projection pro) {
    Closest house, street;
    QString street_of_house, postal_of_house;
    std::vector<Town> towns;
    Boundary town_boundary, district_boundary;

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
            street_of_house = name;
            postal_of_house = item->text(attr_postal);
        }
        else if (type.isStreet()) {
            const std::optional<ClosestPoint> closest = closest_point(item->coords(), place);
            if (!closest) continue;
            const double distance = map_distance(pro, place, closest->point);
            if (street.improves(distance, max_near_street_distance)) street.set(item->text(attr_label), distance);
        }
        else if (type.isTown()) {
            if (std::optional<Town> town = read(*item)) towns.push_back(std::move(*town));
        }
        else if (type >= type_poly_place3 && type <= type_poly_place6)
            town_boundary.add(*item, place);
        else if (type == type_poly_place1)
            district_boundary.add(*item, place);
        else if (type == type_countryindex) {
            if (const std::optional<int> id = item->number(attr_country_id))
                m_country_ids[item->ref().map].push_back(*id);
        }
    }

    Address ret;
    ret.house_number = house.text;
    ret.street = house.text.isEmpty() ? street.text : street_of_house;
    ret.near_street = house.text.isEmpty() && street.distance > max_street_distance;
    const Town *const district = closest(towns, place, pro, max_town_distance, true);
    ret.district = district && district_boundary.name.isEmpty() ? district->name : district_boundary.name;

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
    }
    else if (district && !district->town.isEmpty()) {
        ret.town = district->town;
        in_country = district;
    }
    else {
        label = closest(towns, place, pro, max_town_distance, false);
        if (!label) {
            label = townFarAway(place, pro);
            ret.near_town = label && map_distance(pro, place, label->position) > town_radius(label->item.type);
        }
        if (label) ret.town = label->name;
        in_country = label;
    }
    if (in_country) ret.country = country(*in_country, pro);

    if (!house.text.isEmpty()) ret.postal = postal_of_house;
    /* a town with more inhabitants can have several postal codes, and the map has only one of them */
    if (ret.postal.isEmpty() && label && !ret.near_town && label->item.type < type_town_label_2e4)
        ret.postal = label->postal;
    return ret;
}

Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled) {
    return AddressFinder(maps, canceled).find(place, pro);
}
