#include "core/track_file.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimeZone>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include "config_loader_navit.h"
#include "core/logging.h"
#include "core/nmea.h"

namespace {
constexpr const char *kGpx = "http://www.topografix.com/GPX/1/1";
constexpr const char *kNavit = "http://www.navit-project.org/schema/navit";
constexpr const char *kTrailer = "</trkseg></trk></gpx>\n";
constexpr double kKmhPerMps = 3.6;
constexpr double kEarthRadius = 6371000;

double radians(double degrees) { return degrees * std::numbers::pi / 180; }

/** Distance in meters and direction in degrees between places that are close to each other */
std::pair<double, double> way_between(const GeoCoord &a, const GeoCoord &b) {
    const double north = radians(b.lat - a.lat) * kEarthRadius;
    const double east = radians(std::remainder(b.lng - a.lng, 360)) * std::cos(radians(a.lat)) * kEarthRadius;
    const double direction = std::atan2(east, north) * 180 / std::numbers::pi;
    return {std::hypot(north, east), direction < 0 ? direction + 360 : direction};
}

std::vector<PositionRecord> read_nmea(const QByteArray &data, bool ignore_checksum) {
    std::vector<PositionRecord> ret;
    NmeaParser parser(ignore_checksum);
    QByteArray time;
    bool changed = false;
    const auto finish = [&] {
        if (changed) ret.push_back(parser.take());
        changed = false;
    };
    for (const QByteArray &line : data.split('\n')) {
        /* a position is known when the sentences for the next one begin */
        const QByteArray next = NmeaParser::timeOf(line);
        if (!next.isEmpty() && next != time) {
            finish();
            time = next;
        }
        if (parser.parse(line)) changed = true;
    }
    finish();
    return ret;
}

std::vector<PositionRecord> read_gpx(const QByteArray &data, QString *error) {
    std::vector<PositionRecord> ret;
    QXmlStreamReader xml(data);
    const auto to_number = [&](const QString &text) {
        bool ok = false;
        const double number = text.trimmed().toDouble(&ok);
        return ok ? number : NAN;
    };
    const auto read_point = [&] {
        PositionRecord record{.fix = {.hasDirection = false}};
        record.fix.coord = {
            to_number(xml.attributes().value("lat").toString()), to_number(xml.attributes().value("lon").toString())};
        record.fix.valid = std::abs(record.fix.coord.lat) <= 90 && std::abs(record.fix.coord.lng) <= 180;
        double speed = NAN, direction = NAN;
        while (!xml.atEnd() && !(xml.readNext() == QXmlStreamReader::EndElement && xml.name() == u"trkpt")) {
            if (!xml.isStartElement()) continue;
            const QStringView name = xml.name();
            if (name == u"time")
                record.fix.timestampSecs =
                    std::max<qint64>(0, QDateTime::fromString(xml.readElementText(), Qt::ISODate).toSecsSinceEpoch());
            else if (name == u"speed")
                speed = to_number(xml.readElementText()) * kKmhPerMps;
            else if (name == u"course")
                direction = to_number(xml.readElementText());
            else if (name == u"ele")
                record.details.altitude = to_number(xml.readElementText());
            else if (name == u"hdop")
                record.details.hdop = to_number(xml.readElementText());
            else if (name == u"sat")
                record.details.satsUsed = xml.readElementText().toInt();
            else if (name == u"radius")
                record.details.radius = to_number(xml.readElementText());
        }
        if (xml.hasError() || !record.fix.valid) return;

        if (!ret.empty() && (std::isnan(speed) || std::isnan(direction))) {
            const VehicleFix &last = ret.back().fix;
            const auto [distance, way] = way_between(last.coord, record.fix.coord);
            const qint64 seconds = record.fix.timestampSecs - last.timestampSecs;
            if (std::isnan(speed) && seconds > 0) speed = distance / double(seconds) * kKmhPerMps;
            if (std::isnan(direction) && (distance > 1 || last.hasDirection))
                direction = distance > 1 ? way : last.direction;
        }
        record.fix.speed = std::isnan(speed) ? 0 : speed;
        record.fix.setDirection(std::isnan(direction) ? std::nullopt : std::optional(direction));
        ret.push_back(record);
    };
    while (!xml.atEnd()) {
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"trkpt") read_point();
    }
    if (xml.hasError() && error) *error = QString("%1 in line %2").arg(xml.errorString()).arg(xml.lineNumber());
    return ret;
}
}  // namespace

