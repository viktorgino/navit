#include "driving_monitor.h"

#include <algorithm>

void DrivingMonitor::update(std::optional<double> speed, Time now) {
    /* what has ended before this position came doesn't go on with it */
    pass(now);
    if (!speed) {
        m_fastSince.reset();
        /* a vehicle that was slow already stops as if the position was still there */
        if (m_driving && !m_stopsAt) m_stopsAt = now + lostTime;
        return;
    }
    if (*speed > m_speed) {
        m_stopsAt.reset();
        if (!m_fastSince) m_fastSince = now;
        if (now - *m_fastSince >= startTime) {
            m_driving = true;
            m_stoppedSince.reset();
        }
        return;
    }
    m_fastSince.reset();
    if (!m_driving) return;
    if (*speed <= m_speed * stopPart)
        m_stopsAt = std::min(m_stopsAt.value_or(Time::max()), now + stopTime);
    else
        m_stopsAt.reset();
}

void DrivingMonitor::pass(Time now) {
    if (m_stopsAt && now >= *m_stopsAt) {
        m_driving = false;
        m_stopsAt.reset();
        m_stoppedSince = now;
    }
    if (m_passengerUntil && (now >= *m_passengerUntil || (m_stoppedSince && now >= *m_stoppedSince + parkedTime)))
        m_passengerUntil.reset();
}

std::optional<DrivingMonitor::Time> DrivingMonitor::nextChange() const {
    std::optional<Time> ret = m_stopsAt;
    const auto add = [&ret](Time time) { ret = std::min(ret.value_or(Time::max()), time); };
    if (m_passengerUntil) {
        add(*m_passengerUntil);
        if (m_stoppedSince) add(*m_stoppedSince + parkedTime);
    }
    return ret;
}
