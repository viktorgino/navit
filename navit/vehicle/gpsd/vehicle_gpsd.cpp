#include "vehicle_gpsd.h"

#include <algorithm>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include "config_loader_navit.h"
#include "core/logging.h"

namespace {
constexpr int kDefaultPort = 2947;
constexpr int kMaxLine = 1 << 16; /**< The protocol allows 10240 */
constexpr int kMaxNmea = 1 << 16;
constexpr double kKmhPerMps = 3.6;
}  // namespace

std::unique_ptr<NavitVehiclePlugin> VehicleGpsdFactory::instantiate(
    NavitInterface *, const NavitVehicleConfig &config) {
    return std::make_unique<VehicleGpsd>(config);
}

VehicleGpsd::VehicleGpsd(const NavitVehicleConfig &config)
    : PositionVehicle(config.retry_interval), m_source(config.source), m_nmea(config.gpsd_query.contains('r')) {}

VehicleGpsd::~VehicleGpsd() { close(); }

void VehicleGpsd::open() {
    close();
    m_record = {};
    m_socket = std::make_unique<QTcpSocket>();
    connect(m_socket.get(), &QTcpSocket::readyRead, this, &VehicleGpsd::read);
    connect(m_socket.get(), &QTcpSocket::connected, this, [this] {
        qCInfo(lcVehicle) << "Connected to" << m_source;
        m_socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        const QJsonObject watch{{"enable", true}, {"json", true}, {"nmea", m_nmea}};
        m_socket->write("?WATCH=" + QJsonDocument(watch).toJson(QJsonDocument::Compact) + ";\n");
    });
    connect(m_socket.get(), &QTcpSocket::errorOccurred, this, [this] {
        qCWarning(lcVehicle) << "No connection to" << m_source << ":" << m_socket->errorString()
                             << ". Is gpsd running?";
        close();
        setInvalid();
        retry();
    });
    const QUrl url(m_source);
    m_socket->connectToHost(url.host().isEmpty() ? QString("localhost") : url.host(), quint16(url.port(kDefaultPort)));
}

void VehicleGpsd::close() {
    m_buffer.clear();
    if (!m_socket) return;
    m_socket->disconnect(this);
    /* this could be called by one of its signals */
    m_socket.release()->deleteLater();
}

void VehicleGpsd::read() {
    m_buffer += m_socket->readAll();
    qsizetype start = 0;
    for (qsizetype end; (end = m_buffer.indexOf('\n', start)) >= 0; start = end + 1) {
        const QByteArray line = m_buffer.sliced(start, end - start).trimmed();
        if (line.startsWith('$')) {
            QByteArray &nmea = m_record.details.nmea;
            if (nmea.size() > kMaxNmea) nmea.clear();
            nmea += line + "\r\n";
            continue;
        }
        QJsonParseError error;
        const QJsonDocument report = QJsonDocument::fromJson(line, &error);
        if (report.isObject())
            readReport(report.object());
        else if (!line.isEmpty())
            qCDebug(lcVehicle) << "gpsd sent something unknown:" << error.errorString() << line;
    }
    m_buffer.remove(0, start);
    if (m_buffer.size() > kMaxLine) {
        qCWarning(lcVehicle) << m_source << "isn't gpsd";
        m_buffer.clear();
    }
}

void VehicleGpsd::readReport(const QJsonObject &report) {
    const QString type = report["class"].toString();
    if (type == "TPV") {
        readPosition(report);
    }
    else if (type == "SKY") {
        readSatellites(report);
    }
    else if (type == "VERSION") {
        qCInfo(lcVehicle) << "The version of gpsd is" << report["release"].toString();
    }
    else if (type == "DEVICES" && report["devices"].toArray().isEmpty()) {
        qCWarning(lcVehicle) << "gpsd doesn't have a GPS receiver";
    }
    else if (type == "ERROR") {
        qCWarning(lcVehicle) << "gpsd reports an error:" << report["message"].toString();
    }
}

void VehicleGpsd::readPosition(const QJsonObject &report) {
    VehicleFix &fix = m_record.fix;
    PositionDetails &details = m_record.details;
    const int mode = report["mode"].toInt(); /* 2 = without altitude, 3 = with altitude */

    fix.valid = mode >= 2 && report["lat"].isDouble() && report["lon"].isDouble();
    fix.fixType = fix.valid ? mode - 1 : 0;
    if (fix.valid) {
        fix.coord = {report["lat"].toDouble(), report["lon"].toDouble()};
        fix.speed = report["speed"].toDouble() * kKmhPerMps;
        /* there is none if the vehicle doesn't move, keep the last one */
        fix.direction = report["track"].toDouble(fix.direction);
        /* "alt" is from versions before 3.20 */
        details.altitude = report["altMSL"].toDouble(report["alt"].toDouble(NAN));
        details.radius = report["eph"].toDouble(std::max(report["epx"].toDouble(NAN), report["epy"].toDouble(NAN)));
    }
    const QDateTime time = QDateTime::fromString(report["time"].toString(), Qt::ISODateWithMs);
    fix.timestampSecs = time.isValid() ? time.toSecsSinceEpoch() : 0;

    setPosition(m_record);
    details.nmea.clear();
}

void VehicleGpsd::readSatellites(const QJsonObject &report) {
    PositionDetails &details = m_record.details;
    details.hdop = report["hdop"].toDouble(details.hdop);
    if (!report["satellites"].isArray()) return;
    const QJsonArray satellites = report["satellites"].toArray();
    details.satsVisible = int(satellites.size());
    details.satsUsed = int(std::ranges::count_if(
        satellites, [](const QJsonValue &satellite) { return satellite.toObject()["used"].toBool(); }));
}
