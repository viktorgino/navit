/*
 * Based on SUNRISET.C, which Paul Schlyter released to the public domain in December 1992
 */

#include "core/sun.h"

#include <cmath>
#include <numbers>

namespace {

constexpr double radian = std::numbers::pi / 180;

double sin_degrees(double angle) { return std::sin(angle * radian); }
double cos_degrees(double angle) { return std::cos(angle * radian); }

/** Reduce an angle to 0..360 */
double revolution(double angle) { return angle - 360.0 * std::floor(angle / 360.0); }

/** Reduce an angle to -180..180 */
double half_revolution(double angle) { return angle - 360.0 * std::floor(angle / 360.0 + 0.5); }

/** Days since 1999-12-31, 0:00 UTC */
long days_since_2000(long year, int month, int day) {
    return 367 * year - 7 * (year + (month + 9) / 12) / 4 + 275 * month / 9 + day - 730530;
}

/** Sidereal time in Greenwich at 0:00 UTC, in degrees */
double sidereal_time(double day) {
    return revolution((180.0 + 356.0470 + 282.9404) + (0.9856002585 + 4.70935E-5) * day);
}

struct SunPosition {
    double right_ascension; /**< Degrees */
    double declination;     /**< Degrees */
    double distance;        /**< Astronomical units */
};

SunPosition sun_position(double day) {
    const double mean_anomaly = revolution(356.0470 + 0.9856002585 * day);
    const double perihelion = 282.9404 + 4.70935E-5 * day;
    const double eccentricity = 0.016709 - 1.151E-9 * day;

    const double eccentric_anomaly = mean_anomaly + eccentricity / radian * sin_degrees(mean_anomaly) *
                                                        (1.0 + eccentricity * cos_degrees(mean_anomaly));
    const double orbit_x = cos_degrees(eccentric_anomaly) - eccentricity;
    const double orbit_y = std::sqrt(1.0 - eccentricity * eccentricity) * sin_degrees(eccentric_anomaly);
    const double distance = std::hypot(orbit_x, orbit_y);
    const double longitude = std::atan2(orbit_y, orbit_x) / radian + perihelion;

    const double obliquity = 23.4393 - 3.563E-7 * day;
    const double x = distance * cos_degrees(longitude);
    const double y = distance * sin_degrees(longitude) * cos_degrees(obliquity);
    const double z = distance * sin_degrees(longitude) * sin_degrees(obliquity);
    return {std::atan2(y, x) / radian, std::atan2(z, std::hypot(x, y)) / radian, distance};
}

}  // namespace

bool SunTimes::is_up(double hour) const {
    const double since_rise = hour - rise;
    return since_rise - 24 * std::floor(since_rise / 24) < set - rise;
}

SunTimes sun_times(int year, int month, int day, double longitude, double latitude, double altitude, bool upper_limb) {
    const double noon = days_since_2000(year, month, day) + 0.5 - longitude / 360.0;
    const double local_sidereal_time = revolution(sidereal_time(noon) + 180.0 + longitude);
    const SunPosition sun = sun_position(noon);
    const double south = 12.0 - half_revolution(local_sidereal_time - sun.right_ascension) / 15.0;

    if (upper_limb) altitude -= 0.2666 / sun.distance;
    const double cos_arc = (sin_degrees(altitude) - sin_degrees(latitude) * sin_degrees(sun.declination)) /
                           (cos_degrees(latitude) * cos_degrees(sun.declination));
    if (cos_arc >= 1.0) return {SunTimes::Kind::always_down, south, south};
    if (cos_arc <= -1.0) return {SunTimes::Kind::always_up, south - 12, south + 12};
    const double arc = std::acos(cos_arc) / radian / 15.0;
    return {SunTimes::Kind::normal, south - arc, south + arc};
}
