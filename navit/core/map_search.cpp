#include "core/map_search.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

#include <QRegularExpression>
#include <QStringList>

#include "core/clock.h"
#include "core/geometry.h"
#include "core/house_numbers.h"
#include "core/logging.h"
#include "core/opening_texts.h"
#include "core/place_details.h"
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
                if (!place.municipality.isEmpty()) parts << place.municipality;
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
/** In meters. What is in the same step from the center is at a similar distance for somebody who drives there. */
constexpr int similar_distance = 500;

/** @param position The one of the row */
PoiResult to_poi(const MapRow &found, const MapCoord &position, const GeoCoord &center) {
    const PlaceIndex::Row &row = found.row;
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
    ret.ref = {found.map->map, row.id};
    return ret;
}

/** @brief The search for points of interest in the packages and in the other maps, see search_pois() */
class PoiSearch {
   public:
    PoiSearch(
        const MapCollection &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
        const SearchProgress &progress, const std::atomic<bool> *canceled)
        : m_maps(maps.maps(MapUse::Search)),
          m_request(request),
          m_found(found),
          m_progress(progress),
          m_canceled(canceled) {
        findKinds();
        if (!m_types || !m_tags.isEmpty()) findPackages(maps);
    }

    PoiSummary run() {
        const bool is_first_page = m_request.more_of.empty();
        /* one of them was removed, and the others alone would have a hole in their list */
        if (!is_first_page && m_packages.size() != m_request.more_of.size()) return m_summary;
        readPackages();
        if (m_stop.isCanceled()) return m_summary;
        if (!is_first_page && (m_is_too_slow || m_packages.empty())) {
            /* the disk may be faster the next time */
            m_summary.has_more = true;
            m_summary.maps = m_request.more_of;
            return m_summary;
        }

        std::vector<PoiResult> results = resultsOfPackages();
        const std::size_t limit =
            m_packages.empty() ? m_request.limit : std::min(m_request.index_limit, max_index_results);
        std::erase_if(m_maps, [](const Map &map) { return map.package() || map.driver().placeIndex(); });
        const bool needs_others = !m_maps.empty() && !isInPackages();
        std::size_t shown = 0;
        if (needs_others) {
            /* what is closer than the border can't be in the other maps */
            const int first = static_cast<int>(distanceToBorder() / similar_distance) * similar_distance;
            while (shown < std::min(limit, results.size()) && results[shown].distance < first) shown++;
            show({results.begin(), results.begin() + static_cast<std::ptrdiff_t>(shown)});
            if (!m_progress()) return m_summary;
            results.erase(results.begin(), results.begin() + static_cast<std::ptrdiff_t>(shown));
            /* they can wait until somebody has seen all of these */
            if (shown == limit && limit > 0)
                m_summary.has_more = true;
            else if (!addOthers(results))
                return m_summary;
        }
        const bool is_first = std::exchange(m_has_shown, false);
        if (results.size() > limit - shown) {
            m_summary.has_more |= !m_packages.empty();
            results.resize(limit - shown);
        }
        m_summary.has_map |= is_first || !results.empty();
        show(std::move(results));
        m_summary.has_more = m_summary.has_more && limit < max_index_results;
        m_summary.distance = m_packages.empty() || needs_others ? m_request.distance : m_request.index_distance;
        /* on a later page also the ones that have failed since the first one */
        for (const SearchedMap &package : m_used) {
            m_summary.maps.push_back(package.map);
            m_summary.has_map |= package.distanceTo(m_center) == 0;
        }
        return m_summary;
    }

   private:
    std::vector<Map> m_maps;
    const PoiRequest &m_request;
    const std::function<void(PoiResult)> &m_found;
    const SearchProgress &m_progress;
    const std::atomic<bool> *m_canceled;
    const SearchStop m_stop = SearchStop(m_canceled).within(m_request.index_time);
    const GeoCoord m_center = to_geo(m_request.center.pro, m_request.center.point);

    QStringList m_tags;                           /**< Of the places, empty for all that have a name */
    std::optional<std::vector<ItemType>> m_types; /**< The ones in the other maps, all if it isn't set */
    bool m_open_first = false;                    /**< See SearchCategory::open_first */
    std::vector<Map> m_searched;                  /**< They stay open for the m_packages */
    std::vector<SearchedMap> m_packages;          /**< The ones nearby that can be searched, the closest one first */
    MapRows m_rows;                               /**< What they have, the closest one first */
    /** The packages whose area isn't searched in the other maps. These are the #m_packages, and the ones that have
     * failed after the first page: the list already has places from there, the other maps would have them again. */
    std::vector<SearchedMap> m_used;
    bool m_is_too_slow = false; /**< A package had no time to answer, but hasn't failed */
    PoiSummary m_summary{.distance = m_request.distance};
    bool m_has_shown = false;

