#pragma once

#include <cstddef>
#include <vector>

#include <QMetaType>
#include <QString>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/signpost.h"
#include "navit_core_export.h"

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
     * turn at the exit is for those who are already in it. It is the same with the other bends of a turn over a road
     * with two carriageways, the driver may have to wait between them. */
    std::size_t firstSegment = 0;
    bool onlyTurnAround = false;       /**< Only if the vehicle points into the wrong direction at the start */
    int distanceTo = 0;                /**< From the start of the route in meters */
    int durationTo = 0;                /**< From the start of the route in tenths of a second */
    int segmentLength = 0;             /**< Length of the road segment after this maneuver in meters */
    QString streetName = {};           /**< Target street name */
    QString streetNameSystematic = {}; /**< Target road ref/number (e.g. "B 1") */
    QString destination = {};          /**< Motorway/ramp signpost text */
    Signpost sign = {};                /**< At the road after the maneuver, only what the driver needs of it */
    int exitNumber = 0;                /**< 1-based exit number for RoundaboutExit */
    bool roundaboutLeft = false;       /**< True for clockwise / left-hand traffic roundabouts */
    /** The angle between the roads before and after the roundabout in degrees, from -180 to 180: 0 is straight on, 90
     * is to the right. Going back where one came from, once around it, is 180 with left-hand traffic and otherwise
     * -180. If the roads bend near the roundabout, the angle is limited to what suits the way around it. */
    int roundaboutTurn = 0;
    /** From the beginning to the end of the maneuver in meters: from the entry to the exit of a roundabout, or from the
     * first to the last bend of a turn over a road with two carriageways. It is 0 for other maneuvers. */
    int lengthInside = 0;
    int durationInside = 0;            /**< The same in tenths of a second */
    Point2i position{};                /**< Map coordinate of the maneuver, where it begins */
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
 * Needs nothing but the route, so it doesn't matter who has calculated it. This is done only once for each route.
 *
 * @param route Complete, see RouteResult::finalize(), with names, branches and roundabouts
 * @return In the order of the way, the last one is the arrival. Empty if the route has no segments.
 */
NAVIT_CORE_EXPORT std::vector<RouteManeuver> find_maneuvers(const RouteResult &route);

/**
 * @brief Get the same route after its first waypoint was reached
 *
 * All segments stay as they are, also the ones that the vehicle has passed, and the way to the waypoint belongs to the
 * next leg. If the driver has to turn there, that is a maneuver now.
 *
 * @param route Has more than one leg
 */
NAVIT_CORE_EXPORT RouteResult skip_waypoint(const RouteResult &route);

Q_DECLARE_METATYPE(ManeuverAction)
