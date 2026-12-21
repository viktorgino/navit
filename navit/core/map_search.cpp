#include "core/map_search.h"

#include <algorithm>
#include <memory>
#include <ranges>
#include <set>
#include <tuple>

#include <QStringList>

#include "core/geometry.h"
#include "core/house_numbers.h"
#include "linguistics.h"

SearchResult SearchResult::fromCountry(const Country &country) {
    return {
        .level = SearchLevel::Country,
        .item = {.type = type_country_label, .id_lo = country.id},
        .name = country.localName(),
    };
}

QString SearchResult::displayName() const { return district.isEmpty() ? name : QString("%1 (%2)").arg(name, district); }

QString format_address(const std::vector<SearchResult> &path) {
    QString house;
    QStringList parts;
    for (const SearchResult &place : path | std::views::reverse) {
        switch (place.level) {
            case SearchLevel::HouseNumber:
                house = place.name;
                break;
            case SearchLevel::Street:
                parts << (house.isEmpty() ? place.name : QString("%1 %2").arg(place.name, house));
                break;
            case SearchLevel::Town:
                parts
                    << (place.postal.isEmpty() ? place.displayName()
                                               : QString("%1 %2").arg(place.postal, place.displayName()));
                for (const QString &area : {place.municipality, place.county, place.state}) {
                    if (!area.isEmpty() && area != place.name) parts << area;
                }
                break;
            case SearchLevel::Country:
                parts << place.name;
                break;
        }
    }
    return parts.join(", ");
}

namespace {

struct MapSearchDeleter {
    void operator()(struct map_search *search) const { map_search_destroy(search); }
};

struct HouseNumberAttribute {
    enum attr_type type;
    int increment;
    bool with_ends;
};
constexpr HouseNumberAttribute house_number_attributes[] = {
    {attr_house_number_left, 1, true},
    {attr_house_number_left_odd, 2, true},
    {attr_house_number_left_even, 2, true},
    {attr_house_number_right, 1, true},
    {attr_house_number_right_odd, 2, true},
    {attr_house_number_right_even, 2, true},
    {attr_house_number_interpolation_no_ends_incrmt_1, 1, false},
    {attr_house_number_interpolation_no_ends_incrmt_2, 2, false},
};

enum attr_type attribute(SearchLevel level) {
    switch (level) {
        case SearchLevel::Town:
            return attr_town_or_district_name;
        case SearchLevel::Street:
            return attr_street_name;
        default:
            return attr_house_number;
    }
}

std::optional<MapCoord> to_position(const std::optional<Point2i> &point, enum projection pro) {
    return point ? std::make_optional(MapCoord{*point, pro}) : std::nullopt;
}

/** Reads the items that a map driver has found */
class ItemSearch {
   public:
    ItemSearch(
        const SearchRequest &request, const std::function<void(SearchResult)> &found, const SearchProgress &progress)
        : m_request(request), m_found(found), m_progress(progress), m_text(request.text.toUtf8()) {}

    /** @return Whether the search should go on */
    bool search(const Map &map) {
        const ItemRef &parent_ref = m_request.parent->item;
        struct item parent{};
        parent.type = parent_ref.type;
        parent.id_hi = parent_ref.id_hi;
        parent.id_lo = parent_ref.id_lo;
        parent.map = parent_ref.map;
        struct attr attr{};
        attr.type = attribute(m_request.level);
        attr.u.str = m_text.data();
        const std::unique_ptr<struct map_search, MapSearchDeleter> search(
            map_search_new(map.handle(), &parent, &attr, m_request.partial));
        while (struct item *item = search ? map_search_get_item(search.get()) : nullptr) {
            if (!m_progress()) return false;
            if (item == &busy_item) continue;
            MapItem map_item(item, map.projection());
            switch (m_request.level) {
                case SearchLevel::Town:
                    addTown(map_item, map);
                    break;
                case SearchLevel::Street:
                    addStreet(map_item, map);
                    break;
                default:
                    addHouseNumbers(map_item, map);
                    break;
            }
        }
        return true;
    }

   private:
    const SearchRequest &m_request;
    const std::function<void(SearchResult)> &m_found;
    const SearchProgress &m_progress;
    QByteArray m_text;
    std::set<std::tuple<struct map *, int, int>> m_known; /**< Items that were already found */

    bool isKnown(const ItemRef &item) { return !m_known.emplace(item.map, item.id_hi, item.id_lo).second; }

