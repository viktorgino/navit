#pragma once

#include <atomic>
#include <vector>

#include <QString>

#include "core/map_set.h"

/** @brief What is known about the address of a place, everything can be empty */
struct Address {
    QString house_number;
    QString street;
    QString district;
    QString town;
    bool near_street = false; /**< The place isn't right at the street */

    /** For people, for example `Main Street 5, Springfield` */
    QString toString() const;
};

/**
 * @brief Get the address of a place on the map
 *
 * @param canceled Return as soon as this is set
 */
Address find_address(
    const std::vector<Map> &maps, Point2i place, enum projection pro, const std::atomic<bool> *canceled = nullptr);

/** Get the area that has everything within a distance in meters */
CoordRect area_around(Point2i center, enum projection pro, double distance);
