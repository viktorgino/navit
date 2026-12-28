#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <QMetaType>
#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/lane_guidance.h"
#include "core/maneuver.h"
#include "core/map_set.h"
#include "core/route_options.h"
#include "core/signpost.h"
#include "core/street_closure.h"
#include "navit_core_export.h"

class GivenWay;

/**
 * @brief Status of route calculation (integer values align with legacy attr_route_status)
 */
enum class RouteStatus {
    NoDestination = 0,
    DestinationSet = 1,
    NotFound = 3,
    BuildingPath = 5,   /**< Is calculated again, with what the last calculation has read */
    BuildingGraph = 13, /**< Is calculated from the beginning */
    Done = 17,
};

/**
 * @brief A destination or intermediate waypoint along a route
 */
struct RouteWaypoint {
    Point2i point{};
    projection pro = projection_mg;
    QString description;
    /** The vehicle follows it to get here, instead of the best way. It ends at `point`. `nullptr` as usual. */
    std::shared_ptr<const GivenWay> way = nullptr;

    bool operator==(const RouteWaypoint &) const = default;
};

/** Get the time for a distance in tenths of a second, at least 1. `delay` is added to it. */
NAVIT_CORE_EXPORT int travel_time(int meters, int kmh, int delay);

/**
 * @brief How a street is called on its signs, each of them can be empty
 */
struct StreetNames {
    QString name;
    QString systematic;  /**< Its number, like "B 1" */
    QString destination; /**< Where it leads to in the direction of the route, several places have a ';' between them */
};

/**
 * @brief A road at a junction that the route doesn't use
 */
struct RouteBranch {
    ItemType type;
    int bearing = 0;           /**< Its direction away from the junction in degrees, 0 is north and 90 is east */
    bool isOneway = false;     /**< In any direction */
    bool isRoundabout = false; /**< Is part of one */
    bool isDrivable = true;    /**< Isn't a one-way street that leads to the junction */
};

/**
 * @brief The line of a roundabout, also the part that the route doesn't use
 */
struct RouteRoundabout {
    std::size_t firstSegment = 0; /**< The first one inside, index into RouteResult::segments */
    /** In the driving direction from the entry over the exit to the entry again. It ends earlier if the streets don't
     * lead back there. */
    PointList line;
    /** Where the vehicle could leave it, in meters from the entry along the line. In the order of the line. Is only
     * known on routing data, for the lanes. */
    std::vector<int> exits{};
};

/**
 * @brief What is on the signs for a street of the route
 */
struct RouteSign {
    std::size_t segment = 0; /**< Index into RouteResult::segments */
    Signpost sign;           /**< Everything that the map knows, see SignFinder for what the driver needs of it */
};

/**
 * @brief The lanes at the end of a street of the route
 */
struct RouteLanes {
    std::size_t segment = 0; /**< The last one before the junction, index into RouteResult::segments */
    Lanes lanes;
    bool isPassed = false; /**< The driver only goes on there, so they belong to none of the maneuvers */
    /** In meters, how long there are as many lanes before the junction. An additional lane for an exit is short, and
     * who stays where he is isn't on it. */
    int length = 0;
};

/**
 * @brief A street of the route that isn't open for everybody at certain hours
 */
struct RouteClosure {
    std::size_t segment = 0; /**< Index into RouteResult::segments */
    StreetClosure closure;
};

/**
 * @brief One street segment in a solved route
 */