std::vector<PositionRecord> read_track(QIODevice &file, bool ignoreChecksum, QString *error) {
    const QByteArray data = file.readAll();
    const bool xml = data.trimmed().startsWith('<') || data.startsWith("\xef\xbb\xbf<");
    std::vector<PositionRecord> ret = xml ? read_gpx(data, error) : read_nmea(data, ignoreChecksum);
    if (ret.empty() && error && error->isEmpty()) *error = "it has no positions";
    return ret;
}

std::unique_ptr<TrackLog> TrackLog::create(const NavitLogConfig &config) {
    if (!config.enabled) return nullptr;
    const QString type = config.type.toLower();
    if ((type != "gpx" && type != "nmea") || config.data.isEmpty()) {
        qCWarning(lcVehicle) << "Can't record a track of the type" << config.type << "in" << config.data
                             << ", supported are gpx and nmea";
        return nullptr;
    }
    return std::unique_ptr<TrackLog>(new TrackLog(type == "gpx" ? Format::Gpx : Format::Nmea, config));
}

TrackLog::TrackLog(Format format, const NavitLogConfig &config)
    : m_format(format),
      m_pattern(config.data),
      m_attributes(config.attr_types.split(',', Qt::SkipEmptyParts)),
      m_flushSize(std::max(0, config.flush_size)),
      m_flushTime(std::max(0, config.flush_time)) {}

TrackLog::~TrackLog() {
    m_timer.stop();
    flush();
}

QString TrackLog::expandPattern(const QString &pattern, const QDateTime &time, bool *numbered) {
    QString ret;
    bool has_number = false;
    for (qsizetype i = 0; i < pattern.size(); i++) {
        if (pattern[i] != '%' || i + 1 == pattern.size()) {
            ret += pattern[i];
            continue;
        }
        switch (const char16_t code = pattern[++i].unicode()) {
            case 'Y':
                ret += time.toString(u"yyyy");
                break;
            case 'y':
                ret += time.toString(u"yy");
                break;
            case 'm':
                ret += time.toString(u"MM");
                break;
            case 'd':
                ret += time.toString(u"dd");
                break;
            case 'H':
                ret += time.toString(u"HH");
                break;
            case 'M':
                ret += time.toString(u"mm");
                break;
            case 'S':
                ret += time.toString(u"ss");
                break;
            case 'j':
                ret += QString::number(time.date().dayOfYear()).rightJustified(3, '0');
                break;
            case '%':
                if (i + 1 == pattern.size() || pattern[i + 1] != 'i') {
                    ret += '%';
                    break;
                }
                i++;
                [[fallthrough]];
            case 'i':
                /* only one can be replaced */
                if (!has_number) ret += "%i";
                has_number = true;
                break;
            default:
                ret += '%';
                ret += QChar(code);
        }
    }
    if (numbered) *numbered = has_number;
    return ret;
}

bool TrackLog::has(const char *attribute) const {
    return m_attributes.isEmpty() ||
           std::ranges::any_of(m_attributes, [&](const QString &a) { return a.trimmed() == QLatin1String(attribute); });
}

void TrackLog::add(const PositionRecord &record, const QString &profile) {
    if (!record.fix.valid || record.fix.fixType == 0) {
        m_newSegment = true;
        return;
    }
    if (m_failed) return;

    const bool first = m_buffer.isEmpty();
    if (m_format == Format::Gpx) {
        /* the first one is part of the header */
        if (m_newSegment && (m_file.isOpen() || !first)) m_buffer += "</trkseg><trkseg>\n";
        m_buffer += toGpx(record, profile);
    }
    else {
        m_buffer += record.details.nmea.isEmpty() ? to_nmea(record) : record.details.nmea;
    }
    m_newSegment = false;

    if (m_buffer.size() > m_flushSize)
        flush();
    else if (first && m_flushTime > 0)
        m_timer.start(m_flushTime * 1000, false);
}

