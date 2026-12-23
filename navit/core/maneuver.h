#pragma once

#include <atomic>
#include <cstddef>
#include <vector>

#include <QMetaType>
#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "navit_core_export.h"

struct RouteGraph;
struct RouteResult;

/**
 * @brief Turn-by-turn maneuver classification
 */
enum class ManeuverAction {
    None = 0,
    Straight,
    SlightLeft,
    Left,
    SharpLeft,
    SlightRight,
    Right,
    SharpRight,
    KeepLeft,
    KeepRight,
    ExitLeft,
    ExitRight,
    MergeLeft,
    MergeRight,
    UTurnLeft,
    UTurnRight,
    RoundaboutExit,
    Waypoint,
    Arrive,
};

/**
 * @brief What the driver has to do at one place of a route
 *
 * It doesn't depend on the position of the vehicle, see RouteResult::maneuversAhead() for that.
 */
struct RouteManeuver {
    ManeuverAction action = ManeuverAction::None;
    std::size_t segment = 0; /**< Index into RouteResult::segments, the last one before the maneuver */
    /** Isn't shown before the vehicle is on this segment. Who enters a roundabout is only told which exit to take, the
     * turn at the exit is for those who are already in it. */
    std::size_t firstSegment = 0;
    bool onlyTurnAround = false;       /**< Only if the vehicle points into the wrong direction at the start */
    int distanceTo = 0;                /**< From the start of the route in meters */
    int durationTo = 0;                /**< From the start of the route in tenths of a second */
    int segmentLength = 0;             /**< Length of the road segment after this maneuver in meters */
    QString streetName = {};           /**< Target street name */
    QString streetNameSystematic = {}; /**< Target road ref/number (e.g. "B 1") */
    QString destination = {};          /**< Motorway/ramp signpost text */
    int exitNumber = 0;                /**< 1-based exit number for RoundaboutExit */
    bool roundaboutLeft = false;       /**< True for clockwise / left-hand traffic roundabouts */
    /** The angle between the roads before and after the roundabout in degrees, from -180 to 180: 0 is straight on, 90
     * is to the right. Going back where one came from, once around it, is 180 with left-hand traffic and otherwise
     * -180. If the roads bend near the roundabout, the angle is limited to what suits the way around it. */
    int roundaboutTurn = 0;
    int lengthInside = 0;              /**< From the entry to the exit of the roundabout in meters */
    int durationInside = 0;            /**< The same in tenths of a second */
    Point2i position{};                /**< Map coordinate of the maneuver */
    ItemType roadType = type_none;     /**< Approaching road type (used for announce thresholds) */
    ItemType nextRoadType = type_none; /**< Of the road after the maneuver, like streetName */
    int distanceToPlace = 0;           /**< From here to the chosen place in meters, for Waypoint and Arrive */

    bool operator==(const RouteManeuver &) const = default;
};

/**
 * @brief A maneuver that the map shows from close, see Navigation::placesAhead()
 */
struct ManeuverPlace {
    Point2i position{}; /**< In projection_mg */
    int remainingDistance =
        0; /**< From there to the last destination in meters, like RouteProgress::remainingDistance */
    /** AnnounceThreshold::level1 of the maneuver or of the road before it, it is shown from there on */
    int announceDistance = 0;

    bool operator==(const ManeuverPlace &) const = default;
};

/**
 * @brief Find everything that the driver has to do on a route
 *
 * Reads the names of all streets on the way from the map. This takes a while, so it is done where the route is
 * calculated and only once for each route.
 *
 * @param route Complete, see RouteResult::finalize()
 * @param graph The one of the route. All places are taken for crossings without it.
 * @param canceled The result isn't needed any more if this is set
 * @return In the order of the way, the last one is the arrival. Empty if the route has no segments.
 */
NAVIT_CORE_EXPORT std::vector<RouteManeuver> find_maneuvers(
    const RouteResult &route, const RouteGraph *graph, const std::atomic<bool> *canceled = nullptr);

/**
 * @brief Get the same route after its first waypoint was reached
 *
 * All segments stay as they are, also the ones that the vehicle has passed, and the way to the waypoint belongs to the
 * next leg. If the driver has to turn there, that is a maneuver now.
 *
 * Reads the name of at most one street from the map.
 *
 * @param route Has more than one leg
 */
NAVIT_CORE_EXPORT RouteResult skip_waypoint(const RouteResult &route);

Q_DECLARE_METATYPE(ManeuverAction)
