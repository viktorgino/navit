#pragma once

#include <chrono>
#include <optional>
#include <vector>

#include <QPointF>

#include "NavitInterface.h"

/**
 * @brief Shows the vehicle where it is now, although its position is only received once per second
 *
 * The vehicle is moved with its last speed along the way that is ahead of it: the route, the street, or straight on.
 * The next position is never exactly where it is shown then. This error isn't corrected at once, it fades away within a
 * few seconds. A vehicle that is too far ahead gets slower for that, it isn't moved backwards unless it is much too
 * far. After positions that were only estimated it waits longer.
 *
 * Without another position it goes on for #prediction_time, and then stops within #stopping_time.
 *
 * It has no clock of its own, the times are the ones of NavitVehicleState::time.
 */
class VehicleMotion {
   public:
    using Time = std::chrono::steady_clock::time_point;

    /** In meters. A vehicle whose next position is further away than this didn't drive there, it is shown there at
     * once. */
    static constexpr double jump_distance = 500;
    static constexpr double prediction_time = 2; /**< In seconds */
    static constexpr double stopping_time = 2;   /**< In seconds */

    /** What is shown at some time */
    struct Sample {
        QPointF position;   /**< In Mercator units */
        double heading = 0; /**< In degrees from 0 to 360 */
        /** The last position on the route, nothing if the vehicle isn't on it */
        std::optional<RouteProgress> progress;
        double ahead = 0;    /**< How far the vehicle is after #progress on the route, negative if it is before it */
        bool moving = false; /**< It will be somewhere else later, also without another position */

        bool operator==(const Sample &) const = default;
    };

    /**
     * @brief Use the next position
     *
     * It may also be the same one as before with another way ahead, because there is another route.
     *
     * @return Whether the vehicle is shown there at once
     */
    bool addFix(const NavitVehicleState &state);

    /** Get what is shown at a time, or at the last one if that was later. There has to be a position. */
    Sample sample(Time time);

    bool isValid() const { return m_valid; }

   private:
    /** A position, and how the vehicle goes on from there */
    struct Fix {
        QPointF position;
        double direction = 0;       /**< In degrees */
        double speed = 0;           /**< In meters per second */
        double acceleration = 0;    /**< In meters per square second */
        std::vector<QPointF> ahead; /**< Empty if nothing is known about the way */
        std::optional<RouteProgress> progress;
        double lead = 0; /**< How far it is before the position of #progress */
    };
    struct Place {
        double distance; /**< From the start of the way */
        double offset;   /**< From the way */
    };

    bool m_valid = false;
    double m_scale = 1; /**< Mercator units per meter. The lengths here are in Mercator units if not said otherwise. */

    Fix m_fix;             /**< The last position that was used */
    double m_fix_time = 0; /**< When it was received. In seconds, like all times here. */
    double m_reported_speed = 0;
    double m_change = 0;  /**< Of the reported speed since the position before, in meters per square second */
    QPointF m_unreported; /**< How far it has moved although its speed was 0 */
    int m_backwards = 0;  /**< How many positions in a row were behind the one before */

    /** A bit of the way behind the vehicle that is shown, and the way ahead. It is longer than the vehicle can get
     * without another position, or ends at the destination. */
    std::vector<QPointF> m_way;
    std::vector<double> m_lengths; /**< From the start of the way to each of its points */
    double m_fix_distance = 0;     /**< From the start of the way to the last position */
    bool m_has_line = false;       /**< The heading is the direction of the way, and not the one of the position */

    /* what is shown */
    double m_time = 0;
    double m_distance = 0;    /**< From the start of the way */
    QPointF m_offset;         /**< From this place, until the vehicle has got to another way */
    double m_turn = 0;        /**< The same for the heading */
    bool m_returning = false; /**< It is moved backwards */

    bool m_estimated = false; /**< The last position was only estimated, see NavitVehicleState::estimated */
    bool m_wait_long = false; /**< It is too far ahead because of that */

    bool isTooClose(const Fix &fix, double seconds) const;
    void checkSpeed(Fix &fix, QPointF moved, double passed, bool backwards);
    void setWay(const Fix &fix, std::vector<QPointF> behind);
    Place closest(QPointF position, double expected, double reach) const;
    QPointF pointAt(double distance) const;
    double headingAt(double distance) const;
    double predict(double time) const;
};
