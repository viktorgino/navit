#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "core/coordinates.h"
#include "core/geo_coord.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "navit_core_export.h"

/**
 * @brief The surroundings of the part of a route that is still ahead
 *
 * It tells for thousands of places in some milliseconds how far ahead they are and roughly how long the detour to them
 * takes, only with the streets of the route itself. It needs no map, never changes and can be used by any thread.
 *
 * The rough detour knows where the driver can leave the route and where he can come back to it: at any place of a
 * normal street, but on a motorway only where a road leads away or joins it. So the service area on the other side of a
 * motorway isn't at the way, but only the exact detour knows how far it is to the next junctions. From where the
 * driver leaves the route it is a straight line at a usual speed. If the route is closest to the place on a normal
 * street, he leaves it there: in a town the straight line from the first crossing would be faster than the route.
 */
class NAVIT_CORE_EXPORT RouteCorridor {
   public:
    /** How far away from the route a place can be, in meters */
    static constexpr double kWidth = 5000;
    /** The same in a town, where there are many others that are closer */
    static constexpr double kWidthInTown = 2000;

    /** @param progress Where the vehicle is. What is behind it doesn't belong to the corridor. */
    RouteCorridor(std::shared_ptr<const RouteResult> route, const RouteProgress &progress);

    const std::shared_ptr<const RouteResult> &route() const { return m_route; }
    bool isEmpty() const { return m_pieces.empty(); }
    /** Of the vehicle, from the start of the route in meters */
    double begin() const { return m_begin; }
    /** Of the last destination, from the start of the route in meters */
    double end() const { return m_route->totalDistance; }

    /** @brief Small areas that have all places of the corridor together, and some others. In the order of the way. */
    std::vector<CoordRect> areas() const;

    /** @brief A place beside the route. All distances are from the start of the route in meters. */
    struct Spot {
        double beside = 0;   /**< How far away from the route it is, in a straight line */
        double nearest = 0;  /**< Where the route is closest to it */
        double leave = 0;    /**< Where the driver leaves the route */
        double comeBack = 0; /**< Where he is on it again. Can be before #leave. */
        double place = 0;    /**< The way until the place itself, with a straight line from where he leaves the route */
        double detour = 0;   /**< How much longer the trip takes in seconds, without the time at the place */
        double arrival = 0;  /**< When he is there, in seconds after the vehicle was at begin() */
        /** Between which destinations it is: the number of the ones before it, see RouteSegment::legIndex */
        int leg = 0;
        /** The vehicle has passed it, or it begins in the other direction. It would have to turn around, and the way
         * until the place is only the straight line back to it. */
        bool isBehind = false;
    };
    /** @return Nothing if the place isn't in the corridor */
    std::optional<Spot> find(Point2i place) const;

    /** @brief A place on the route */
    struct Point {
        double distance = 0;     /**< From the start of the route in meters */
        double time = 0;         /**< The same in seconds */
        std::size_t segment = 0; /**< Index into RouteResult::segments */
        /** With the street and its direction */
        RoutePosition position;
    };
    /**
     * @brief Get a place on the route where it is sure which street is meant
     *
     * It is inside of a street and not at a crossing, so it can be up to half a street away from the distance.
     *
     * @param distance From the start of the route. It is limited to what is ahead of the vehicle in this leg, and at
     * the ends of the leg the vehicle or the destination itself is returned.
     */
    Point pointAt(double distance, int leg) const;
    /** @return Where a leg begins or the vehicle is, and where it ends. In meters from the start of the route. */
    std::pair<double, double> leg(int number) const;

   private:
    /** @brief A street of the route */
    struct Piece {
        std::size_t segment = 0;
        std::size_t first = 0; /**< In #m_points */
        std::size_t count = 0;
        double distance = 0, length = 0; /**< In meters */
        double time = 0, duration = 0;   /**< In seconds */
        int leg = 0;
        bool isMotorway = false; /**< It can only be left where a road leads away */
        bool isTown = false;
        bool isOneway = false;
        bool canLeave = false; /**< At its end */
        bool canJoin = false;  /**< At its end */
        /** The slip roads of a motorway lead away on this side: -1 for the left one, 1 for the right one, or 0 */
        int exitSide = 0;
    };
    /** @brief Some streets one after the other, to look only at the ones nearby */
    struct Part {
        std::size_t first = 0, end = 0; /**< In #m_pieces */
        CoordRect area;
    };

    std::shared_ptr<const RouteResult> m_route;
    double m_begin = 0;
    Point2i m_ahead; /**< Where the vehicle is in some minutes, only for the direction */
    std::vector<Point2i> m_points;
    std::vector<Piece> m_pieces;
    std::vector<Part> m_parts;

    bool isBehind(Point2i place, double nearest, double beside) const;
};
