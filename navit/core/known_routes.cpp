#include "core/known_routes.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace {

bool is_last_of_leg(const std::vector<RouteWay::Part> &parts, std::size_t i) {
    return i + 1 == parts.size() || parts[i + 1].leg != parts[i].leg;
}

}  // namespace

KnownRoutes::KnownRoutes(RoadKinds avoid, const RouteWay &first) : m_avoid(avoid) { add(first); }

void KnownRoutes::add(const RouteWay &way) {
    Known ret{.length = way.length, .time = way.time, .cost = way.cost, .roads = way.roads};
    int64_t cost = 0;
    for (std::size_t i = 0; i < way.parts.size(); ++i) {
        const RouteWay::Part &part = way.parts[i];
        ret.streets.insert(part.street);
        cost += part.cost;
        if (is_last_of_leg(way.parts, i)) {
            /* a leg that is shorter than a meter can be missing */
            ret.legs.resize(static_cast<std::size_t>(part.leg) + 1);
            ret.legs.back() = std::exchange(cost, 0);
        }
        else
            ret.places.emplace(Place{part.leg, part.end}, cost);
    }
    m_routes.push_back(std::move(ret));
}

/** Whether a route leaves another one for a part that is much worse than what it replaces, or for a loop */
bool KnownRoutes::hasDetour(const RouteWay &way, const Known &other) const {
    /* a short one doesn't matter on a long way */
    const int64_t allowed = leaving();
    /* where both routes have been last, as the cost from the start of the leg */
    int64_t cost = 0, last = 0, lastOther = 0;
    if (way.parts.empty() || static_cast<std::size_t>(way.parts.back().leg) >= other.legs.size()) return true;
    for (std::size_t i = 0; i < way.parts.size(); ++i) {
        const RouteWay::Part &part = way.parts[i];
        cost += part.cost;
        std::optional<int64_t> otherCost;
        const bool isLast = is_last_of_leg(way.parts, i);
        if (isLast)
            otherCost = other.legs[static_cast<std::size_t>(part.leg)];
        else if (const auto it = other.places.find({part.leg, part.end}); it != other.places.end())
            otherCost = it->second;
        if (!otherCost) continue;
        const int64_t own = cost - last, replaced = std::max<int64_t>(*otherCost - lastOther, 0);
        if (own * 100 > replaced * (100 + max_detour) && own - replaced > allowed) return true;
        last = isLast ? 0 : cost;
        lastOther = isLast ? 0 : *otherCost;
        if (isLast) cost = 0;
    }
    return false;
}

bool KnownRoutes::isUseful(const RouteWay &way) const {
    const Known &best = *std::ranges::min_element(m_routes, {}, &Known::cost);
    if (int64_t{way.time} * 100 > int64_t{best.time} * (100 + max_longer)) return false;
    if (way.cost * 100 > best.cost * (100 + max_longer)) return false;
    for (const RoadKind kind : all_road_kinds) {
        if (m_avoid.testFlag(kind) && int64_t{way.roads[kind]} * 100 > int64_t{best.roads[kind]} * (100 + max_longer))
            return false;
    }

    return std::ranges::all_of(m_routes, [&](const Known &other) {
        int64_t shared = 0;
        for (const RouteWay::Part &part : way.parts) {
            if (other.streets.contains(part.street)) shared += part.length;
        }
        return shared * 100 < int64_t{std::min(way.length, other.length)} * max_shared && !hasDetour(way, other);
    });
}
