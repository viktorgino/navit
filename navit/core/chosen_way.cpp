#include "core/chosen_way.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <utility>

#include "core/geometry.h"
#include "core/route_corridor.h"
#include "core/route_plan.h"
#include "core/stop_detour.h"

namespace {

/** So much of the streets has to be left if stops were only added, and otherwise, in percent */
constexpr int kMinKept = 80, kMinKeptWithoutStop = 50;
/** How far before and after a stop the way may only be there because of it, in meters. In a short route or leg it is a
 * part of that. */
constexpr double kAroundStop = 5000, kMaxPart = 0.15;

/** @brief The place on a street that is closest to another one */
struct Closest {
    double distance = std::numeric_limits<double>::infinity(); /**< In units of the map */
    double part = 0;                                           /**< Of the length of the street until there */
};
Closest closest_on(const RouteSegment &segment, Point2i place) {
    Closest ret;
    double all = 0, before = 0;
    for (std::size_t i = 1; i < segment.coords.size(); i++) {
        const double x = segment.coords[i - 1].x, y = segment.coords[i - 1].y;
        const double dx = segment.coords[i].x - x, dy = segment.coords[i].y - y, length = dx * dx + dy * dy;
        const double px = place.x - x, py = place.y - y;
        const double part = length > 0 ? std::clamp((px * dx + py * dy) / length, 0., 1.) : 0;
        const double distance = std::hypot(px - part * dx, py - part * dy);
        if (distance < ret.distance) {
            ret.distance = distance;
            before = all + part * std::sqrt(length);
        }
        all += std::sqrt(length);
    }
    if (all > 0) ret.part = before / all;
    return ret;
}

bool has(const std::vector<RouteWaypoint> &stops, const RouteWaypoint &stop) {
    return std::ranges::find(stops, stop) != stops.end();
}

double end_of(const RouteSegment &segment) { return static_cast<double>(segment.distanceTo) + segment.length; }

/** The streets of both, only for RoutingBackend::Task::chosen */
std::shared_ptr<const RouteResult> join(const RouteResult &chosen, const RouteResult &detour) {
    auto ret = std::make_shared<RouteResult>(chosen);
    ret->segments.insert(ret->segments.end(), detour.segments.begin(), detour.segments.end());
    return ret;
}

}  // namespace

ChosenWay::ChosenWay(
    std::shared_ptr<const RouteResult> route, const RouteProgress &progress, const std::vector<RouteWaypoint> &next)
    : m_route(std::move(route)), m_progress(progress) {
    const std::vector<RouteSegment> &segments = m_route->segments;
    const std::vector<RouteWaypoint> &last = m_route->waypoints;
    if (progress.segment >= segments.size()) return;
    std::vector<Part> leftOut;
    std::vector<std::size_t> added;
    for (std::size_t i = 0; i < next.size(); i++) {
        if (has(last, next[i])) continue;
        added.push_back(i);
        leftOut.push_back(around(convert_projection(next[i].point, next[i].pro, m_route->pro)));
    }

    std::vector<double> ends(last.size(), 0);
    for (const RouteSegment &segment : segments) {
        const auto leg = static_cast<std::size_t>(segment.legIndex);
        if (leg < ends.size()) ends[leg] = end_of(segment);
    }
    std::vector<RouteWaypoint> left;
    for (auto i = static_cast<std::size_t>(segments[progress.segment].legIndex); i < last.size(); i++) {
        if (has(next, last[i])) {
            left.push_back(last[i]);
            continue;
        }
        m_hasOnlyNewStops = false;
        const double begin = i > 0 ? ends[i - 1] : 0, end = i + 1 < last.size() ? ends[i + 1] : ends[i];
        leftOut.push_back(
            {ends[i] - std::min(kAroundStop, (ends[i] - begin) / 2),
             ends[i] + std::min(kAroundStop, std::max(end - ends[i], 0.) / 2)});
    }
    /* in another order nearly all of the way can be another one */
    std::vector<RouteWaypoint> same;
    std::ranges::copy_if(next, std::back_inserter(same), [&](const RouteWaypoint &stop) { return has(last, stop); });
    m_hasOnlyNewStops = m_hasOnlyNewStops && same == left;
    if (m_hasOnlyNewStops && added.size() == 1) m_newStop = added.front();

    for (std::size_t i = progress.segment; i < segments.size(); i++) {
        double length = segments[i].length;
        for (const Part &part : leftOut) {
            const double begin = segments[i].distanceTo;
            length -= std::max(std::min(end_of(segments[i]), part.end) - std::max(begin, part.begin), 0.);
        }
        if (length > 0) m_streets.push_back({i, length});
    }
}

