#include "core/along_route.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <utility>

#include <QRegularExpression>

#include "core/geometry.h"
#include "core/opening_texts.h"
#include "core/place_details.h"
#include "core/place_finder.h"
#include "core/place_questions.h"
#include "core/query_parser.h"
#include "core/search_ranking.h"
#include "core/search_words.h"
#include "core/text_normaliser.h"
#include "core/translations.h"

namespace {

/* what is worse than a longer detour, in seconds */
/** Nobody drives to a place that is closed then, as long as there is another one within reach */
constexpr double kClosed = 1800;
/** A car park without a name can be anything, and the map doesn't know that */
constexpr double kNameless = 90;
/** For a name that only has some of the words of the user */
constexpr double kOtherName = 1200;
/** What takes longer isn't along the route any more */
constexpr double kMaxDetour = 45 * 60;

/** The next sections are shorter than the ones that are far away: who needs something soon wants to choose */
constexpr double kGrowth = 1.5;
/** So many of each section are looked at closely: their names and hours */
constexpr std::size_t kPerSection = 8, kPerSectionWithText = 40;
/** The entrances of a place, or the two rows of pumps of a petrol station, in meters */
constexpr double kSamePlace = 80;
/** A stop that was made of a place is exactly there, in meters */
constexpr double kAtStop = 10;
constexpr double kMinSimilarity = 0.6;

/** @brief Something in the corridor, most of these are never looked at again */
struct Nearby {
    std::size_t map = 0; /**< Index into the packages, only if it has an #id */
    qint64 id = 0;
    Point2i point;
    RouteCorridor::Spot spot;
    double distance = 0; /**< See PlaceAlong::distance */
    double cost = 0;     /**< In seconds, what is lower is better */
    std::size_t section = 0;
    std::optional<FoundPlace> place = {}; /**< As soon as it was read */
    bool isClosed = false;
    bool isUsed = false;
};

class AlongSearch {
   public:
    AlongSearch(
        const MapCollection &maps, const AlongRequest &request, const RouteCorridor &corridor, const QDateTime &now,
        const std::atomic<bool> *canceled)
        : m_maps(maps), m_request(request), m_corridor(corridor), m_now(now), m_canceled(canceled), m_stop(canceled) {}

    AlongResults run() {
        m_ret.route = m_corridor.route()->number;
        if (m_corridor.isEmpty() || m_request.limit == 0) return m_ret;
        findPackages();
        readStops();
        readWords();
        if (m_tags.isEmpty() && m_items.empty() && m_name.isEmpty()) return m_ret;
        m_areas = m_corridor.areas();
        askPackages();
        readOthers();
        describe();
        choose();
        if (m_stop.isCanceled()) return {};
        std::ranges::stable_sort(m_ret.places, {}, &PlaceAlong::distance);
        return std::move(m_ret);
    }

   private:
    const MapCollection &m_maps;
    const AlongRequest &m_request;
    const RouteCorridor &m_corridor;
    const QDateTime m_now;
    const std::atomic<bool> *const m_canceled;
    const SearchStop m_stop;

    std::vector<Map> m_opened; /**< They stay open for the #m_packages */
    std::vector<SearchedMap> m_packages;
    std::vector<Map> m_others; /**< Without an index */
    SearchWords m_words;
    QStringList m_tags;
    std::vector<ItemType> m_items; /**< The same in the other maps */
    QueryWords m_name;
    std::optional<NameMatcher> m_matcher;
    std::vector<CoordRect> m_areas;
    std::vector<Nearby> m_found;
    AlongResults m_ret;

    std::vector<std::pair<GeoCoord, QString>> m_stops; /**< The ones of the trip, with their names */

    void readStops() {
        for (const RouteWaypoint &stop : m_corridor.route()->waypoints)
            m_stops.emplace_back(to_geo(stop.pro, stop.point), stop.description);
    }

    /** Whether the driver goes there already. A petrol station can be in the map twice, as a point and as an area. */
    bool isStop(const FoundPlace &place) const {
        return std::ranges::any_of(m_stops, [&](const auto &stop) {
            const double distance = meters_between(place.position, stop.first);
            return distance <= kAtStop || (distance <= kSamePlace && !place.name.isEmpty() &&
                                           stop.second.startsWith(place.name, Qt::CaseInsensitive));
        });
    }