    void findKinds() {
        if (!m_request.categories.isEmpty()) {
            const SearchWords words = SearchWords::load({});
            m_types.emplace();
            m_open_first = true;
            for (const QString &id : m_request.categories) {
                const SearchCategory *category = words.category(id);
                if (!category) continue;
                m_open_first &= category->open_first;
                m_tags += category->tags;
                m_types->insert(m_types->end(), category->items.begin(), category->items.end());
            }
        }
        else if (m_request.type) {
            m_types = {*m_request.type};
            m_tags = SearchWords::load({}).tagsOf(*m_request.type);
        }
    }

    void findPackages(const MapCollection &maps) {
        std::vector<std::pair<double, Map>> packages;
        for (const Map &map : maps.all()) {
            if (!map.package() || !map.isEnabled(MapUse::Search)) continue;
            const double distance = map.package()->distanceTo(m_center);
            if (distance <= m_request.index_distance) packages.emplace_back(distance, map);
        }
        std::ranges::stable_sort(packages, {}, &std::pair<double, Map>::first);
        for (const auto &[distance, package] : packages) {
            const Map map = package.forUse(MapUse::Search);
            const PlaceIndex *index = map ? map.driver().placeIndex() : nullptr;
            if (!m_request.more_of.empty() && (!index || !std::ranges::count(m_request.more_of, map.id()))) continue;
            if (!index) {
                m_summary.failed += package.package()->name();
                continue;
            }
            m_searched.push_back(map);
            m_packages.push_back({.map = map.id(), .index = index, .name = map.options().path});
            m_packages.back().package = map.package();
        }
    }

#pragma region Packages

    /** Ask all packages for their closest places. The ones that can't be read aren't used at all. */
    void readPackages() {
        double reach = std::numeric_limits<double>::max();
        std::vector<MapRows> found;
        for (std::size_t i = 0; i < m_packages.size();) {
            /* a slow one leaves enough time for the others */
            const bool is_last = i + 1 == m_packages.size();
            if (std::optional<MapRows> rows =
                    read(m_packages[i], is_last ? m_stop : m_stop.within(m_stop.left() / 2))) {
                /* the package may have something else behind the last one */
                if (m_has_more_rows && !rows->empty()) reach = std::min(reach, distanceOf(rows->back()));
                m_summary.has_more |= m_has_more_rows;
                found.push_back(std::move(*rows));
                i++;
                continue;
            }
            if (m_stop.isCanceled()) return;
            qCWarning(lcSearch).noquote() << "The places nearby can't be read from the package" << m_packages[i].name;
            m_summary.failed += m_packages[i].package->name();
            m_is_too_slow |= !m_packages[i].index->failed();
            if (!m_request.more_of.empty()) m_used.push_back(m_packages[i]);
            m_packages.erase(m_packages.begin() + static_cast<std::ptrdiff_t>(i));
        }
        m_used.insert(m_used.begin(), m_packages.begin(), m_packages.end());
        /* only now the addresses of the m_packages are the last ones */
        for (std::size_t i = 0; i < found.size(); i++) {
            for (MapRow &row : found[i]) {
                row.map = &m_packages[i];
                if (distanceOf(row) <= reach) add_row(m_rows, std::move(row));
            }
        }
        std::ranges::stable_sort(m_rows, {}, [&](const MapRow &row) { return distanceOf(row); });
    }

    bool m_has_more_rows = false; /**< Whether read() may find more with a larger limit */