ChosenWay::Part ChosenWay::around(Point2i stop) const {
    Closest nearest;
    double place = 0;
    for (std::size_t i = m_progress.segment; i < m_route->segments.size(); i++) {
        const RouteSegment &segment = m_route->segments[i];
        const Closest closest = closest_on(segment, stop);
        if (closest.distance >= nearest.distance) continue;
        nearest = closest;
        place = segment.distanceTo + closest.part * segment.length;
    }
    if (!std::isfinite(nearest.distance)) return {0, 0};
    const double scale = m_route->pro == projection_mg ? mercator_scale(stop.y) : 1;
    const double space = std::min(kAroundStop, m_progress.remainingDistance * kMaxPart) + nearest.distance / scale;
    return {place - space, place + space};
}

bool ChosenWay::isKeptBy(const RouteResult &part, std::size_t first, std::size_t end) const {
    const auto bit = [](const RouteSegment &segment) { return segment.direction < 0 ? 2 : 1; };
    std::unordered_map<ItemRef, int, ItemRefHash> streets;
    for (const RouteSegment &segment : part.segments) streets[segment.item] |= bit(segment);
    double all = 0, kept = 0;
    for (const auto &[i, length] : m_streets) {
        const RouteSegment &segment = m_route->segments[i];
        all += length;
        const auto found = streets.find(segment.item);
        const bool isIn = found != streets.end() && (found->second & bit(segment));
        if (i < first || i >= end || isIn) kept += length;
    }
    return kept * 100 >= all * (m_hasOnlyNewStops ? kMinKept : kMinKeptWithoutStop);
}

WayAnswer calculate_on_way(
    const std::shared_ptr<RoutingBackend> &backend, RoutingBackend::Task task, const ChosenWay *way,
    const std::atomic<bool> *canceled) {
    const auto isCanceled = [&] { return canceled && canceled->load(std::memory_order_relaxed); };
    if (!way || !task.chosen) return {.answer = backend->calculate(task, canceled)};
    const std::shared_ptr<const RouteResult> chosen = task.chosen;
    const int stay = task.stay;
    const auto calculate = [&](std::shared_ptr<const RouteResult> on, int percent) {
        task.chosen = std::move(on);
        task.stay = percent;
        RoutingBackend::Answer ret = backend->calculate(task, canceled);
        /* a graph of our own takes longer than everything else */
        if (ret.kept) task.kept = ret.kept;
        return ret;
    };
    const auto isGood = [&](const RoutingBackend::Answer &answer) {
        return isCanceled() || (answer.route.status == RouteStatus::Done && way->isKeptBy(answer.route));
    };

    if (way->newStop() && way->route()->pro == task.request.pro) {
        RoutePlan plan{
            .route = way->route(),
            .progress = way->progress(),
            .request = task.request,
            .backend = backend,
            .chosen = chosen,
            .last = nullptr,
            .stay = stay};
        const std::size_t index = *way->newStop();
        const Point2i place = task.request.points()[index + 1];
        plan.request.waypoints.erase(plan.request.waypoints.begin() + static_cast<std::ptrdiff_t>(index));
        const RouteCorridor corridor(plan.route, plan.progress);
        const auto spot = corridor.find(place);
        /* the driver can also want to go there at another time */
        if (spot && spot->leg == static_cast<int>(index)) {
            const std::optional<DetourRoute> detour = find_detour(plan, corridor, place, *spot, canceled);
            if (isCanceled()) return {};
            if (detour && detour->detour.isReachable) {
                RoutingBackend::Answer ret = calculate(join(*chosen, detour->route), kStayStrictly);
                if (isGood(ret)) return {.answer = std::move(ret)};
            }
        }
    }

    RoutingBackend::Answer ret = calculate(chosen, stay);
    /* another try wouldn't find one either */
    if (ret.route.status != RouteStatus::Done || isGood(ret)) return {.answer = std::move(ret)};
    if (way->hasOnlyNewStops()) {
        ret = calculate(chosen, kStayStrictly);
        if (isGood(ret)) return {.answer = std::move(ret)};
    }
    return {.answer = calculate(nullptr, 0), .hasLeft = true};
}
