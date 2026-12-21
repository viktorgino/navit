#include "core/position_vehicle.h"

#include <algorithm>

#include <QDateTime>
#include <QTimeZone>

#include "core/logging.h"

PositionVehicle::PositionVehicle(int maxRetryInterval)
    : m_maxRetryInterval(maxRetryInterval > 0 ? maxRetryInterval : 30) {
    m_record.fix.fixType = 0;
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(kPositionTimeout);
    m_retry.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, &PositionVehicle::setInvalid);
    connect(&m_retry, &QTimer::timeout, this, [this] { open(); });
    QMetaObject::invokeMethod(this, [this] { open(); }, Qt::QueuedConnection);
}

int PositionVehicle::set_attr(struct attr *) { return 0; }

coord_geo PositionVehicle::getPosition() {
    return {static_cast<navit_float>(m_record.fix.coord.lng), static_cast<navit_float>(m_record.fix.coord.lat)};
}

QString PositionVehicle::getIso8601Time() {
    if (!m_record.fix.timestampSecs) return {};
    return QDateTime::fromSecsSinceEpoch(m_record.fix.timestampSecs, QTimeZone::UTC).toString(Qt::ISODate);
}

void PositionVehicle::setPosition(const PositionRecord &record) {
    const bool changed = m_record.fix.valid != record.fix.valid;
    m_record = record;
    if (record.fix.valid)
        m_timeout.start();
    else
        m_timeout.stop();
    m_retryInterval = 1;
    if (changed) emit positionValidChanged(record.fix.valid);
    emit positionChanged(getPosition());
}

void PositionVehicle::setInvalid() {
    if (!m_record.fix.valid) return;
    qCInfo(lcVehicle) << "The position isn't known any more";
    PositionRecord record = m_record;
    record.fix.valid = false;
    record.fix.fixType = 0;
    record.details.nmea.clear();
    setPosition(record);
}

void PositionVehicle::retry() {
    if (m_retry.isActive()) return;
    qCInfo(lcVehicle) << "Trying again in" << m_retryInterval << "s";
    m_retry.start(m_retryInterval * 1000);
    m_retryInterval = std::min(m_retryInterval * 2, m_maxRetryInterval);
}