    /** @return Nothing if the index can't be used, or not now */
    std::optional<MapRows> read(const SearchedMap &package, const SearchStop &stop) {
        const PlaceIndex &index = *package.index;
        const std::size_t limit = std::min(m_request.index_limit, max_index_results);
        MapRows ret;
        for (std::size_t count = limit;; count = std::min(count * 4, max_index_results)) {
            PlaceIndex::Rows rows = index.nearest(
                {.center = m_center,
                 .distance = m_request.index_distance,
                 .tags = m_tags,
                 .limit = static_cast<int>(count)},
                stop);
            MapRows usable;
            for (PlaceIndex::Row &row : rows.rows) {
                /* nobody looks for one of a thousand kinds of places without knowing its name */
                const bool has_name =
                    !row.names.value(0).isEmpty() || !row.brand.isEmpty() || !row.operated_by.isEmpty();
                if (!m_tags.isEmpty() || has_name) usable.push_back({&package, std::move(row)});
            }
            /* if there was no time for this question, the one before may have found more */
            if (usable.size() >= ret.size()) ret = std::move(usable);
            const bool is_stopped = stop.isDue() || index.failed();
            if (ret.size() < limit && !rows.complete && !is_stopped && count < max_index_results) continue;
            /* If it has stopped later, these are still the closest ones. The rest comes when somebody asks for more. */
            if (ret.empty() && !rows.complete && limit > 0) return std::nullopt;
            m_has_more_rows = ret.size() > limit || (!rows.complete && (is_stopped || count < max_index_results));
            break;
        }
        std::ranges::stable_sort(ret, {}, [&](const MapRow &row) { return distanceOf(row); });
        if (ret.size() > limit) ret.resize(limit);
        return ret;
    }

    double distanceOf(const MapRow &found) const { return meters_between(m_center, found.row.position); }

    std::vector<PoiResult> resultsOfPackages() const {
        std::vector<PoiResult> ret;
        for (const MapRow &row : m_rows) {
            const enum projection pro = m_request.center.pro;
            if (const std::optional<Point2i> position = from_geo(pro, row.row.position))
                ret.push_back(to_poi(row, {*position, pro}, m_center));
        }
        return ret;
    }

    /** @return How far everything is in the area of the same package, 0 if the center is in none */
    double distanceToBorder() const {
        double ret = 0;
        for (const SearchedMap &package : m_used) {
            if (package.distanceTo(m_center) == 0) ret = std::max(ret, package.package->distanceToBorder(m_center));
        }
        return ret;
    }

    bool isInPackages(const GeoCoord &position) const {
        return std::ranges::any_of(
            m_used, [&](const SearchedMap &package) { return package.package->contains(position); });
    }

    /** @return Whether everything within the PoiRequest::distance is in packages, so that no other map is needed */
    bool isInPackages() const {
        if (m_used.empty()) return false;
        const double distance = m_request.distance;
        if (distanceToBorder() >= distance) return true;
        /* it doesn't matter if a small corner is missing, between two packages there can always be one */
        constexpr int steps = 8;
        constexpr double degree = 111'195;
        const double north = distance / degree / steps, east = north / std::cos(m_center.lat * std::numbers::pi / 180);
        for (int y = -steps; y <= steps; y++) {
            for (int x = -steps; x <= steps; x++) {
                if (x * x + y * y > steps * steps) continue;
                const GeoCoord position{
                    .lat = m_center.lat + y * north, .lng = std::remainder(m_center.lng + x * east, 360)};
                if (!isInPackages(position)) return false;
            }
        }
        return true;
    }

#pragma endregion
#pragma region Other maps

