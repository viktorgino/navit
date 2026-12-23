#pragma once

/**
 * @brief How many seconds before a maneuver it is announced at the latest, 0 if only the distance counts
 *
 * A prompt also begins early enough to be finished before the next one, and the last one before the maneuver.
 */
struct AnnounceTimes {
    double level0 = 3;
    double level1 = 10;
    double level2 = 25;
    /** A maneuver that follows within this time is told together with the first one, 0 for never */
    double combine = 8;

    bool operator==(const AnnounceTimes &) const = default;
};
