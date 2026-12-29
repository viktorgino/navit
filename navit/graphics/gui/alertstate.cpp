#include "alertstate.h"

#include <cmath>

#include "core/camera_rules.h"
#include "core/coordinates.h"
#include "core/countries.h"
#include "core/navigation.h"
#include "core/prompt_parts.h"
#include "core/shown_text.h"

AlertReader::AlertReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::vehicleMoved, this, &AlertReader::read);
}

void AlertReader::read() {
    const NavitVehicleState vehicle = m_navit.getVehicleState();
    const Navigation *navigation = m_navit.get_navigation();
    const Reading reading{
        .alert = vehicle.alert,
        .vehicle = vehicle.alert
                       ? from_geo(projection_mg, {vehicle.position.lat, vehicle.position.lng}).value_or(Point2i{})
                       : Point2i{},
        .imperial = navigation && navigation->isImperial(),
        .hasPosition = vehicle.valid,
        .country = vehicle.country};
    if (m_last == reading) return;
    m_last = reading;
    emit alertRead(reading);
}

void AlertState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        connect(&navit->getNavit().getSignals(), &NavitSignals::alertSettingsChanged, this, &AlertState::readSettings);
        m_reader.reset(new AlertReader(navit->getNavit()));
        connect(m_reader.get(), &AlertReader::alertRead, this, &AlertState::show);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
        readSettings();
    }
    else {
        show({});
    }
    emit navitChanged();
}

void AlertState::show(const AlertReader::Reading &reading) {
    const bool isElsewhere = reading.country != m_reading.country || reading.hasPosition != m_reading.hasPosition;
    m_reading = reading;
    emit changed();
    if (isElsewhere) emit countryChanged();
}

void AlertState::readSettings() {
    if (!m_navit) return;
    m_settings = m_navit->getNavit().getAlertSettings();
    emit settingsChanged();
}

void AlertState::set(bool AlertSettings::*setting, bool on) {
    if (!m_navit || m_settings.*setting == on) return;
    /* at once, so that a second change doesn't undo this one */
    m_settings.*setting = on;
    m_navit->getNavit().setAlertSettings(m_settings);
    emit settingsChanged();
}

QString AlertState::image() const {
    if (!m_reading.alert) return {};
    switch (m_reading.alert->kind) {
        case AlertKind::LevelCrossing:
            return m_reading.alert->isOpen ? QStringLiteral("crossing-open") : QStringLiteral("crossing");
        case AlertKind::SharpBend:
            return m_reading.alert->isLeft ? QStringLiteral("bend-left") : QStringLiteral("bend-right");
        case AlertKind::SpeedCamera:
            return QStringLiteral("camera");
        case AlertKind::School:
            return QStringLiteral("school");
    }
    return {};
}

QString AlertState::distance() const {
    if (!m_reading.alert || m_reading.alert->distance <= 0) return {};
    return Navigation::formatDistance(m_reading.alert->distance, m_reading.imperial);
}

QPoint AlertState::coordinate() const {
    return m_reading.alert ? QPoint(m_reading.alert->position.x, m_reading.alert->position.y) : QPoint();
}

int AlertState::limit() const {
    if (!m_reading.alert || m_reading.alert->kind != AlertKind::SpeedCamera) return 0;
    const double unit = m_reading.imperial ? SpokenDistance::metersPerMile / 1000 : 1;
    return static_cast<int>(std::lround(m_reading.alert->speed / unit));
}

QString AlertState::cameraNotice() const {
    const CameraRule rule = camera_rule(m_reading.country);
    if (rule == CameraRule::Allowed) return {};
    const Country *country = m_reading.country ? find_country(m_reading.country) : nullptr;
    if (!country && m_reading.hasPosition)
        return tr("There are none, because the map doesn't tell in which country you are");
    if (!country) return tr("There are none as long as it isn't known in which country you are");
    switch (rule) {
        case CameraRule::Forbidden:
            return tr("%1: there are none, because they are forbidden for drivers here")
                .arg(ShownText::isolated(country->localName()));
        case CameraRule::DangerZones:
            return tr("%1: there are none, because only danger zones may be shown here")
                .arg(ShownText::isolated(country->localName()));
        default:
            return tr("%1: there are none, because it isn't known whether they are allowed here")
                .arg(ShownText::isolated(country->localName()));
    }
}
