#include "core/route_signs.h"

#include <algorithm>
#include <functional>
#include <vector>

#include "core/route.h"

namespace {

/** @brief Leave out what the driver needs the least until there are only so many. The rest keeps its order. */
template <typename T>
void keepBest(QList<T> &list, qsizetype count, const std::function<bool(const T &)> &isNeeded) {
    if (list.size() <= count) return;
    QList<T> ret;
    qsizetype needed = std::min<qsizetype>(std::ranges::count_if(list, isNeeded), count), others = count - needed;
    for (const T &entry : list) {
        qsizetype &left = isNeeded(entry) ? needed : others;
        if (left <= 0) continue;
        left--;
        ret << entry;
    }
    list = ret;
}

}  // namespace

RoadClass road_class(ItemType type) {
    switch (type) {
        case type_highway_land:
        case type_highway_city:
            return RoadClass::Motorway;
        case type_street_n_lanes:
            return RoadClass::Trunk;
        case type_street_4_land:
        case type_street_4_city:
            return RoadClass::Primary;
        case type_street_0:
        case type_street_1_land:
        case type_street_1_city:
        case type_street_2_land:
        case type_street_2_city:
        case type_street_3_land:
        case type_street_3_city:
        case type_street_service:
        case type_living_street:
            return RoadClass::Other;
        default:
            return RoadClass::Unknown;
    }
}

SignFinder::SignFinder(const RouteResult &route) : m_route(route) {
    if (route.signs.empty()) return;
    for (const RouteSign &sign : route.signs) {
        for (const QString &place : sign.sign.places) m_places[place] = sign.segment;
    }
    const QString *last = nullptr;
    RoadClass lastClass = RoadClass::Unknown;
    for (std::size_t i = 0; i < route.segments.size(); i++) {
        const QString &numbers = route.segments[i].names.systematic;
        const RoadClass road = road_class(route.segments[i].item.type);
        /* a ramp has the number of the road that it leads to, but not its class */
        if (numbers.isEmpty() || road == RoadClass::Unknown) continue;
        if (last && *last == numbers && lastClass == road) {
            for (const QString &number : numbers.split(u';')) m_roads[number].back().segment = i;
            continue;
        }
        for (const QString &number : numbers.split(u';')) m_roads[number].push_back({.segment = i, .road = road});
        last = &numbers;
        lastClass = road;
    }
}

/** @return Unknown if the route doesn't use it later */
RoadClass SignFinder::classAfter(const QString &number, std::size_t segment) const {
    const auto road = m_roads.constFind(number);
    if (road == m_roads.constEnd()) return RoadClass::Unknown;
    const auto use = std::ranges::lower_bound(*road, segment, {}, &Use::segment);
    return use == road->end() ? RoadClass::Unknown : use->road;
}

Signpost SignFinder::find(std::size_t before, std::size_t target) const {
    Signpost ret;
    const std::vector<RouteSegment> &segments = m_route.segments;
    /* The sign can belong to a later piece of the same slip road, if there is no other way between them */
    for (std::size_t i = target; i < segments.size(); i++) {
        const auto sign = std::ranges::lower_bound(m_route.signs, i, {}, &RouteSign::segment);
        if (sign == m_route.signs.end()) break;
        if (sign->segment == i) {
            if (ret.isEmpty()) ret.country = sign->sign.country;
            if (i == target) ret.exit = sign->sign.exit;
            if (ret.roads.isEmpty()) ret.roads = sign->sign.roads;
            if (ret.places.isEmpty()) ret.places = sign->sign.places;
        }
        if (segments[i].item.type != type_ramp || !ret.places.isEmpty()) break;
        if (std::ranges::any_of(segments[i].branches, &RouteBranch::isDrivable)) break;
    }
    if (ret.isEmpty()) return {};

    std::size_t road = before;
    if (segments[road].item.type == type_ramp) {
        road = target;
        while (road + 1 < segments.size() && segments[road].item.type == type_ramp) road++;
    }
    ret.road = road_class(segments[road].item.type);
    for (RoadNumber &number : ret.roads) number.road = classAfter(number.text, target);
    keepBest<RoadNumber>(
        ret.roads, maxRoads, [](const RoadNumber &number) { return number.road != RoadClass::Unknown; });
    keepBest<QString>(ret.places, maxPlaces, [&](const QString &place) { return m_places.value(place) > target; });
    return ret;
}
