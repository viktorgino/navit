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
/** In seconds, how long the vehicle has to be slower until the view comes closer. Braking for a red light or a bend
 * takes less, and the time until the vehicle has got faster again doesn't count. */
static constexpr double slower_time = 12;
/** The same if the vehicle has just been slower without staying so, like in stop-and-go traffic. */
static constexpr double wave_time = 30;
/** In seconds, how long it takes to forget that */
static constexpr double calm_time = 120;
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
    m_speed = m_view_speed = speed;
    m_slower = 0;
    showAtOnce();
}

void CameraDirector::addSpeed(double speed, double seconds) {
    /* nothing is known about the time without positions */
    seconds = std::clamp(seconds, 0.0, 1.5);
    m_speed += (speed - m_speed) * ease(seconds, speed_time);
    /* it will most likely be as fast as before when it goes on */
    if (speed < standing_speed) return;
    m_since_wave += seconds;
    m_since_closer += seconds;
    const bool was_slower = m_slower > slower_time;
    if (m_speed >= m_view_speed) {
        if (was_slower || m_since_closer < calm_time) m_since_wave = 0;
        m_view_speed = m_speed;
        m_slower = 0;
    }
    else if (m_speed >= m_view_speed - tolerance) {
        /* either the view has just come closer to this, or it has waited long enough */
        if (was_slower && m_since_closer > slower_time) m_since_wave = 0;
        m_slower = 0;
    }
    else if (speed <= m_speed + tolerance) {
        /* and it isn't accelerating */
        m_slower += seconds;
        if (m_slower > (m_since_wave < calm_time ? wave_time : slower_time)) {
            m_view_speed += (m_speed + tolerance - m_view_speed) * ease(seconds, closer_time);
            m_since_closer = 0;
        }
    }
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
