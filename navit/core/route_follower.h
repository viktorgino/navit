#pragma once

#include <memory>
#include <optional>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/route.h"
#include "navit_core_export.h"

/**
 * @brief Where the vehicle is, in the projection of the route
 */
struct RoutePosition {
    Point2i point{};
    /** Nothing if the street isn't known, or if the vehicle isn't on one */
    std::optional<ItemRef> street = std::nullopt;
    int streetDirection = 0; /**< 1 = forward, -1 = reverse, 0 = unknown */
    /** Where the vehicle drives to in degrees, nothing if it isn't known because the vehicle stands */
    std::optional<int> heading = std::nullopt;
    double confidence = 0; /**< How sure the street is, see TrackingUpdate::confidence */
    std::optional<double> routeProbability = std::nullopt; /**< See TrackingUpdate::routeProbability */
    /** The street isn't known because there are other maps now, or because the route is still on the last ones. The
     * vehicle is on one anyway, and only the heading tells its direction there. */
    bool lostStreet = false;
    bool certain = false; /**< The user has set it, so there is nothing to wait for */
    /** There is no position. The vehicle probably is here, if it has gone on along the route, see TunnelDrive. */
    bool estimated = false;

    bool operator==(const RoutePosition &) const = default;
};

/**
 * @brief Decides whether the vehicle follows a route, and how far it has got
 *
 * A position from GPS can be wrong, so a single one beside the route doesn't mean that the vehicle has left it. It has
 *  - after #max_misses positions in a row, if it is more than #max_distance away then,
 *  - but only after #max_parallel_misses if it drives into the same direction and is less than #max_parallel_distance
 *    away. A wrong position is like that, and in a street beside the route some seconds don't matter.
 *  - at once if it is certainly on a road that leads away: the confidence of its street is at least #min_confidence, it
 *    is #min_leaving_distance away and drives into another direction than the route (#max_angle),
 *  - at once if it is somewhere else (#jump_distance).
 *
 * These rules are for who only knows the last position. If RoutePosition::routeProbability is known, all of the last
 * ones together tell it: the vehicle has left the route after it was at most #max_route_probability for
 * #min_leaving_way. As long as the vehicle is closer than #min_leaving_distance to the route, it has to be
 * #min_parallel_way. Turning around is certain after #min_opposite_way.
 *
 * The first positions of a new route can be beside it, for example on a car park or if the vehicle has to turn around.
 * The distance is counted from there then, otherwise the same route would be calculated again and again.
 *
 * While there is no route on new maps, the old one is followed. The streets can't be compared then, so only the place
 * and the direction of the vehicle are used.
 *
 * An estimated position moves the progress like any other one. The first real one after it is searched from the last
 * real one on, so the vehicle can also be behind the estimate then, or far ahead of it, without having left the route.
 *
 * It only knows positions but no time, and what it does with one doesn't depend on the length of the route.
 */
class NAVIT_CORE_EXPORT RouteFollower {
   public:
    static constexpr int max_misses = 3;
    static constexpr double max_distance = 30; /**< In meters */
    static constexpr int max_parallel_misses = 8;
    static constexpr double max_parallel_distance = 60;   /**< In meters */
    static constexpr double min_confidence = 0.8;         /**< See TrackingUpdate::confidence */
    static constexpr double min_leaving_distance = 20;    /**< In meters, less can also be noise at a crossing */
    static constexpr int max_angle = 20;                  /**< In degrees */
    static constexpr double max_route_probability = 0.05; /**< See TrackingUpdate::routeProbability */
    static constexpr double min_leaving_way = 10;         /**< In meters */
    static constexpr double min_opposite_way = 5;         /**< In meters */
    static constexpr double min_parallel_way = 30;        /**< In meters */
    static constexpr double jump_distance = 500;          /**< In meters */

    enum class State {
        OnRoute,
        Beside, /**< It may have left the route, but that isn't sure yet */
        Left,   /**< A new route is needed */
    };

    /** @param start Where the calculation of the route has started */
    RouteFollower(std::shared_ptr<const RouteLocator> locator, RoutePosition start);

    /** @brief Use the next position. It can be on the route again after it was left. */
    State update(RoutePosition position);

    /**
     * How far the vehicle has got. If it is beside the route this is the place next to it, as long as it drives into
     * the same direction. Otherwise it is the last place on the route.
     */
    const RouteProgress &progress() const { return m_progress; }

    /** Whether the vehicle was on the route, also if it has left it since then */
    bool hasJoined() const { return m_joined; }

    /** Go on at the same place of a route that has the same segments, see skip_waypoint() */
    void replaceRoute(std::shared_ptr<const RouteLocator> locator);

   private:
    std::shared_ptr<const RouteLocator> m_locator;
    RouteProgress m_progress;
    double m_start_distance = 0;          /**< How far away the start is from the route, until the vehicle is on it */
    bool m_joined = false;                /**< Was on the route */
    int m_misses = 0;                     /**< Number of positions in a row that weren't on the route */
    std::optional<RouteProgress> m_known; /**< The last one with a real position, while they are estimated */
    std::optional<Point2i> m_leaving;     /**< Since here it has probably left the route */
    int m_later = 0; /**< How many of the last ones were on a part of the route that comes much later */

    std::optional<State> updateAfterEstimate(const RoutePosition &position);
    void forgetUnknownStreet(RoutePosition &position) const;
    double distanceTo(const RouteProgress &progress, Point2i point) const;
    double distanceToWaypoint() const;
    std::optional<RouteProgress> find(const RoutePosition &position, double ahead) const;
    bool isJustBehind(const RoutePosition &position) const;
    static bool isOpposite(const RoutePosition &position, std::optional<int> heading);
    std::optional<int> headingAt(const RouteProgress &progress) const;
};