    /** Add what the maps without an index have outside of the packages, to a list that is sorted by the distance
     * @return Whether the search should go on */
    bool addOthers(std::vector<PoiResult> &results) {
        const auto count = static_cast<std::ptrdiff_t>(results.size());
        const enum projection pro = m_request.center.pro;
        const Point2i center = m_request.center.point;
        MapCursor cursor(m_maps, {.area = area_around(center, pro, m_request.distance), .pro = pro}, m_canceled);
        while (MapItem *item = cursor.next()) {
            if (!m_progress()) return false;
            const ItemType type = item->type();
            const bool is_wanted = !m_types || std::ranges::find(*m_types, type) != m_types->end();
            if (!type.isPoi() || (m_summary.has_map && !is_wanted)) continue;
            const std::optional<Point2i> position = item->position();
            if (!position) continue;
            const double distance = map_distance(pro, center, *position);
            if (distance > m_request.distance) continue;
            /* Everything else may only be the end of something large. The map of Wales has some lines in Bristol and
             * even an area around London. */
            m_summary.has_map = true;
            if (!is_wanted) continue;
            const QString name = item->text(attr_label);
            /* the label of many buildings is just their number */
            if (name.isEmpty() || (type == type_poly_building && name == item->text(attr_house_number))) continue;
            if (isInPackages(to_geo(pro, *position)) || isKnownToPackages(type, name, to_geo(pro, *position))) continue;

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
        std::ranges::stable_sort(results.begin() + count, results.end(), {}, &PoiResult::distance);
        std::ranges::inplace_merge(results, results.begin() + count, {}, &PoiResult::distance);
        return !m_stop.isCanceled();
    }

    /** A package also has what is just outside of its area */
    bool isKnownToPackages(ItemType type, const QString &name, const GeoCoord &position) const {
        /* in meters: the entrance of a shop, or its building */
        constexpr double same_place = 60, same_point = 20;
        return std::ranges::any_of(m_rows, [&](const MapRow &found) {
            const PlaceIndex::Row &row = found.row;
            const double distance = meters_between(row.position, position);
            if (distance > same_place) return false;
            if (distance <= same_point && row.item == type) return true;
            return (row.names + QStringList{row.brand}).contains(name, Qt::CaseInsensitive);
        });
    }

    void addAddress(PoiResult &result) {
        Address address = m_finder.find(result.position.point, result.position.pro);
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
    }
    AddressFinder m_finder{m_maps, m_canceled};

#pragma endregion

    void show(std::vector<PoiResult> results) {
        if (!m_packages.empty()) useDetails(results);
        m_has_shown = !results.empty();
        for (PoiResult &result : results) {
            if (!result.ref) {
                if (std::ranges::count(m_request.known, result.position.point)) continue;
                if (!m_progress()) return;
                addAddress(result);
            }
            m_found(std::move(result));
        }
    }

    /** Add the opening hours, and leave out the places that are closed for good. The car parks that are likely to be
     * for everybody come first, and what is closed now comes last if that is a kind of place that is needed at once. */
    void useDetails(std::vector<PoiResult> &results) const {
        static const QRegularExpression never_open(
            "^\\s*(24/7 |Mo-Su )?(closed|off)\\s*$", QRegularExpression::CaseInsensitiveOption);
        /* reading the other maps doesn't count */
        const SearchStop stop = SearchStop(m_canceled).within(m_request.index_time);
        std::set<std::pair<MapId, qint64>> closed, open_to_all, for_customers;
        std::map<std::pair<MapId, qint64>, PlaceHours> hours;
        for (const SearchedMap &package : m_packages) {
            std::vector<qint64> ids;
            for (const PoiResult &result : results) {
                if (result.ref.map == package.map) ids.push_back(result.ref.row);
            }
            if (ids.empty()) continue;
            /* what is missing because there was no time isn't known, the places are shown anyway */
            for (const PlaceIndex::Detail &detail : package.index->details(ids, stop)) {
                const std::pair place(package.map, detail.poi);
                if (detail.key == QLatin1String("hours")) hours[place] = place_hours(detail.value, package.package);
                if (detail.key == QLatin1String("opening_hours") && never_open.match(detail.value).hasMatch())
                    closed.insert(place);
                else if (detail.key == QLatin1String("access") && detail.value == QLatin1String("customers"))
                    for_customers.insert(place);
                else if (
                    detail.key == QLatin1String("fee") ||
                    (detail.key == QLatin1String("access") &&
                     (detail.value == QLatin1String("yes") || detail.value == QLatin1String("permissive"))))
                    open_to_all.insert(place);
            }
        }
        const auto idOf = [](const PoiResult &result) { return std::pair(result.ref.map, result.ref.row); };
        std::erase_if(results, [&](const PoiResult &result) { return closed.contains(idOf(result)); });
        for (PoiResult &result : results) {
            if (const auto found = hours.find(idOf(result)); found != hours.end()) result.hours = found->second;
        }
        if (m_tags.contains(QStringLiteral("amenity=parking"))) {
            std::ranges::stable_sort(results, {}, [&](const PoiResult &result) {
                const bool is_first = !for_customers.contains(idOf(result)) &&
                                      (!result.name.isEmpty() || open_to_all.contains(idOf(result)));
                return std::pair(result.distance / similar_distance, !is_first);
            });
        }
        if (m_open_first) {
            OpeningTexts now(Clock::now());
            std::ranges::stable_partition(results, [&](const PoiResult &result) {
                return now.state(result.hours).kind != OpeningState::Kind::Closed;
            });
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
        if (request.level != SearchLevel::Town && request.parent->item.map != map.id()) continue;
        if (!search.search(map)) return;
    }
}

PoiSummary search_pois(
    const MapCollection &maps, const PoiRequest &request, const std::function<void(PoiResult)> &found,
    const SearchProgress &progress, const std::atomic<bool> *canceled) {
    return PoiSearch(maps, request, found, progress, canceled).run();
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