    void findPackages() {
        const std::vector<CoordRect> areas = m_corridor.areas();
        for (const Map &map : m_maps.all()) {
            if (!map.isEnabled(MapUse::Search)) continue;
            const Map searched = map.forUse(MapUse::Search);
            const PlaceIndex *index = searched ? searched.driver().placeIndex() : nullptr;
            if (!map.package() && !index) {
                if (searched) m_others.push_back(searched);
                continue;
            }
            if (map.package() && m_corridor.route()->pro == projection_mg) {
                const CoordRect &bounds = map.package()->bounds;
                if (std::ranges::none_of(areas, [&](const CoordRect &area) { return area.intersects(bounds); }))
                    continue;
            }
            const QString name = map.package() ? map.package()->name() : QString();
            if (!index) {
                m_ret.failed += name;
                continue;
            }
            m_opened.push_back(searched);
            m_packages.push_back({.map = searched.id(), .index = index, .name = name, .package = searched.package()});
        }
    }

    void readWords() {
        QStringList languages = Translations::languages();
        for (const SearchedMap &map : m_packages) {
            if (map.package) languages += map.package->languages;
        }
        languages.removeDuplicates();
        m_words = SearchWords::load(languages);
        QStringList categories = m_request.categories;
        if (categories.isEmpty()) {
            const std::vector<QueryReading> readings = parse_query(m_request.text, m_words);
            const auto category = std::ranges::find_if(readings, [](const QueryReading &reading) {
                return reading.kind == QueryReading::Kind::Category && reading.place.isEmpty() && !reading.postcode &&
                       !reading.is_unlikely && !reading.is_corrected;
            });
            if (category != readings.end())
                categories = category->categories;
            else
                m_name = {.words = normalised_words(m_request.text)};
        }
        for (const QString &id : categories) {
            const SearchCategory *category = m_words.category(id);
            if (!category) continue;
            m_tags += category->tags;
            m_items.insert(m_items.end(), category->items.begin(), category->items.end());
        }
        if (is_too_short(m_name)) m_name = {};
        if (!m_name.isEmpty()) m_matcher.emplace(m_name, m_words);
    }

    void add(Nearby candidate) {
        const std::optional<RouteCorridor::Spot> spot = m_corridor.find(candidate.point);
        if (!spot || spot->isBehind || spot->detour > kMaxDetour) return;
        candidate.spot = *spot;
        candidate.distance = spot->place;
        candidate.cost += spot->detour;
        /* the first section ends at length * (1 / limit) ^ kGrowth */
        const double part = std::clamp(
            (candidate.distance - m_corridor.begin()) / std::max(m_corridor.end() - m_corridor.begin(), 1.), 0., 1.);
        const auto limit = static_cast<double>(m_request.limit);
        candidate.section = static_cast<std::size_t>(std::min(std::pow(part, 1 / kGrowth) * limit, limit - 1));
        m_found.push_back(std::move(candidate));
    }

#pragma region Maps

    void askPackages() {
        PlaceIndex::Along query{.areas = {}, .tags = m_tags};
        const projection pro = m_corridor.route()->pro;
        for (const CoordRect &area : m_areas)
            query.areas.emplace_back(to_geo(pro, {area.left, area.bottom}), to_geo(pro, {area.right, area.top}));
        if (!m_name.isEmpty()) query.words = to_question(m_name, m_words, false).words;
        const SearchStop stop = m_stop.within(m_request.time_limit);
        for (std::size_t i = 0; i < m_packages.size(); i++) {
            const PlaceIndex &index = *m_packages[i].index;
            const bool isLast = i + 1 == m_packages.size();
            const PlaceIndex::Spots found = index.along(query, isLast ? stop : stop.within(stop.left() / 2));
            if (m_stop.isCanceled()) return;
            m_ret.isComplete &= found.complete;
            if (!found.complete && found.spots.empty()) m_ret.failed += m_packages[i].name;
            for (const PlaceIndex::Spot &spot : found.spots) {
                const std::optional<Point2i> point = from_geo(pro, spot.position);
                if (point) add({.map = i, .id = spot.id, .point = *point, .cost = spot.has_name ? 0 : kNameless});
            }
        }
    }

