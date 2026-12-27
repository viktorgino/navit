#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include <QDateTime>
#include <QString>
#include <QStringList>

#include "core/found_place.h"
#include "core/map_set.h"
#include "core/route_corridor.h"
#include "core/route_plan.h"
#include "core/stop_detour.h"

/**
 * @file
 * @brief The search for places along the route: fuel, a restaurant or everything with a name
 */

/** @brief What to look for along the route */
struct AlongRequest {
    /** See SearchCategory::id. If there are none, the #text is used. */
    QStringList categories = {};
    /** A name or a kind of place, as it was typed */
    QString text = {};
    std::size_t limit = 10; /**< A driver gets less */
    /** For the packages. The maps without an index have the same time once more. */
    std::chrono::milliseconds time_limit{4000};
};

/** @brief A place along the route */
struct PlaceAlong {
    FoundPlace place;
    /** Its position in the projection of the route */
    Point2i point;
    /** With the rough detour */
    RouteCorridor::Spot spot;
    /** The way from the start of the route to the place in meters, roughly. The list is in the order of this. */
    double distance = 0;
    QDateTime arrival;                     /**< Roughly, for the opening hours */
    std::optional<StopDetour> detour = {}; /**< As soon as it was calculated */
};

/** @brief The places along the route, the next one first */
struct AlongResults {
    uint64_t route = 0; /**< See RouteResult::number */
    std::vector<PlaceAlong> places;
    /** `false` if there was no time to look at all of the route */
    bool isComplete = true;
    QStringList failed = {}; /**< The names of the regions that can't be searched now */
};

/**
 * @brief Find places near the part of the route that is still ahead
 *
 * It only looks at the areas around the line of the route, so a long route takes a few times as long as a short one.
 *
 * What is found first isn't always useful: there can be a hundred restaurants in the first town. So the rest of the way
 * is divided into as many sections as there can be results, short ones at the beginning and longer ones far away. The
 * place with the shortest rough detour of each section is a result. A section without any leaves its place to the best
 * ones that are left. What is closed when the driver gets there is only used if there is nothing else.
 *
 * What is behind the vehicle isn't a result, and what is a stop or the destination of the trip isn't one either.
 *
 * The results are in the order of the way and not of the detour. So the list stays as it is when the exact detours are
 * known, and the driver finds what is next at the top.
 *
 * @param corridor Of the RoutePlan::route
 * @param now When the vehicle is at the begin of the corridor
 */
AlongResults find_along_route(
    const MapCollection &maps, const AlongRequest &request, const RouteCorridor &corridor, const QDateTime &now,
    const std::atomic<bool> *canceled);
