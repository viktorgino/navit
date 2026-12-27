#include "core/stop_detour.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "core/geometry.h"

namespace {

/** How far before and behind the place the calculation begins and ends, in meters. The next one is only used if the
 * one before wasn't enough. */
constexpr double kMargins[] = {5'000, 20'000, 80'000};
/** For a longer detour there may be a better way that leaves the route far away from the place, in seconds */
constexpr int kLongDetour = 120;
/** The vehicle has to get as close as this to the place, in meters. Otherwise there is something between them. */
constexpr double kMaxFromPlace = 1000;

/** Whether two routes use the same street in the same direction */
bool is_same(const RouteSegment &a, const RouteSegment &b) { return a.item == b.item && a.direction == b.direction; }

}  // namespace

std::optional<StopDetour> calculate_detour(
    const RoutePlan &plan, const RouteCorridor &corridor, Point2i place, const RouteCorridor::Spot &spot,
    const std::atomic<bool> *canceled) {
    const std::vector<RouteSegment> &streets = plan.route->segments;
    const auto [legBegin, legEnd] = corridor.leg(spot.leg);
    const auto [first, last] = std::minmax({spot.nearest, spot.leave, spot.comeBack});
    StopDetour ret;
    for (const double margin : kMargins) {
        const RouteCorridor::Point from = corridor.pointAt(first - margin, spot.leg);
        const RouteCorridor::Point to = corridor.pointAt(last + margin, spot.leg);
        const bool isWholeLeg = from.distance <= legBegin && to.distance >= legEnd;

        RoutingBackend::Task task{.request = plan.request};
        /* the vehicle itself may not be on the street yet */
        if (from.distance > corridor.begin()) task.request.start = from.position;
        const enum projection pro = plan.route->pro;
        task.request.waypoints = {{place, pro, {}}, {to.position.point, pro, {}}};
        const double now = corridor.pointAt(0, streets[plan.progress.segment].legIndex).time;
        task.request.departure = plan.request.departure.addMSecs(std::llround((from.time - now) * 1000));
        const RouteResult found = plan.backend->calculate(task, canceled).route;
        if (canceled && *canceled) return std::nullopt;
        if (found.status != RouteStatus::Done || found.segments.empty()) {
            if (isWholeLeg) break;
            continue;
        }

        int there = 0;
        const RouteSegment *lastBefore = nullptr;
        for (const RouteSegment &segment : found.segments) {
            if (segment.legIndex > 0) break;
            there += segment.duration;
            lastBefore = &segment;
        }
        if (lastBefore && !lastBefore->coords.empty() &&
            map_distance(pro, lastBefore->coords.back(), place) > kMaxFromPlace)
            break;
        const StopDetour last = std::exchange(
            ret, {.isReachable = true,
                  .seconds = std::max(static_cast<int>(std::lround(found.totalTime / 10. - (to.time - from.time))), 0),
                  .meters = static_cast<int>(std::lround(found.totalDistance - (to.distance - from.distance))),
                  .arrival = static_cast<int>(std::lround(from.time - now + there / 10.))});
        if (last.isReachable && last.seconds <= ret.seconds) return last;

        /* Whether the way to the place and back really uses the route for a while. If not, a better one may leave it
         * earlier or come back later. */
        const auto isNext = [&](std::size_t mine, std::size_t onRoute) {
            return mine < found.segments.size() && onRoute < streets.size() &&
                   is_same(found.segments[mine], streets[onRoute]);
        };
        const std::size_t count = found.segments.size();
        const bool beginsWithRoute = from.distance <= legBegin || isNext(1, from.segment + 1);
        const bool endsWithRoute =
            to.distance >= legEnd || (count >= 2 && to.segment > 0 && isNext(count - 2, to.segment - 1));
        if (isWholeLeg || (beginsWithRoute && endsWithRoute && ret.seconds <= kLongDetour)) break;
    }
    return ret;
}