struct NAVIT_CORE_EXPORT RouteSegment {
    ItemRef item;
    PointList coords; /**< Ordered polyline coordinates in result.pro */
    int length = 0;   /**< Segment length in meters */
    int duration = 0; /**< Estimated travel time in tenths of a second, the travel_time() for `length` */
    int speed = 0;    /**< Speed in km/h that is expected for the duration */
    int delay = 0;    /**< Part of the duration that doesn't depend on the length: the traffic, or a junction */
    /** Routing cost in tenths of a second, using RoadProfile::route_weight. It is much more than the duration if the
     * street is to be avoided, see RouteOptions. */
    int routeCost = 0;
    int speedLimit = -1; /**< Road maxspeed in km/h, -1 if unknown */
    int flags = 0;       /**< Street AF_* flags */
    int direction = 1;   /**< +1 = forward along street item, -1 = reverse */
    int legIndex = 0;    /**< 0-based waypoint leg this segment belongs to */
    int distanceTo = 0;  /**< From the start of the route to the start of the segment in meters */
    int durationTo = 0;  /**< From the start of the route to the start of the segment in tenths of a second */
    /** Where it ends on the RouteWaypoint::way of its leg, in meters from the start of that. -1 if it isn't on it. */
    float givenTo = -1;
    StreetNames names;
    /** The other roads where it ends and the next segment begins, none if there is no junction */
    std::vector<RouteBranch> branches;

    bool isRoundabout() const;
};

/**
 * @brief How far the vehicle has got on a route. This is all that changes with a new position.
 */
struct RouteProgress {
    uint64_t route = 0;        /**< The RouteResult::number of the route that this belongs to */
    std::size_t segment = 0;   /**< Index into RouteResult::segments. The ones before are done. */
    std::size_t point = 0;     /**< Index into RouteSegment::coords, the last one that isn't ahead, but never the end */
    Point2i position{};        /**< On the line from this point to the next one */
    int remainingDistance = 0; /**< To the last destination in meters */
    int remainingTime = 0;     /**< To the last destination in tenths of a second */
    bool turnAround = false;   /**< The vehicle points into the wrong direction, and hasn't moved on the route yet */
    /** Whether the vehicle is on the line of the route. If not, it is beside it and may be about to leave it, or it
     * hasn't reached the start yet. The position is the last one or the one next to the vehicle then. */
    bool onRoute = true;

    bool operator==(const RouteProgress &) const = default;
};

/**
 * @brief Complete output of a route computation
 *
 * It doesn't change any more when the router has published it, so that all readers share it, also from other threads.
 */
struct NAVIT_CORE_EXPORT RouteResult {
    uint64_t number = 0; /**< Different for each route of a router, 0 if it wasn't published by one */
    RouteStatus status = RouteStatus::NoDestination;
    QString error; /**< Why there is no route, for the user. Empty if there is nothing special to tell. */
    projection pro = projection_mg;
    std::vector<Map>
        maps; /**< The ones it was calculated with. They stay open, so that the segments can be read again. */
    std::vector<RouteSegment> segments;
    std::vector<RouteRoundabout> roundabouts; /**< The ones that the route enters, in the order of the way */
    int totalDistance = 0;                    /**< In meters */
    int totalTime = 0;                        /**< In tenths of a second */
    /** What the router has compared: RouteSegment::routeCost of all segments, and more for turning around */
    int64_t cost = 0;
    /** It is the one that is found if the driver hasn't chosen another one. That isn't always the one with the lowest
     * cost: on routing data a route that is clearly faster is taken instead. And the search there may miss a better
     * way, which is found later as another route. */
    bool isUsual = false;
    /** The driver had chosen another way, but it doesn't fit to his new stops. He has to know that this isn't his. */
    bool hasLeftChosenWay = false;
    bool startReverse = false; /**< True if the route starts opposite the vehicle's street direction */
    Point2i startPos{};
    std::vector<RouteWaypoint> waypoints;
    RouteOptions options;        /**< What the driver wanted when it was calculated */
    RoadKindLengths roadLengths; /**< How long the special streets on it are, also the ones that needn't be avoided */
    /** Not the ones at the start, a stop or the destination that belong to the way there. In the order of the way. */
    std::vector<RouteClosure> closures;
    std::vector<RouteSign> signs; /**< Of the streets that have some, in the order of the way */
    /** In the order of the way. Who has calculated the route only knows the arrows, and the router leaves the ones
     * where the driver has to know something. See find_route_lanes(). */
    std::vector<RouteLanes> lanes;
    /** There is a new route because the last one would have come to this street in its hours. The driver has to know
     * it, see Navigation::routeNotice(). */
    std::optional<StreetClosure> closedAhead;
    std::vector<RouteManeuver> maneuvers; /**< In the order of the way, added by the router, see find_maneuvers() */

