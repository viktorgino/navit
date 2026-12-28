#include "speed_monitor.h"

#include <algorithm>
#include <cmath>

#include "config_loader_navit.h"

SpeedMonitor::SpeedMonitor(const NavitSpeedWarningConfig &config)
    : m_tolerance(config.tolerance), m_minimum(config.minimum) {}

SpeedReading SpeedMonitor::update(std::optional<double> known, int limit) {
    const double unit = m_imperial ? kilometersPerMile : 1, speed = known.value_or(0);
    SpeedReading ret{.known = known.has_value()};
    ret.speed = static_cast<int>(std::lround(speed / unit));
    if (limit > 0) ret.limit = static_cast<int>(std::lround(limit / unit));

    /* the warning for another limit doesn't matter for this one */
    if (ret.limit != m_limit) m_tooFast = false;
    m_limit = ret.limit;
    if (ret.limit > 0) {
        /* the map has whole km/h, which are a bit less or more than what is on a sign with miles */
        const double allowed = ret.limit * unit;
        const double begin = allowed + std::max(allowed * m_tolerance / 100, m_minimum);
        m_tooFast = speed > (m_tooFast ? begin - hysteresis : begin);
    }
    if (!m_tooFast) {
        m_since.reset();
        m_soundPlayed = false;
    }
    ret.tooFast = m_tooFast;
    return ret;
}

bool SpeedMonitor::needsSound(Time now) {
    if (!m_tooFast || m_soundPlayed) return false;
    if (!m_since) m_since = now;
    m_soundPlayed = now - *m_since >= soundDelay;
    return m_soundPlayed;
}
