#include "speedstate.h"

#include <chrono>

#include "config_loader_navit.h"
#include "core/logging.h"
#include "core/navigation.h"
#include "core/tracking.h"
#ifdef NAVIT_HAVE_QT_MULTIMEDIA
#include "warningsound.h"
#else
class WarningSound {};
#endif

SpeedReader::SpeedReader(NavitInterface &navit) : m_navit(navit), m_monitor(navit.getSpeedWarning()) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::vehicleMoved, this, &SpeedReader::read);
    connect(signal, &NavitSignals::trackingChanged, this, &SpeedReader::read);
}

void SpeedReader::read() {
    const NavitVehicleState vehicle = m_navit.getVehicleState();
    const Navigation *navigation = m_navit.get_navigation();
    const bool imperial = navigation && navigation->isImperial();
    /* the tracking keeps its last street if it isn't used or if there is no position any more */
    const Tracking *tracking = vehicle.valid && m_navit.isTracking() ? m_navit.get_tracking() : nullptr;
    m_monitor.setImperial(imperial);
    const std::optional<double> speed = vehicle.estimated ? std::nullopt : std::optional(vehicle.speed);
    emit speedRead(m_monitor.update(speed, tracking ? tracking->current().speedLimit : -1), imperial);
    if (m_monitor.needsSound(
            std::chrono::duration_cast<SpeedMonitor::Time>(std::chrono::steady_clock::now().time_since_epoch())))
        emit soundNeeded();
}

SpeedState::SpeedState(QObject *parent) : QObject(parent) {}

SpeedState::~SpeedState() = default;

void SpeedState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_reader.reset();
    m_sound.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new SpeedReader(navit->getNavit()));
        connect(m_reader.get(), &SpeedReader::speedRead, this, &SpeedState::show);
        if (navit->getNavit().getSpeedWarning().sound) {
#ifdef NAVIT_HAVE_QT_MULTIMEDIA
            m_sound = std::make_unique<WarningSound>();
            connect(m_reader.get(), &SpeedReader::soundNeeded, this, [this] {
                if (m_sound) m_sound->play();
            });
#else
            qCWarning(lcGui) << "The speed warning has no sound, Navit was built without Qt Multimedia";
#endif
        }
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({}, false);
    }
    emit navitChanged();
}

void SpeedState::show(const SpeedReading &reading, bool imperial) {
    if (reading == m_reading && imperial == m_imperial) return;
    m_reading = reading;
    m_imperial = imperial;
    emit changed();
}