    /** The maps without an index have to be read, but only near the route */
    void readOthers() {
        if (m_others.empty()) return;
        const projection pro = m_corridor.route()->pro;
        const SearchStop stop = m_stop.within(m_request.time_limit);
        /* the areas overlap, and each reading looks at whole tiles */
        constexpr int max_size = 20'000;
        std::vector<CoordRect> areas;
        for (const CoordRect &area : m_areas) {
            CoordRect both = areas.empty() ? area : areas.back();
            both.extend({area.left, area.bottom});
            both.extend({area.right, area.top});
            if (areas.empty() || std::max(both.width(), both.height()) > max_size)
                areas.push_back(area);
            else
                areas.back() = both;
        }
        const QStringList wanted = m_name.words;
        std::set<std::tuple<int, int, QString>> known;
        for (const CoordRect &area : areas) {
            MapCursor cursor(m_others, {.area = area, .pro = pro}, m_canceled);
            while (MapItem *item = cursor.next()) {
                if (stop.isDue()) {
                    m_ret.isComplete = false;
                    return;
                }
                const ItemType type = item->type();
                if (!type.isPoi()) continue;
                if (wanted.isEmpty() && std::ranges::find(m_items, type) == m_items.end()) continue;
                const std::optional<Point2i> position = item->position();
                if (!position) continue;
                FoundPlace place{.kind = FoundPlace::Kind::Poi, .item = type, .name = item->text(attr_label)};
                double cost = place.name.isEmpty() ? kNameless : 0;
                if (!wanted.isEmpty()) {
                    const NameMatch match = m_matcher->match({place.name});
                    if (!match.is_all_in_name || match.similarity < kMinSimilarity) continue;
                    cost = (1 - match.similarity) * kOtherName;
                }
                if (isInPackages(to_geo(pro, *position)) || !known.emplace(position->x, position->y, place.name).second)
                    continue;
                if (type.isCustomPoi()) place.icon = item->text(attr_icon_src);
                place.position = to_geo(pro, *position);
                place.address.street = item->text(attr_street_name);
                place.address.house_number = item->text(attr_house_number);
                place.address.postal = item->text(attr_postal);
                add({.point = *position, .cost = cost, .place = std::move(place)});
            }
        }
    }

    bool isInPackages(const GeoCoord &position) const {
        return std::ranges::any_of(
            m_packages, [&](const SearchedMap &map) { return map.package && map.package->contains(position); });
    }

#pragma endregion
#pragma region Choice

    /** Read what is known about the best ones of each section, and throw the others away */
    void describe() {
        std::ranges::stable_sort(m_found, {}, [](const Nearby &one) { return std::pair(one.section, one.cost); });
        const std::size_t limit = m_name.isEmpty() ? kPerSection : kPerSectionWithText;
        std::vector<std::size_t> counts(m_request.limit);
        /* what is left of an empty section is filled with the best of the others */
        std::erase_if(
            m_found, [&](const Nearby &one) { return counts[one.section]++ >= std::max(limit, m_request.limit); });
        const SearchStop stop = m_stop.within(m_request.time_limit);
        for (std::size_t i = 0; i < m_packages.size(); i++) {
            std::map<qint64, Nearby *> wanted;
            std::vector<qint64> ids;
            for (Nearby &one : m_found) {
                if (one.place || one.map != i) continue;
                wanted[one.id] = &one;
                ids.push_back(one.id);
            }
            if (ids.empty()) continue;
            for (PlaceIndex::Row &row : m_packages[i].index->rows(ids, stop).rows) {
                const auto found = wanted.find(row.id);
                if (found != wanted.end()) describe(*found->second, {&m_packages[i], std::move(row)});
            }
            readDetails(m_packages[i], ids, wanted, stop);
        }
        std::erase_if(m_found, [this](const Nearby &one) { return !one.place || isStop(*one.place); });
    }

