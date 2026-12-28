#include "vehicle_qt.h"

#include <cmath>

#include <QCoreApplication>
#include <QDateTime>
#include <QUrl>
#include <QUrlQuery>

#include "config_loader_navit.h"
#include "core/logging.h"

namespace {
constexpr double kKmhPerMps = 3.6;
constexpr int kInterval = 1000; /**< in milliseconds */
constexpr int kMaxAge = 20;     /**< in seconds, some sources begin with the position of the last time */
}  // namespace

std::unique_ptr<NavitVehiclePlugin> VehicleQtFactory::instantiate(NavitInterface *, const NavitVehicleConfig &config) {
    return std::make_unique<VehicleQt>(config);
}

void QtPositionSource::open() {
    setParent(QCoreApplication::instance());

    QString name = m_name.section('?', 0, 0);
    if (name.startsWith("//")) name.remove(0, 2);
    QVariantMap parameters;
    const QList<std::pair<QString, QString>> items = QUrlQuery(m_name.section('?', 1)).queryItems(QUrl::FullyDecoded);
    for (const auto &[key, value] : items) parameters[key] = value;

    if (name.isEmpty())
        m_positions = QGeoPositionInfoSource::createDefaultSource(parameters, this);
    else
        m_positions = QGeoPositionInfoSource::createSource(name, parameters, this);
    if (!m_positions) {
        emit failed(QString("there is no source \"%1\", available are \"%2\"")
                        .arg(name, QGeoPositionInfoSource::availableSources().join("\", \"")));
        return;
    }
    qCInfo(lcVehicle) << "Using the position from" << m_positions->sourceName();
    connect(m_positions, &QGeoPositionInfoSource::positionUpdated, this, &QtPositionSource::positionUpdated);
    connect(m_positions, &QGeoPositionInfoSource::errorOccurred, this, [this](QGeoPositionInfoSource::Error error) {
        if (error == QGeoPositionInfoSource::AccessError)
            emit failed("Navit isn't allowed to get the position");
        else if (error == QGeoPositionInfoSource::ClosedError)
            emit failed("the connection was closed");
        else if (error == QGeoPositionInfoSource::UnknownSourceError)
            emit failed("unknown error");
    });
    m_positions->setUpdateInterval(kInterval);
    m_positions->startUpdates();

    m_satellites = QGeoSatelliteInfoSource::createSource(m_positions->sourceName(), parameters, this);
    if (!m_satellites) return;
    connect(
        m_satellites, &QGeoSatelliteInfoSource::satellitesInViewUpdated, this,
        [this](const QList<QGeoSatelliteInfo> &satellites) { emit satellitesVisible(int(satellites.size())); });
    connect(
        m_satellites, &QGeoSatelliteInfoSource::satellitesInUseUpdated, this,
        [this](const QList<QGeoSatelliteInfo> &satellites) { emit satellitesUsed(int(satellites.size())); });
    m_satellites->setUpdateInterval(kInterval);
    m_satellites->startUpdates();
}

VehicleQt::VehicleQt(const NavitVehicleConfig &config)
    : PositionVehicle(config.retry_interval), m_name(config.source.section(':', 1)) {}

VehicleQt::~VehicleQt() { close(); }

void VehicleQt::open() {
    close();
    m_source = new QtPositionSource(m_name);
    connect(m_source, &QtPositionSource::positionUpdated, this, &VehicleQt::update, Qt::QueuedConnection);
    connect(
        m_source, &QtPositionSource::satellitesVisible, this,
        [this](int count) { m_record.details.satsVisible = count; }, Qt::QueuedConnection);
    connect(
        m_source, &QtPositionSource::satellitesUsed, this, [this](int count) { m_record.details.satsUsed = count; },
        Qt::QueuedConnection);
    connect(
        m_source, &QtPositionSource::failed, this,
        [this](const QString &reason) {
            qCWarning(lcVehicle) << "Can't get the position from Qt:" << reason;
            close();
            setInvalid();
            retry();
        },
        Qt::QueuedConnection);
    m_source->moveToThread(QCoreApplication::instance()->thread());
    QMetaObject::invokeMethod(m_source, &QtPositionSource::open, Qt::QueuedConnection);
}

void VehicleQt::close() {
    if (!m_source) return;
    m_source->disconnect(this);
    m_source->deleteLater();
    m_source = nullptr;
}

void VehicleQt::update(const QGeoPositionInfo &info) {
    const QGeoCoordinate place = info.coordinate();
    const QDateTime time = info.timestamp().toUTC();
    if (place.isValid() && time.isValid() && time.secsTo(QDateTime::currentDateTimeUtc()) > kMaxAge) {
        qCDebug(lcVehicle) << "Ignoring an old position:" << info;
        return;
    }
    const auto attribute = [&info](QGeoPositionInfo::Attribute type, double missing) {
        return info.hasAttribute(type) ? info.attribute(type) : missing;
    };
    VehicleFix &fix = m_record.fix;
    PositionDetails &details = m_record.details;
    fix.valid = place.isValid();
    fix.fixType = !fix.valid ? 0 : place.type() == QGeoCoordinate::Coordinate3D ? 2 : 1;
    if (fix.valid) {
        fix.coord = {place.latitude(), place.longitude()};
        fix.speed = attribute(QGeoPositionInfo::GroundSpeed, 0) * kKmhPerMps;
        const double direction = attribute(QGeoPositionInfo::Direction, NAN);
        fix.setDirection(std::isnan(direction) ? std::nullopt : std::optional(direction));
        details.altitude = place.altitude();
        details.radius = attribute(QGeoPositionInfo::HorizontalAccuracy, NAN);
    }
    fix.timestampSecs = time.isValid() ? time.toSecsSinceEpoch() : 0;
    setPosition(m_record);
}
