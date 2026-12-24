#include "core/map_search.h"

#include <algorithm>
#include <memory>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

#include <QRegularExpression>
#include <QStringList>

#include "core/geometry.h"
#include "core/house_numbers.h"
#include "core/logging.h"
#include "core/place_questions.h"
#include "core/region_package.h"
#include "core/search_words.h"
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

std::optional<MapCoord> to_position(const std::optional<Point2i> &point, enum projection pro) {
    return point ? std::make_optional(MapCoord{*point, pro}) : std::nullopt;
}

/** Reads the items that a map driver has found */
class ItemSearch {
   public:
    ItemSearch(
        const SearchRequest &request, const std::function<void(SearchResult)> &found, const SearchProgress &progress)
        : m_request(request), m_found(found), m_progress(progress) {}

    /** @return Whether the search should go on */
    bool search(const Map &map) {
        const ItemRef &parent = m_request.parent->item;
        const std::unique_ptr<ItemReader> reader = map.driver().search(
            {.level = m_request.level,
             .parent = {parent.id_hi, parent.id_lo},
             .text = m_request.text.toStdString(),
             .partial = m_request.partial});
        if (!reader) return true;
        MapItem item(*reader, map.projection(), map.projection());
        for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
            if (!m_progress()) return false;
            if (step == ItemReader::Step::Busy) continue;
            switch (m_request.level) {
                case SearchLevel::Town:
                    addTown(item, map);
                    break;
                case SearchLevel::Street:
                    addStreet(item, map);
                    break;
                default:
                    addHouseNumbers(item, map);
                    break;
            }
        }
        return true;
    }

   private:
    const SearchRequest &m_request;
    const std::function<void(SearchResult)> &m_found;
    const SearchProgress &m_progress;
    std::set<std::tuple<MapId, int, int>> m_known; /**< Items that were already found */

    bool isKnown(const ItemRef &item) { return !m_known.emplace(item.map, item.id_hi, item.id_lo).second; }

    void addTown(MapItem &item, const Map &map) {
        ItemRef unique = item.ref();
        /* a town can have more than one name */
        item.forEach(attr_town_streets_item, [&](const Attribute &attribute) {
            const auto *streets = std::get_if<ItemLink>(&attribute.value);
            if (!streets) return;
            unique.id_hi = streets->id.hi;
            unique.id_lo = streets->id.lo;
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
        const std::string street = item.text(attr_street_name).toStdString();
        if (!street.empty() && !linguistics_name_match(street, m_request.parent->name.toStdString())) return;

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

/** Nobody reads more of them */
constexpr std::size_t max_index_results = 1000;

/** @param position The one of the row */
PoiResult to_poi(const PlaceIndex::Row &row, MapId map, const MapCoord &position, const GeoCoord &center) {
    PoiResult ret;
    ret.type = row.item;
    for (const QString &name : {row.names.value(0), row.brand, row.operated_by}) {
        if (ret.name.isEmpty()) ret.name = name.simplified();
    }
    ret.position = position;
    ret.distance = static_cast<int>(meters_between(center, row.position));
    ret.address.street = row.street;
    ret.address.house_number = row.house_number;
    /* without a number it is only the closest one */
    ret.address.near_street = !row.street.isEmpty() && row.house_number.isEmpty();
    ret.address.district = row.district;
    ret.address.town = row.town;
    ret.address.postal = row.postcode;
    if (const Country *country = find_country(row.country.toStdString())) ret.address.country = country->localName();
    ret.tag = row.tag;
    ret.ref = {map, row.id};
    return ret;
}

/** In meters. What is in the same step from the center is at a similar distance for somebody who drives there. */
constexpr int similar_distance = 500;

/** Leave out the places that are closed for good, and put the car parks first that are likely to be for everybody */
void use_details(std::vector<PoiResult> &results, const PlaceIndex &index, bool are_car_parks, const SearchStop &stop) {
    static const QRegularExpression never_open(
        "^\\s*(24/7 |Mo-Su )?(closed|off)\\s*$", QRegularExpression::CaseInsensitiveOption);
    std::vector<qint64> ids;
    for (const PoiResult &result : results) ids.push_back(result.ref.row);
    std::set<qint64> closed, open_to_all, for_customers;
    /* what is missing because there was no time isn't known, the places are shown anyway */
    for (const PlaceIndex::Detail &detail : index.details(ids, stop)) {
        if (detail.key == QLatin1String("opening_hours") && never_open.match(detail.value).hasMatch())
            closed.insert(detail.poi);
        else if (detail.key == QLatin1String("access") && detail.value == QLatin1String("customers"))
            for_customers.insert(detail.poi);
        else if (
            detail.key == QLatin1String("fee") ||
            (detail.key == QLatin1String("access") &&
             (detail.value == QLatin1String("yes") || detail.value == QLatin1String("permissive"))))
            open_to_all.insert(detail.poi);
    }
    std::erase_if(results, [&](const PoiResult &result) { return closed.contains(result.ref.row); });
    if (!are_car_parks) return;
    std::ranges::stable_sort(results, {}, [&](const PoiResult &result) {
        const qint64 row = result.ref.row;
        const bool is_first = !for_customers.contains(row) && (!result.name.isEmpty() || open_to_all.contains(row));
        return std::pair(result.distance / similar_distance, !is_first);
    });
}

/**
 * @param tags Of the places, empty for all that have a name
 * @return Nothing if the index can't be used, or not now
 */
std::optional<PoiSummary> search_index(
    const Map &map, const PoiRequest &request, const GeoCoord &center, const QStringList &tags,
    const std::function<void(PoiResult)> &found, const SearchStop &stop) {
    const PlaceIndex &index = *map.driver().placeIndex();
    const std::size_t limit = std::min(request.index_limit, max_index_results);
    std::vector<PoiResult> results;
    bool has_more = false;
    for (std::size_t count = limit;; count = std::min(count * 4, max_index_results)) {
        const PlaceIndex::Rows rows = index.nearest(
            {.center = center, .distance = request.index_distance, .tags = tags, .limit = static_cast<int>(count)},
            stop);
        std::vector<PoiResult> usable;
        for (const PlaceIndex::Row &row : rows.rows) {
            const enum projection pro = request.center.pro;
            const std::optional<Point2i> position = from_geo(pro, row.position);
            if (!position) continue;
            PoiResult result = to_poi(row, map.id(), {*position, pro}, center);
            /* nobody looks for one of a thousand kinds of places without knowing its name */
            if (!tags.isEmpty() || !result.name.isEmpty()) usable.push_back(std::move(result));
        }
        /* if there was no time for this question, the one before may have found more */
        if (usable.size() >= results.size()) results = std::move(usable);
        const bool is_stopped = stop.isDue() || index.failed();
        if (results.size() < limit && !rows.complete && !is_stopped && count < max_index_results) continue;
        /* If it has stopped later, these are still the closest ones. The rest comes when somebody asks for more. */
        if (results.empty() && !rows.complete && limit > 0) return std::nullopt;
        has_more = results.size() > limit || (!rows.complete && (is_stopped || count < max_index_results));
        break;
    }

    std::ranges::stable_sort(results, {}, &PoiResult::distance);
    if (results.size() > limit) results.resize(limit);
    use_details(results, index, tags.contains(QStringLiteral("amenity=parking")), stop);
    for (PoiResult &result : results) found(std::move(result));
    return PoiSummary{
        .distance = request.index_distance, .has_more = has_more && limit < max_index_results, .has_map = true};
}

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
        if (request.level != SearchLevel::Town && request.parent->item.map != map.id()) continue;
        if (!search.search(map)) return;
    }
}

/** The ones without an index
 * @param types The ones that are wanted, all if it isn't set
 * @return Whether they have any point of interest there, see PoiSummary::has_map */
static bool read_pois(
    const std::vector<Map> &maps, const PoiRequest &request, const std::optional<std::vector<ItemType>> &types,
    const std::function<void(PoiResult)> &found, const SearchProgress &progress, const std::atomic<bool> *canceled) {
    const enum projection pro = request.center.pro;
    const Point2i center = request.center.point;
    std::vector<PoiResult> results;

    bool has_map = false;
    MapCursor cursor(maps, {.area = area_around(center, pro, request.distance), .pro = pro}, canceled);
    while (MapItem *item = cursor.next()) {
        if (!progress()) return has_map;
        const ItemType type = item->type();
        const bool is_wanted = !types || std::ranges::find(*types, type) != types->end();
        if (!type.isPoi() || (has_map && !is_wanted)) continue;
        const std::optional<Point2i> position = item->position();
        if (!position) continue;
        const double distance = map_distance(pro, center, *position);
        if (distance > request.distance) continue;
        /* Everything else may only be the end of something large. The map of Wales has some lines in Bristol and even
         * an area around London. */
        has_map = true;
        if (!is_wanted) continue;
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
        result.address.postal = item->text(attr_postal);
    }

    std::ranges::stable_sort(results, {}, &PoiResult::distance);
    if (results.size() > request.limit) results.resize(request.limit);
    AddressFinder finder(maps, canceled);
    for (PoiResult &result : results) {
        if (!progress()) break;
        Address address = finder.find(result.position.point, pro);
        Address &own = result.address;
        if (!own.street.isEmpty()) {
            /* the postal code belongs to the house that is the closest one */
            if (address.street != own.street || address.house_number != own.house_number) address.postal.clear();
            address.street = own.street;
            address.house_number = own.house_number;
            address.near_street = false;
        }
        if (!own.postal.isEmpty()) address.postal = own.postal;
        own = std::move(address);
        found(std::move(result));
    }
    return has_map;
}

PoiSummary search_pois(
    const MapCollection &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
    const SearchProgress &progress, const std::atomic<bool> *canceled) {
    PoiSummary ret{.distance = request.distance};
    const GeoCoord center = to_geo(request.center.pro, request.center.point);
    QStringList tags;
    std::optional<std::vector<ItemType>> types;
    if (!request.categories.isEmpty()) {
        const SearchWords words = SearchWords::load({});
        types.emplace();
        for (const QString &id : request.categories) {
            const SearchCategory *category = words.category(id);
            if (!category) continue;
            tags += category->tags;
            types->insert(types->end(), category->items.begin(), category->items.end());
        }
    }
    else if (request.type) {
        types = {*request.type};
    }
    std::vector<Map> elsewhere;
    for (const Map &package : maps.all()) {
        if (!package.package() || !package.isEnabled(MapUse::Search)) continue;
        const Map map = package.forUse(MapUse::Search);
        const bool has_index = map && map.driver().placeIndex();
        if (request.more_of != MapId::None) {
            if (!has_index || request.more_of != map.id()) continue;
        }
        else if (!package.package()->contains(center)) {
            if (has_index) elsewhere.push_back(map);
            continue;
        }
        if (types && tags.isEmpty()) {
            if (request.categories.isEmpty()) tags = SearchWords::load({}).tagsOf(*request.type);
            if (tags.isEmpty()) break;
        }
        if (has_index) {
            const SearchStop stop = SearchStop(canceled).within(request.index_time);
            const std::optional<PoiSummary> summary = search_index(map, request, center, tags, found, stop);
            if (summary) return *summary;
            if (stop.isCanceled()) return ret;
            qCWarning(lcSearch).noquote() << "The places nearby can't be read from the package" << map.options().path;
            /* the disk may be faster the next time */
            ret.has_more = request.more_of != MapId::None;
        }
        if (ret.failed.isEmpty()) ret.failed = package.package()->name();
    }
    /* the results of two sources in one list would have places twice */
    if (request.more_of != MapId::None) return ret;
    if (tags.isEmpty() || request.categories.isEmpty()) elsewhere.clear();
    bool is_empty = true;
    const auto add = [&](PoiResult result) {
        is_empty = false;
        found(std::move(result));
    };
    const auto read_other_maps = [&] {
        ret.has_map = read_pois(maps.maps(MapUse::Search), request, types, add, progress, canceled);
        return !is_empty || (canceled && *canceled);
    };
    if (request.other_maps_first && read_other_maps()) return ret;
    /* The search for a text only knows packages, and finds the places on the other side of the border, too. The list
     * behind its results must not have less. The other maps aren't searched that far, so they come after it. */
    for (const Map &map : elsewhere) {
        const SearchStop stop = SearchStop(canceled).within(request.index_time);
        std::optional<PoiSummary> summary = search_index(map, request, center, tags, add, stop);
        if (stop.isCanceled()) return ret;
        if (!summary || is_empty) continue;
        summary->failed = ret.failed;
        return *summary;
    }
    if (!request.other_maps_first) read_other_maps();
    return ret;
}

QStringList find_categories(const std::vector<Map> &maps, std::size_t limit, const std::atomic<bool> &canceled) {
    const SearchWords words = SearchWords::load({});
    QStringList ret;
    for (const SearchCategory &category : words.categories | std::views::take(limit)) {
        const auto has_it = [&](const Map &map) {
            const PlaceIndex *index = map.driver().placeIndex();
            return index ? index->has(category.tags) || index->failed() : !category.items.empty();
        };
        if (canceled) return {};
        if (std::ranges::any_of(maps, has_it)) ret += category.id;
    }
    return ret;
}