    void describe(Nearby &candidate, const MapRow &found) const {
        int name = 0;
        if (m_matcher) {
            const NameMatch match = m_matcher->match(names_of(found.row), found.row.context);
            /* everything in Swansea has the word "swansea" */
            if (!match.is_all_in_name || match.similarity < kMinSimilarity) return;
            name = match.name;
            candidate.cost += (1 - match.similarity) * kOtherName;
        }
        FoundPlace place;
        place.name = name_of(found.row, name);
        place.position = found.row.position;
        describe_row(place, found);
        candidate.place = std::move(place);
    }

    void readDetails(
        const SearchedMap &map, const std::vector<qint64> &ids, const std::map<qint64, Nearby *> &wanted,
        const SearchStop &stop) const {
        static const QRegularExpression never_open(
            "^\\s*(24/7 |Mo-Su )?(closed|off)\\s*$", QRegularExpression::CaseInsensitiveOption);
        std::map<std::pair<qint64, QString>, OpeningTexts> clocks;
        for (const PlaceIndex::Detail &detail : map.index->details(ids, stop)) {
            const auto found = wanted.find(detail.poi);
            if (found == wanted.end() || !found->second->place) continue;
            Nearby &one = *found->second;
            if (detail.key == QLatin1String("hours")) {
                one.place->hours = place_hours(detail.value, map.package);
                OpeningTexts then(arrivalAt(one), HoursFormat());
                one.isClosed = then.state(one.place->hours).kind == OpeningState::Kind::Closed;
                if (one.isClosed) one.cost += kClosed;
            }
            else if (detail.key == QLatin1String("access") && detail.value == QLatin1String("customers"))
                one.cost += kNameless;
            else if (detail.key == QLatin1String("opening_hours") && never_open.match(detail.value).hasMatch())
                one.place.reset();
        }
    }

    QDateTime arrivalAt(const Nearby &one) const {
        return m_now.addMSecs(static_cast<qint64>(one.spot.arrival * 1000));
    }

    static bool isSame(const Nearby &a, const Nearby &b) {
        const double distance = meters_between(a.place->position, b.place->position);
        return distance <= kSamePlace && (a.place->name == b.place->name || a.place->name.isEmpty() ||
                                          b.place->name.isEmpty() || distance < kSamePlace / 8);
    }

    void use(Nearby &one) {
        one.isUsed = true;
        m_ret.places.push_back(
            {.place = *one.place,
             .point = one.point,
             .spot = one.spot,
             .distance = one.distance,
             .arrival = arrivalAt(one)});
    }

    void choose() {
        std::vector<Nearby *> best;
        for (Nearby &one : m_found) best.push_back(&one);
        std::ranges::stable_sort(best, {}, &Nearby::cost);
        std::vector<const Nearby *> used;
        const auto canBeUsed = [&](const Nearby &one, double space) {
            return !one.isUsed && std::ranges::none_of(used, [&](const Nearby *other) {
                return isSame(one, *other) || std::abs(one.distance - other->distance) < space;
            });
        };
        const auto tryAll = [&](double space, bool isOncePerSection, bool canBeClosed) {
            std::set<std::size_t> sections;
            for (const Nearby *one : used) sections.insert(one->section);
            for (Nearby *one : best) {
                if (used.size() >= m_request.limit) return;
                if (isOncePerSection && sections.contains(one->section)) continue;
                if (one->isClosed && !canBeClosed) continue;
                if (!canBeUsed(*one, space)) continue;
                sections.insert(one->section);
                used.push_back(one);
                use(*one);
            }
        };
        /* the last one of a section and the first one of the next can be in the same town */
        const double space = (m_corridor.end() - m_corridor.begin()) / static_cast<double>(m_request.limit) / 4;
        tryAll(std::min(space, 2000.), true, false);
        tryAll(space, false, false);
        tryAll(0, false, false);
        tryAll(0, false, true);
    }

#pragma endregion
};

}  // namespace

AlongResults find_along_route(
    const MapCollection &maps, const AlongRequest &request, const RouteCorridor &corridor, const QDateTime &now,
    const std::atomic<bool> *canceled) {
    return AlongSearch(maps, request, corridor, now, canceled).run();
}
