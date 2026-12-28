#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "core/driver_alerts.h"
#include "core/map_set.h"
#include "core/only_way.h"
#include "core/route.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

/**
 * @file
 * @brief Looks for what DriverAlerts needs: the way ahead, and what the maps have on it
 *
 * All of this can take some milliseconds and reads the maps, so it is for a thread of its own.
 */

/**
 * @brief Get the way along a route
 *
 * @param reach In meters. It ends at the next stop in any case.
 */
NAVIT_CORE_EXPORT AlertWay alert_way(const RouteResult &route, const RouteProgress &progress, double reach);

/**
 * @brief Get the way of a vehicle without a route, along its street as far as nobody would go somewhere else
 *
 * It goes on at a junction if there is only one way for the vehicle, or if the others are only driveways, car parks and
 * tracks through the fields. It ends before everything else, also if the street has the same name behind it.
 *
 * @param street The one of the vehicle, from its position on. OnlyWay::Street::limit has to be set.
 */
NAVIT_CORE_EXPORT AlertWay alert_way(
    const MapCollection &maps, const VehicleProfile &profile, const OnlyWay::Street &street, double reach,
    const std::atomic<bool> *canceled = nullptr);

/**
 * @brief Find the level crossings, the schools and the cameras on a way
 *
 * Only what is certainly on it counts:
 *
 * - A level crossing is a point of the street and of a railway that is in use. One that is on another street, a few
 *   meters beside the way or below its bridge, isn't on it. Trams are left out, they are a part of the traffic, and so
 * is a light rail that is in a street or has traffic signals. Several tracks that are close together are one crossing.
 * - A camera belongs to the street that is closest to it. If the map knows its direction it has to be the one of the
 *   vehicle.
 * - A school isn't a zone, and most of them are somewhere behind other houses. It counts if the way leads closely past
 *   it, on a street that has a low limit, or none and is in a town. If the map has the zones, these are used instead.
 *
 * @param profile To know which streets are for the vehicle
 * @param settings Only these are looked for. Bends are too, although that needs no map.
 * @return In the order of the way
 */
NAVIT_CORE_EXPORT std::vector<AlertPlace> find_alert_places(
    const AlertWay &way, const MapCollection &maps, const VehicleProfile &profile, const AlertSettings &settings,
    const std::atomic<bool> *canceled = nullptr);
