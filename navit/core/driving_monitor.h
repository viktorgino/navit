#pragma once

#include <chrono>
#include <optional>

#include "navit_core_export.h"

/**
 * @brief Decides whether the vehicle is driving, and whether the user interface is reduced because of that
 *
 * It begins quickly and ends slowly, so that nothing changes all the time in stop-and-go traffic. There is no signal
 * for the time: whoever uses this calls pass() at the time that nextChange() tells.
 */
class NAVIT_CORE_EXPORT DrivingMonitor {
   public:
    /** Of any clock that doesn't go back */
    using Time = std::chrono::milliseconds;

    /** The vehicle has to be faster than the limit for this long. A single wrong position isn't enough. */
    static constexpr Time startTime{500};
    /** The vehicle has to be slow for this long. Most stops in a traffic jam are shorter. */
    static constexpr Time stopTime{8000};
    /** Walking speed is this part of the limit, 5 km/h if that is 8 km/h. The vehicle has to be slower to stop. */
    static constexpr double stopPart = 0.625;
    /** How long a vehicle still drives after its position was lost. This is long enough for nearly all tunnels, but
     * somebody who has parked in a garage doesn't have to wait for the sky. */
    static constexpr Time lostTime = std::chrono::minutes(5);
    /** How long a passenger can use everything. It isn't for the whole trip, they may forget that the driver could use
     * it as well. */
    static constexpr Time passengerTime = std::chrono::minutes(10);
    /** It also ends when the vehicle has stopped for this long, the passenger may have left it. Red lights are
     * shorter. */
    static constexpr Time parkedTime = std::chrono::minutes(2);

    /** @param speed In km/h, the vehicle drives if it is faster */
    explicit DrivingMonitor(double speed) : m_speed(speed) {}

    /**
     * @brief There is another position
     *
     * @param speed In km/h, nothing if the position isn't known. It doesn't drive as long as it was never known: the
     * destination is often entered before the receiver has found the satellites.
     */
    void update(std::optional<double> speed, Time now);
    /** A passenger wants to use everything */
    void allowPassenger(Time now) { m_passengerUntil = now + passengerTime; }
    /** Nothing has happened but the time */
    void pass(Time now);
    /** When pass() has to be called unless there is another position before, nothing if this isn't necessary */
    std::optional<Time> nextChange() const;

    bool isDriving() const { return m_driving; }
    bool isReduced() const { return m_driving && !m_passengerUntil; }

   private:
    double m_speed;
    bool m_driving = false;
    std::optional<Time> m_fastSince;      /**< Only while it is faster than the limit */
    std::optional<Time> m_stopsAt;        /**< Only while it drives, but is slow or its position isn't known */
    std::optional<Time> m_stoppedSince;   /**< Only while it doesn't drive */
    std::optional<Time> m_passengerUntil; /**< Only while a passenger can use everything */
};