    /** Calculate the totals and the distances and durations to the segments, after all segments were added */
    void finalize();

    /** What the driver wanted to avoid, but there is no other way that is acceptable. He should be told. */
    RoadKinds unavoidable() const { return roadLengths.kinds() & options.avoid; }

    /**
     * @brief The closure that the driver should know about, because he isn't allowed to use a street of this route
     *
     * @param segment The ones before it don't count
     * @return If there are several ones with other hours, it has none. Nothing if all streets are open.
     */
    std::optional<StreetClosure> activeClosure(std::size_t segment = 0) const;

    /** The progress of a vehicle that is at the start */
    RouteProgress start() const;

    /** The progress of a vehicle that is where this route turns off from another one. At the start if it does so there.
     */
    RouteProgress forkFrom(const RouteResult &other) const;

    /**
     * @brief Get the line from the vehicle to the destination
     *
     * @param distance Only up to the first point that is at least so many meters away
     * @return Usually one line, but there may be gaps. Each one has at least two points.
     */
    std::vector<PointList> geometryAhead(
        const RouteProgress &progress, std::optional<double> distance = std::nullopt) const;

    /**
     * @brief Get what the driver still has to do, the next maneuver first
     *
     * Doesn't go through the ones that were passed.
     *
     * @param count Not more than this
     * @return They exist as long as the route
     */
    std::vector<const RouteManeuver *> maneuversAhead(
        const RouteProgress &progress, std::size_t count = std::numeric_limits<std::size_t>::max()) const;
};

/**
 * @brief Finds streets and positions on a route without going through all of it
 *
 * Doesn't change, so that it can be used by several threads.
 */
class NAVIT_CORE_EXPORT RouteLocator {
   public:
    explicit RouteLocator(std::shared_ptr<const RouteResult> route);

    /** Is never `nullptr` */
    const std::shared_ptr<const RouteResult> &route() const { return m_route; }

    /** Whether the route uses streets, or goes straight on where there are none. A route along a RouteWaypoint::way
     * can do both. The segments without a street are found as `ItemRef{}`. */
    bool hasStreets() const { return m_hasStreets; }
    bool hasLines() const { return m_streets.contains(ItemRef{}); }

    /** Whether a street is part of the route that is still ahead, or the one where the vehicle is */
    bool isAhead(const ItemRef &street, const RouteProgress &progress) const;
    /**
     * @brief Whether the route uses a street in a direction between the vehicle and the next waypoint
     *
     * Some meters behind the vehicle also count, and the same after the waypoint. The way that comes later can lead
     * back along the same streets, but who turns around before the waypoint doesn't follow the route.
     *
     * @param direction 1 like the item, -1 against it
     */
    bool leadsAlong(const ItemRef &street, int direction, const RouteProgress &progress) const;

    /**
     * @brief Find the closest position on the part of the route that is ahead
     *
     * The first one is used if the route passes the same place more than once.
     *
     * @param last What is behind it isn't searched
     * @param street Only on this street, if it is known
     * @param distance In meters, the result is closer than this to the position
     * @param direction Only where the route uses the street in this direction (1 or -1), 0 for both
     * @param ahead Only on segments that begin at most so many meters after `last`
     * @return Nothing if the vehicle isn't on the route
     */
    std::optional<RouteProgress> find(
        const RouteProgress &last, Point2i position, const std::optional<ItemRef> &street, double distance,
        int direction = 0, double ahead = std::numeric_limits<double>::infinity()) const;

   private:
    std::shared_ptr<const RouteResult> m_route;
    /** The segments of each street. The route may use a street several times. */
    std::unordered_multimap<ItemRef, std::size_t, ItemRefHash> m_streets;
    bool m_hasStreets = false;
    /** The areas around a fixed number of consecutive segments */
    std::vector<CoordRect> m_areas;
};

Q_DECLARE_METATYPE(RouteStatus)
Q_DECLARE_METATYPE(RouteProgress)
