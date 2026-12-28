#pragma once

#include <cmath>
#include <limits>

#include <QByteArray>

#include "core/tracking.h"

/** What a receiver can know in addition to a VehicleFix */
struct PositionDetails {
    double altitude = std::numeric_limits<double>::quiet_NaN(); /**< In meters, NaN if unknown */
    double radius = std::numeric_limits<double>::quiet_NaN();   /**< Accuracy in meters, NaN if unknown */
    double hdop = std::numeric_limits<double>::quiet_NaN();     /**< NaN if unknown */
    int satsUsed = -1;                                          /**< -1 if unknown */
    int satsVisible = -1;                                       /**< -1 if unknown */
    QByteArray nmea; /**< What the receiver sent since the last position, empty if it doesn't use NMEA */
};

/** A position that is received or recorded */
struct PositionRecord {
    VehicleFix fix;
    PositionDetails details = {};
};