QByteArray TrackLog::toGpx(const PositionRecord &record, const QString &profile) const {
    const VehicleFix &fix = record.fix;
    const PositionDetails &details = record.details;
    QByteArray ret;
    QXmlStreamWriter xml(&ret);
    xml.setAutoFormatting(false);
    const auto write = [&](const char *attribute, const char *name, double value, int digits) {
        if (std::isfinite(value) && has(attribute))
            xml.writeTextElement(QLatin1String(name), QString::number(value, 'f', digits));
    };

    /* the elements have to be in this order. The namespaces are declared by the header. */
    xml.writeStartElement("trkpt");
    xml.writeAttribute("lat", QString::number(fix.coord.lat, 'f', 7));
    xml.writeAttribute("lon", QString::number(fix.coord.lng, 'f', 7));
    write("position_height", "ele", details.altitude, 1);
    if (has("position_time_iso8601")) {
        const QDateTime time = fix.timestampSecs ? QDateTime::fromSecsSinceEpoch(fix.timestampSecs, QTimeZone::UTC)
                                                 : QDateTime::currentDateTimeUtc();
        xml.writeTextElement("time", time.toString(Qt::ISODate));
    }
    if (has("position_fix_type")) xml.writeTextElement("fix", fix.fixType >= 2 ? "3d" : "2d");
    if (details.satsUsed >= 0) write("position_sats_used", "sat", details.satsUsed, 0);
    write("position_hdop", "hdop", details.hdop, 1);

    const bool radius = std::isfinite(details.radius) && has("position_radius");
    const bool with_profile = !profile.isEmpty() && has("profilename");
    const bool direction = has("position_direction"), speed = has("position_speed");
    if (radius || with_profile || direction || speed) {
        xml.writeStartElement("extensions");
        if (direction && fix.hasDirection) xml.writeTextElement("navit:course", QString::number(fix.direction, 'f', 1));
        if (speed) xml.writeTextElement("navit:speed", QString::number(fix.speed / kKmhPerMps, 'f', 2));
        if (with_profile) xml.writeTextElement("navit:profilename", profile);
        if (radius) xml.writeTextElement("navit:radius", QString::number(details.radius, 'f', 2));
        xml.writeEndElement();
    }
    xml.writeEndElement();
    return ret + '\n';
}

bool TrackLog::open() {
    bool numbered = false;
    m_name = expandPattern(m_pattern, QDateTime::currentDateTime(), &numbered);
    QString path = m_name;
    if (QDir::isRelativePath(path)) {
        QString folder = qEnvironmentVariable("NAVIT_USER_DATADIR");
        if (folder.isEmpty()) folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        path = QDir(folder).filePath(path);
    }
    QDir().mkpath(QFileInfo(path).path());

    if (numbered) {
        const QString pattern = path;
        for (int i = 0; i == 0 || QFileInfo::exists(path); i++)
            path = QString(pattern).replace("%i", QString::number(i));
    }
    /* a new part can only be added to a file that was finished by this class */
    qint64 end = 0;
    const QFileInfo info(path);
    for (int i = 1;; i++) {
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::ReadWrite)) {
            qCWarning(lcVehicle) << "Can't record the track in" << path << ":" << m_file.errorString();
            m_failed = true;
            return false;
        }
        end = m_file.size();
        if (m_format == Format::Nmea || end == 0) break;
        const qint64 trailer = qint64(qstrlen(kTrailer));
        if (end > trailer && m_file.seek(end - trailer) && m_file.readAll() == kTrailer) {
            end -= trailer;
            break;
        }
        m_file.close();
        path = info.dir().filePath(QString("%1-%2.%3").arg(info.completeBaseName()).arg(i).arg(info.suffix()));
    }
    m_file.seek(end);

    if (m_format == Format::Gpx) {
        QByteArray header;
        if (end > 0) {
            header = "</trkseg><trkseg>\n";
        }
        else {
            QXmlStreamWriter xml(&header);
            xml.writeStartDocument();
            xml.writeStartElement("gpx");
            xml.writeAttribute("version", "1.1");
            xml.writeAttribute("creator", "Navit http://www.navit-project.org");
            xml.writeAttribute("xmlns", kGpx);
            xml.writeAttribute("xmlns:navit", kNavit);
            xml.writeStartElement("trk");
            xml.writeStartElement("trkseg");
            xml.writeCharacters("\n"); /* also ends the start tag */
        }
        m_buffer.prepend(header);
    }
    qCInfo(lcVehicle) << "Recording the track in" << path;
    return true;
}

void TrackLog::flush() {
    if (m_buffer.isEmpty() || m_failed) return;
    if (m_file.isOpen() && m_name != expandPattern(m_pattern, QDateTime::currentDateTime())) m_file.close();
    if (!m_file.isOpen() && !open()) {
        m_buffer.clear();
        return;
    }
    const qint64 end = m_file.pos() + m_buffer.size();
    /* it is replaced by the next part */
    if (m_format == Format::Gpx) m_buffer += kTrailer;
    if (m_file.write(m_buffer) != m_buffer.size() || !m_file.flush())
        qCWarning(lcVehicle) << "Can't record the track in" << m_file.fileName() << ":" << m_file.errorString();
    m_file.seek(end);
    m_buffer.clear();
}
