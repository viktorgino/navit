#pragma once

#include <chrono>
#include <optional>

#include "navit_core_export.h"

struct NavitSpeedWarningConfig;

/** @brief What the driver sees, all of it belongs to the same moment */
struct SpeedReading {
    int speed = 0;        /**< In the unit of the SpeedMonitor */
    int limit = -1;       /**< In the unit of the SpeedMonitor, negative if it isn't known */
    bool tooFast = false; /**< Never set if the limit isn't known */
    bool known = true;    /**< Otherwise the speed is 0, but the vehicle probably isn't */

    bool operator==(const SpeedReading &) const = default;
};

/**
 * @brief Compares the speed with the speed limit
 *
 * The driver is only warned if the vehicle is faster than the tolerance allows, and the warning ends a bit below the
 * speed at which it begins. It doesn't flicker this way if somebody drives exactly as fast as it is allowed.
 */
class NAVIT_CORE_EXPORT SpeedMonitor {
   public:
    using Time = std::chrono::milliseconds;

    static constexpr double kilometersPerMile = 1.609344;
    /** How much slower than at its beginning the vehicle is when the warning ends, in km/h */
    static constexpr double hysteresis = 2;
    /** The sound comes this long after the beginning of the warning. A single wrong position doesn't cause one. */
    static constexpr Time soundDelay{2000};

    explicit SpeedMonitor(const NavitSpeedWarningConfig &config);

    /** Whether the speeds are in miles per hour, like the signs beside the street. They are in km/h otherwise. */
    void setImperial(bool imperial) { m_imperial = imperial; }

    /**
     * @brief There is another speed or limit
     *
     * @param speed In km/h, nothing if the vehicle drives without a position
     * @param limit In km/h, the one that is on the map. 0 or less if it isn't known.
     */
    SpeedReading update(std::optional<double> speed, int limit);

    /**
     * @brief Ask whether a sound is needed, at most once for each warning
     *
     * @param now The time of any clock that doesn't go back
     */
    bool needsSound(Time now);

   private:
    double m_tolerance, m_minimum;
    bool m_imperial = false;
    int m_limit = -1;
    bool m_tooFast = false;
    std::optional<Time> m_since; /**< When needsSound() has seen the warning first */
    bool m_soundPlayed = false;
};
