#include "drivingstate.h"

#include <algorithm>
#include <chrono>

static DrivingMonitor::Time now() {
    return std::chrono::duration_cast<DrivingMonitor::Time>(std::chrono::steady_clock::now().time_since_epoch());
}

DrivingReader::DrivingReader(NavitInterface &navit, double speed) : m_navit(navit), m_speed(speed), m_monitor(speed) {
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        m_monitor.pass(now());
        tell();
    });
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::vehicleMoved, this, &DrivingReader::read);
    connect(signal, &NavitSignals::vehicleChanged, this, &DrivingReader::startAgain);
}

void DrivingReader::read() {
    const NavitVehicleState vehicle = m_navit.getVehicleState();
    /* the speed isn't known in a tunnel, and an estimated vehicle that waits at its end may still drive */
    m_monitor.update(vehicle.valid && !vehicle.estimated ? std::optional(vehicle.speed) : std::nullopt, now());
    tell();
}

void DrivingReader::allowPassenger() {
    m_monitor.allowPassenger(now());
    tell();
}

void DrivingReader::startAgain() {
    m_monitor = DrivingMonitor(m_speed);
    tell();
}

void DrivingReader::tell() {
    if (const std::optional<DrivingMonitor::Time> next = m_monitor.nextChange())
        m_timer.start(std::max(*next - now(), DrivingMonitor::Time(0))); /* it is started again if this is too early */
    else
        m_timer.stop();
    if (m_reduced == m_monitor.isReduced()) return;
    m_reduced = m_monitor.isReduced();
    emit reducedChanged(m_reduced);
}

void DrivingState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_navit = navit;
    setRestrictions(navit ? navit->getNavit().getDrivingRestrictions() : NavitDrivingRestrictionsConfig());
    emit navitChanged();
}

void DrivingState::setRestrictions(const NavitDrivingRestrictionsConfig &restrictions) {
    m_reader.reset();
    m_restrictions = restrictions;
    setReduced(false);
    if (m_navit && restrictions.enabled) {
        m_reader.reset(new DrivingReader(m_navit->getNavit(), restrictions.speed));
        connect(m_reader.get(), &DrivingReader::reducedChanged, this, &DrivingState::setReduced);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    emit restrictionsChanged();
}

void DrivingState::allowPassenger() {
    if (!m_reader || !m_restrictions.passenger_override) return;
    CoreThread::run([reader = m_reader.get()] { reader->allowPassenger(); });
}

void DrivingState::setReduced(bool reduced) {
    if (m_reduced == reduced) return;
    m_reduced = reduced;
    emit reducedChanged();
}
