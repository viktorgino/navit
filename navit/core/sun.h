#pragma once

/** When the sun rises and sets on a day */
struct SunTimes {
    enum class Kind {
        normal,
        always_up,   /**< The sun doesn't get below the altitude */
        always_down, /**< The sun doesn't get above the altitude */
    };

    Kind kind = Kind::normal;
    double rise = 0; /**< Hours in UTC, can be negative: on the day before */
    double set = 0;  /**< Hours in UTC, can be more than 24: on the day after */

    /** Whether the sun is up at a time of the day. Only useful if the kind is normal. @param hour Hours in UTC */
    bool is_up(double hour) const;
};

/**
 * @brief Calculate when the sun rises and sets
 *
 * @param longitude, latitude Degrees, positive in the east and the north
 * @param altitude Degrees above the horizon that count as sunrise. -35/60 is the usual one (because of the refraction),
 *                 -6 the one for the civil twilight
 * @param upper_limb Whether the upper edge of the sun has to be at the altitude, otherwise it's the center
 */
SunTimes sun_times(
    int year, int month, int day, double longitude, double latitude, double altitude, bool upper_limb = true);