    void addTown(MapItem &item, const Map &map) {
        ItemRef unique = item.ref();
        /* a town can have more than one name */
        item.forEach(attr_town_streets_item, [&](const struct attr &attr) {
            unique.id_hi = attr.u.item->id_hi;
            unique.id_lo = attr.u.item->id_lo;
        });
        if (isKnown(unique)) return;

        SearchResult result{
            .level = SearchLevel::Town,
            .item = item.ref(),
            .position = to_position(item.position(), map.projection()),
            .name = item.text(attr_town_name),
            .district = item.text(attr_district_name),
            .postal = item.text(attr_postal_mask),
            .municipality = item.text(attr_municipality_name),
            .county = item.text(attr_county_name),
            .state = item.text(attr_state_name),
        };
        for (const enum attr_type type : {attr_postal, attr_town_postal}) {
            if (result.postal.isEmpty()) result.postal = item.text(type);
        }
        m_found(std::move(result));
    }

    void addStreet(MapItem &item, const Map &map) {
        if (isKnown(item.ref())) return;
        m_found({
            .level = SearchLevel::Street,
            .item = item.ref(),
            .position = to_position(line_middle(item.coords()), map.projection()),
            .name = item.text(attr_street_name),
        });
    }

    void addHouseNumbers(MapItem &item, const Map &map) {
        const QByteArray street = item.text(attr_street_name).toUtf8();
        if (!street.isEmpty() && !linguistics_name_match(street, m_request.parent->name.toUtf8())) return;

        const auto add = [&](const QString &number, const std::optional<Point2i> &position) {
            m_found({
                .level = SearchLevel::HouseNumber,
                .item = item.ref(),
                .position = to_position(position, map.projection()),
                .name = number,
            });
        };
        const QString number = item.text(attr_house_number);
        if (!number.isEmpty()) {
            if (!isKnown(item.ref())) add(number, item.position());
            return;
        }
        for (const HouseNumberAttribute &attribute : house_number_attributes) {
            const std::optional<HouseNumberRange> range =
                HouseNumberRange::parse(item.text(attribute.type), attribute.increment, attribute.with_ends);
            if (!range) continue;
            for (const QString &name : range->numbers()) {
                const bool matches = m_request.partial ? name.startsWith(m_request.text, Qt::CaseInsensitive)
                                                       : !name.compare(m_request.text, Qt::CaseInsensitive);
                if (matches) add(name, range->position(name, item.coords()));
            }
        }
    }
};

}  // namespace

void search_maps(
    const std::vector<Map> &maps, const SearchRequest &request, const std::function<void(SearchResult)> &found,
    const SearchProgress &progress) {
    if (request.level == SearchLevel::Country) {
        for (const Country *country : search_countries(request.text, request.partial))
            found(SearchResult::fromCountry(*country));
        return;
    }
    if (!request.parent) return;
    ItemSearch search(request, found, progress);
    for (const Map &map : maps) {
        /* the streets of a town are in the same map */
        if (request.level != SearchLevel::Town && request.parent->item.map != map.handle()) continue;
        if (!search.search(map)) return;
    }
}

void search_pois(
    const std::vector<Map> &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
    const SearchProgress &progress) {
    const enum projection pro = request.center.pro;
    const Point2i center = request.center.point;
    std::vector<PoiResult> results;

    MapCursor cursor(maps, {.area = area_around(center, pro, request.distance), .pro = pro});
    while (MapItem *item = cursor.next()) {
        if (!progress()) return;
        const ItemType type = item->type();
        if (!type.isPoi() || (request.type && type != *request.type)) continue;
        const std::optional<Point2i> position = item->position();
        if (!position) continue;
        const double distance = map_distance(pro, center, *position);
        if (distance > request.distance) continue;
        const QString name = item->text(attr_label);
        /* the label of many buildings is just their number */
        if (name.isEmpty() || (type == type_poly_building && name == item->text(attr_house_number))) continue;

        PoiResult &result = results.emplace_back();
        result.type = type;
        result.name = name;
        if (type.isCustomPoi()) result.icon = item->text(attr_icon_src);
        result.position = {*position, pro};
        result.distance = static_cast<int>(distance);
        result.address.street = item->text(attr_street_name);
        result.address.house_number = item->text(attr_house_number);
    }

    std::ranges::stable_sort(results, {}, &PoiResult::distance);
    if (results.size() > request.limit) results.resize(request.limit);
    for (PoiResult &result : results) {
        if (!progress()) return;
        const Address address = find_address(maps, result.position.point, pro);
        if (result.address.street.isEmpty())
            result.address = address;
        else {
            result.address.district = address.district;
            result.address.town = address.town;
        }
        found(std::move(result));
    }
}
