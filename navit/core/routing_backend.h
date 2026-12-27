#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <QDateTime>
#include <QString>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/item_type.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "core/route_options.h"
#include "core/vehicle_profile.h"

/**
 * @brief Optional traffic distortion applied to a specific road item
 */
struct RouteTrafficPenalty {
    ItemRef item;
    int delay = 0;       /**< Extra travel delay in tenths of a second */
    int maxspeed = 0;    /**< Capped speed in km/h (0 = no speed cap) */
    bool closed = false; /**< True if the segment is impassable */
    int direction = 0;   /**< +1 = forward only, -1 = reverse only, 0 = both directions */

    bool operator==(const RouteTrafficPenalty &) const = default;
};

/**
 * @brief Everything that a route depends on, except for the maps
 */
struct RouteRequest {
    projection pro = projection_mg; /**< Of the start and of the route */
    RoutePosition start = {};
    std::vector<RouteWaypoint> waypoints = {};
    VehicleProfile profile = {};
    RouteOptions options = {};
    std::vector<RouteTrafficPenalty> penalties = {};
    /** When the vehicle is at the start, for streets that are closed at certain hours. Can be wrong: a board without a
     * battery begins in 1970. */
    QDateTime departure = {};

    /** The start and the waypoints */
    std::vector<Point2i> points() const {
        std::vector<Point2i> ret{start.point};
        for (const RouteWaypoint &waypoint : waypoints)
            ret.push_back(waypoint.pro == pro ? waypoint.point : convert_projection(waypoint.point, waypoint.pro, pro));
        return ret;
    }
};

/**
 * @brief A way to calculate routes on some data
 *
 * Our own one is GraphRouting, which reads the streets of the maps. Another one can have its own data for a region. The
 * Router chooses one for each calculation, and does everything that is the same for all of them: it follows the route,
 * finds the maneuvers and decides when a new route is needed.
 *
 * The router calls covers() and hasProfile() on its own thread, also while another thread is in calculate(). It only
 * calculates one route at a time, with calculate() or MoreRoutes::next(): the next calculation waits until the last one
 * has ended because it was canceled. But the search along the route calculates the detours at the same time, see
 * calculate_detour(). So several threads can be in calculate().
 *
 * A backend exists as long as somebody calculates with it or has its MoreRoutes, also if the router has got other maps
 * in the meantime. So it has to keep the maps open that it reads. The last one who has it destroys it, on any thread.
 */
class RoutingBackend {
   public:
    /**
     * @brief What a backend has made for one route, and can use again for a better one to the same places
     *
     * It never changes. The router keeps the one of the last calculation as long as the maps, the profile and the
     * destinations are the same. It can exist longer than the backend, so it must not use it.
     */
    class Kept {
       public:
        virtual ~Kept() = default;
        /** @brief Whether it can still be used after the driver has changed the options from `last` to `next` */
        virtual bool fits(const RouteOptions &last, const RouteOptions &next) const = 0;
    };

    /** @brief Finds other routes that the driver may prefer. Is used by any thread, but only by one at a time. */
    class MoreRoutes {
       public:
        virtual ~MoreRoutes() = default;
        /**
         * @return The next one, as complete as Answer::route. Nothing if there isn't any or if it was canceled. If the
         * first one was calculated for Task::chosen, the one without that has to have RouteResult::isUsual.
         */
        virtual std::optional<RouteResult> next(const std::atomic<bool> *canceled) = 0;
    };

    struct Task {
        RouteRequest request;
        std::shared_ptr<const Kept> kept; /**< `nullptr` to start from nothing. Can be the one of another backend. */
        /** The driver has chosen this route instead of the usual one. The new one should stay on it, unless
         * another one is so much better in percent. A backend that can't do this finds the best route. If he has chosen
         * one with a RouteResult::activeClosure(), the new one can use these streets, otherwise no route does it that
         * is found first. */
        std::shared_ptr<const RouteResult> chosen;
        int stay = 0; /**< Only for `chosen` */
        /** Without `chosen`: the route that was used until now for the same places and options. The new one should be
         * the rest of it, or come back to it, unless another one is clearly better. Otherwise it would change back and
         * forth while the vehicle drives. A backend whose routes don't do that needn't look at it.
         * It can also have other stops, then only the ways to and from the ones that are new should differ. */
        std::shared_ptr<const RouteResult> last;
        bool wantsMore = false; /**< See Answer::more */
    };

    struct Answer {
        /**
         * What is told to the driver is part of it: the names, the junctions and the roundabouts. The router adds the
         * number and the maneuvers.
         *
         * RouteResult::maps are the ones that the streets of the segments belong to. The route is outdated when one of
         * them is replaced.
         *
         * If there is no route the status is `NotFound`, and RouteResult::error can tell why. It has no segments then,
         * but still what is known from the request.
         */
        RouteResult route;
        std::shared_ptr<const Kept> kept; /**< For the next calculation, can be `nullptr` */
        /** `nullptr` if they aren't wanted, or if the backend doesn't have this. They are only looked for when the
         * driver can already use the route. */
        std::shared_ptr<MoreRoutes> more;
    };

    virtual ~RoutingBackend() = default;

    /**
     * @brief Whether the data has all of these places, so that a route between them can be expected. Has to be quick.
     *
     * The router asks again for each calculation. The user can switch off the map that the data belongs to, and the
     * router isn't told that. So this has to be `false` as long as the map isn't active.
     */
    virtual bool covers(std::span<const GeoCoord> places) const = 0;
    /** @brief Whether the data is for this kind of vehicle. Has to be quick. */
    virtual bool hasProfile(const VehicleProfile &profile) const = 0;

    /**
     * @brief Whether a street belongs to the data
     *
     * The data has more than what it covers, for example the rest of the streets that lead out of its region. A vehicle
     * there still gets a route to a place inside of it if nobody else has one.
     */
    virtual bool hasStreet(const ItemRef &) const { return false; }

    /**
     * @brief Calculate a route, on any thread. Throws no exceptions.
     *
     * @param canceled The answer isn't needed any more when this is set, so it doesn't matter what it is. `nullptr` if
     * that can't happen.
     */
    virtual Answer calculate(const Task &task, const std::atomic<bool> *canceled) = 0;
};
