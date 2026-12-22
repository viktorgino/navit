#include "camera_director.h"

#include <algorithm>
#include <cmath>

/** In km/h, a vehicle that is slower stands. The speed of a receiver isn't exactly 0 then. */
static constexpr double standing_speed = 3;
/** Time in seconds in which the speed follows the one of the positions. That one isn't exact, the one of the demo
 * vehicle changes by up to 10 km/h from one position to the next. */
static constexpr double speed_time = 2;
/** In km/h. The view stays as it is if the vehicle is only this much slower. */
static constexpr double tolerance = 5;
/** In seconds, how long the vehicle has to be slower until the view comes closer. Only the time at a steady speed
 * counts, nobody knows how fast the vehicle will be after braking or accelerating. */
static constexpr double slower_time = 12;
/** In km/h. The vehicle is much slower than what is shown, like on the way out of a motorway. */
static constexpr double much_slower = 50;
/** The same as #slower_time for that. The time while braking counts as well, so that the junction at the end of the
 * exit is shown from close. Braking for a red light on other streets takes less. */
static constexpr double much_slower_time = 5;
/** The same two if the vehicle was that slow shortly before without staying so, like in stop-and-go traffic */
static constexpr double slower_time_in_wave = 30;
static constexpr double much_slower_time_in_wave = 15;
/** In seconds of driving, how long it takes to forget that */
static constexpr double calm_time = 120;
/** In km/h. A wave that began at another speed than now by more than this was on another road, or before the exit. */
static constexpr double wave_tolerance = 40;
/** In seconds. Nothing is known about the time without positions if they are further apart than this. */
static constexpr double max_interval = 5;
/** Time in seconds in which the view comes closer. It is slower than what can happen while accelerating. */
static constexpr double closer_time = 6;
/** Per second, how fast the shown speed follows. There is a new speed only once per second, that can't be seen. */
static constexpr double stiffness = 1.5;

/** Part of the way that is covered in some seconds */
static double ease(double seconds, double duration) { return 1 - std::exp(-seconds / duration); }

CameraDirector::View CameraDirector::viewForSpeed(double speed) {
    /* a street with houses up to 30 km/h, the next kilometers on a motorway from 120 km/h */
    const double part = std::clamp((speed - 30) / 90, 0.0, 1.0);
    return {
        .zoom = std::lerp(17., 14., part),
        /* the fog begins at the upper edge of the view if the pitch is higher than that */
        .pitch = std::lerp(45., 65., part),
        .lead = std::lerp(0., 0.2, part)};
}

double CameraDirector::zoomForArea(QSizeF area, QSizeF viewport) {
    const double units =
        std::max({area.width() / viewport.width(), area.height() / viewport.height(), std::exp2(14 - 17.0)});
    return 14 - std::log2(units * 1.2);
}

/** The camera has another way to go from what was shown until now, it doesn't have to be a slow one */
void CameraDirector::showAtOnce() {
    m_shown_speed = m_view_speed;
    m_shown_change = 0;
}

void CameraDirector::setMode(Mode mode) {
    if (mode == Mode::Cruise && m_mode != mode) showAtOnce();
    m_mode = mode;
}

void CameraDirector::setAutoZoom(bool auto_zoom) {
    if (auto_zoom && !m_auto_zoom) showAtOnce();
    m_auto_zoom = auto_zoom;
}

void CameraDirector::resetSpeed(double speed) {
    m_speed = m_view_speed = m_lowest = m_highest = speed;
    m_slower = m_much_slower = 0;
    m_closer = false;
    showAtOnce();
}

void CameraDirector::addSpeed(double speed, double seconds) {
    seconds = std::clamp(seconds, 0.0, max_interval);
    m_speed += (speed - m_speed) * ease(seconds, speed_time);
    /* this goes on while the vehicle stands, it would stop half way at a red light otherwise */
    const bool accelerating = speed > m_speed + tolerance;
    if (m_closer && !accelerating && m_speed < m_view_speed - tolerance)
        m_view_speed += (m_speed + tolerance - m_view_speed) * ease(seconds, closer_time);
    /* it will most likely be as fast as before when it goes on */
    if (speed < standing_speed) return;

    const bool knows_wave = m_since_wave < calm_time && std::abs(m_highest - m_wave_start) < wave_tolerance;
    m_since_wave = knows_wave && m_speed <= m_wave_speed + tolerance ? 0 : m_since_wave + seconds;
    m_lowest = std::min(m_lowest, m_speed);
    /* the view only gets closer and closer to the speed, it doesn't have to get there exactly */
    if (m_speed >= m_view_speed - tolerance - (m_closer ? 1 : 0)) {
        /* it has been slower for a while, it may be the first of several times */
        if (m_closer || m_slower > slower_time / 2) {
            m_wave_speed = knows_wave ? std::min(m_wave_speed, m_lowest) : m_lowest;
            m_wave_start = knows_wave ? std::max(m_wave_start, m_highest) : m_highest;
            m_since_wave = 0;
        }
        m_view_speed = std::max(m_view_speed, m_speed);
        m_lowest = m_speed;
        m_highest = m_view_speed;
        m_slower = m_much_slower = 0;
        m_closer = false;
        return;
    }
    const bool braking = speed < m_speed - tolerance;
    if (!accelerating && !braking) m_slower += seconds;
    if (m_speed > m_view_speed - much_slower)
        m_much_slower = 0;
    else if (!accelerating)
        m_much_slower += seconds;
    /* a speed that is even lower than the one of the wave is something else */
    const bool in_wave = knows_wave && m_speed > m_wave_speed - tolerance;
    if (m_slower > (in_wave ? slower_time_in_wave : slower_time) ||
        m_much_slower > (in_wave ? much_slower_time_in_wave : much_slower_time))
        m_closer = true;
}

bool CameraDirector::advance(double seconds) {
    if (!followsSpeed()) return false;
    const double missing = m_view_speed - m_shown_speed;
    if (std::abs(missing) < 0.01 && std::abs(m_shown_change) < 0.01) {
        showAtOnce();
        return false;
    }
    /* a spring that doesn't swing: the view starts and stops smoothly. This is exact for any time between frames. */
    const double fading = std::exp(-stiffness * seconds);
    const double rate = m_shown_change - stiffness * missing;
    m_shown_speed = m_view_speed + (-missing + rate * seconds) * fading;
    m_shown_change = (m_shown_change - stiffness * rate * seconds) * fading;
    return true;
}

std::optional<double> CameraDirector::zoom() const {
    return followsSpeed() ? std::optional(viewForSpeed(m_shown_speed).zoom) : std::nullopt;
}

std::optional<double> CameraDirector::pitch() const {
    return followsSpeed() && m_auto_pitch ? std::optional(viewForSpeed(m_shown_speed).pitch) : std::nullopt;
}

double CameraDirector::lead() const { return followsSpeed() ? viewForSpeed(m_shown_speed).lead : 0; }
