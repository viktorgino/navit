#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "core/route.h"
#include "navit_core_export.h"

struct RememberedRoute;
struct RouteState;
struct TrackingUpdate;

/** @return A copy that doesn't keep the maps open, for a route that is only remembered. Their files can be deleted then
 * after other ones are used. */
NAVIT_CORE_EXPORT std::shared_ptr<const RouteResult> without_maps(const RouteResult &route);

/**
 * @brief The trip that the driver has started, while he looks at the route to another destination
 *
 * The Router only knows the other destination then. The vehicle doesn't stop for that, so this follows it on the last
 * route of the trip: a stop that it passes is done, the driver mustn't be led back to it. That also works on other
 * maps, and the ones of the route don't stay open for it.
 */
class NAVIT_CORE_EXPORT PausedTrip {
   public:
    /**
     * @param destinations The ones that are left, the next one first
     * @param last The route of the router and the progress on it. It is only used if it leads to these destinations.
     * @param reached_distance In meters, see Router::destinationDistance()
     * @param chosen The route that the driver had chosen, if the router is still looking for that way
     * @param remembered See Router::remember()
     */
    PausedTrip(
        std::vector<RouteWaypoint> destinations, const RouteState &last, double reached_distance,
        std::shared_ptr<const RouteResult> chosen = nullptr, std::shared_ptr<RememberedRoute> remembered = nullptr);

    /** @brief Use the next position of the vehicle
     * @return Whether it has reached a stop or the destination, #destinations has only the ones after it then */
    bool update(const TrackingUpdate &position);

    /** Empty if the last one was reached, the trip is over then */
    const std::vector<RouteWaypoint> &destinations() const { return m_destinations; }
    /** What the driver has chosen instead of the usual route, otherwise `nullptr` */
    const std::shared_ptr<const RouteResult> &chosenRoute() const { return m_chosen; }
    /** For Router::setDestinations() with the #destinations. It doesn't keep old maps open either. */
    const std::shared_ptr<RememberedRoute> &rememberedRoute() const { return m_remembered; }

   private:
    std::vector<RouteWaypoint> m_destinations;
    std::shared_ptr<const RouteLocator> m_route; /**< `nullptr` if none is known */
    std::set<MapId> m_maps;                      /**< The ones that the streets of #m_route are from */
    RouteProgress m_progress;
    int m_leg = 0; /**< The one to the next destination, see RouteSegment::legIndex */
    double m_reached_distance;
    std::shared_ptr<const RouteResult> m_chosen;
    std::shared_ptr<RememberedRoute> m_remembered;

    bool isNextReached(const TrackingUpdate &position);
};

/**
 * @brief Find the route that goes the way that the driver had chosen before
 *
 * The router calculates all routes again after other destinations, and the vehicle has moved since then. So the numbers
 * and the starts are other ones, but it is the one on the same streets. If there are other maps now, these are the ones
 * at the same places.
 *
 * @param routes See Router::routes()
 * @param current The number of the route that is used now
 * @return Its RouteResult::number. Nothing if the current one is as good, or if none is on these streets.
 */
NAVIT_CORE_EXPORT std::optional<uint64_t> find_same_way(
    std::span<const std::shared_ptr<const RouteResult>> routes, uint64_t current, const RouteResult &chosen);
