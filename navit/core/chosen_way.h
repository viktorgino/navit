#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "core/coordinates.h"
#include "core/route.h"
#include "core/routing_backend.h"
#include "navit_core_export.h"

/**
 * @brief The streets that a new route should still use if the driver has chosen his way and then changes the stops
 *
 * The streets around a stop that is new or that was removed aren't part of it, the way to it is no choice of the
 * driver. It never changes.
 */
class NAVIT_CORE_EXPORT ChosenWay {
   public:
    /**
     * @param route The one that the driver uses until now
     * @param progress Where he is on it
     * @param next The new destinations
     */
    ChosenWay(
        std::shared_ptr<const RouteResult> route, const RouteProgress &progress,
        const std::vector<RouteWaypoint> &next);

    /** @brief Whether a new route is still the same way, except for the stops */
    bool isKeptBy(const RouteResult &route) const { return isKeptBy(route, 0, m_route->segments.size()); }
    /** @brief The same for a route that only replaces a part of the last one
     * @param first Index into its RouteResult::segments
     * @param end Behind the last one */
    bool isKeptBy(const RouteResult &part, std::size_t first, std::size_t end) const;

    const std::shared_ptr<const RouteResult> &route() const { return m_route; }
    const RouteProgress &progress() const { return m_progress; }
    /** Stops were only added. The way to them is the only reason to leave the chosen one then. */
    bool hasOnlyNewStops() const { return m_hasOnlyNewStops; }
    /** The index of the new stop among the destinations, if this is the only thing that has changed */
    std::optional<std::size_t> newStop() const { return m_newStop; }

   private:
    /** Between two distances in meters from the start of the route */
    struct Part {
        double begin, end;
    };
    std::shared_ptr<const RouteResult> m_route;
    RouteProgress m_progress;
    struct Street {
        std::size_t segment; /**< Index into RouteResult::segments */
        double length;       /**< Without the part of it that is near a stop, in meters */
    };
    std::vector<Street> m_streets;
    bool m_hasOnlyNewStops = true;
    std::optional<std::size_t> m_newStop;

    Part around(Point2i stop) const;
};

/** How much more expensive the streets are in percent that aren't on the way, if nothing but it is wanted. For
 * RoutingBackend::Task::stay. A route that was found as another one can have parts that cost some times as much as the
 * streets beside them, so with less than this it changes in places that have nothing to do with the new stop. */
inline constexpr int kStayStrictly = 300;

/** @brief A route that was calculated with a ChosenWay */
struct WayAnswer {
    RoutingBackend::Answer answer;
    /** The route is the usual one, because the chosen way doesn't fit to the stops */
    bool hasLeft = false;
};

/**
 * @brief Calculate a route that stays on the way that the driver has chosen, or tell that it doesn't
 *
 * A new stop near the route only changes the way around it, like calculate_detour() has told it before. For everything
 * else RoutingBackend::Task::stay decides. If too little of the way is left then, there is no reason to use a part of
 * it: it is the usual route.
 *
 * @param way `nullptr` if it doesn't matter how much of the chosen route is left
 */
NAVIT_CORE_EXPORT WayAnswer calculate_on_way(
    const std::shared_ptr<RoutingBackend> &backend, RoutingBackend::Task task, const ChosenWay *way,
    const std::atomic<bool> *canceled);
