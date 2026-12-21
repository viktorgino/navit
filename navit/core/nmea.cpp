#include "core/nmea.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include <QDateTime>
#include <QTimeZone>

#include "core/logging.h"

namespace {
constexpr double kKmhPerKnot = 1.852;
constexpr int kMaxLength = 1024;       /**< NMEA allows 82, but some receivers don't care */
constexpr int kMaxSentences = 1 << 16; /**< Keep only this much without a position */

int checksum(QByteArrayView content) {
    int ret = 0;
    for (const char c : content) ret ^= static_cast<unsigned char>(c);
    return ret;
}

/** Get what is between "$" and "*", empty if the sentence is damaged */
QByteArrayView content_of(QByteArrayView line, bool ignore_checksum) {
    line = line.trimmed();
    if (line.size() > kMaxLength || !line.startsWith('$')) return {};
    line = line.sliced(1);
    const qsizetype star = line.lastIndexOf('*');
    if (star < 0) return ignore_checksum ? line : QByteArrayView{};
    const QByteArrayView content = line.first(star);
    bool ok = false;
    const int expected = line.sliced(star + 1).toByteArray().toInt(&ok, 16);
    if (!ignore_checksum && (!ok || expected != checksum(content))) {
        qCDebug(lcVehicle) << "Wrong checksum:" << line;
        return {};
    }
    return content;
}

QByteArray sentence_type(const QList<QByteArray> &fields) {
    /* two letters for the kind of the satellites, the rest is the type. "$P..." are proprietary */
    return fields[0].size() == 5 && !fields[0].startsWith('P') ? fields[0].sliced(2) : QByteArray{};
}

std::optional<double> to_number(const QByteArray &text) {
    bool ok = false;
    const double ret = text.toDouble(&ok);
    return ok && std::isfinite(ret) ? std::optional(ret) : std::nullopt;
}

/** @param text Degrees and minutes, for example 4807.038 */
std::optional<double> to_degrees(const QByteArray &text, const QByteArray &direction, char negative, double max) {
    const std::optional<double> number = to_number(text);
    if (!number || *number < 0 || direction.size() != 1) return {};
    const double degrees = std::floor(*number / 100), ret = degrees + (*number - degrees * 100) / 60;
    if (ret > max) return {};
    return direction[0] == negative ? -ret : ret;
}

/** @param fields Latitude, N or S, longitude, E or W */
std::optional<GeoCoord> to_coord(const QList<QByteArray> &fields, int first) {
    const std::optional<double> lat = to_degrees(fields[first], fields[first + 1], 'S', 90);
    const std::optional<double> lng = to_degrees(fields[first + 2], fields[first + 3], 'W', 180);
    return lat && lng ? std::optional(GeoCoord{*lat, *lng}) : std::nullopt;
}

QByteArray from_degrees(double degrees, int digits, const char *directions) {
    /* in units of the last digit, so that the minutes are never rounded to 60 */
    const qint64 units = std::llround(std::abs(degrees) * 60 * 10000);
    const qint64 minutes = units % (60 * 10000);
    return QByteArray::number(units / (60 * 10000)).rightJustified(digits, '0') +
           QByteArray::number(minutes / 10000).rightJustified(2, '0') + '.' +
           QByteArray::number(minutes % 10000).rightJustified(4, '0') + ',' + directions[degrees < 0];
}

QByteArray number(double value, int digits) {
    return std::isfinite(value) ? QByteArray::number(value, 'f', digits) : QByteArray{};
}

QByteArray sentence(const QByteArray &content) {
    return '$' + content + '*' + QByteArray::number(checksum(content), 16).toUpper().rightJustified(2, '0') + "\r\n";
}
}  // namespace

QByteArray NmeaParser::timeOf(QByteArrayView line) {
    const QList<QByteArray> fields = content_of(line, true).toByteArray().split(',');
    const QByteArray type = sentence_type(fields);
    if (fields.size() < 2 || (type != "GGA" && type != "RMC" && type != "ZDA")) return {};
    return fields[1];
}

bool NmeaParser::parse(QByteArrayView line) {
    const QByteArrayView content = content_of(line, m_ignoreChecksum);
    if (content.isEmpty()) return false;

    if (m_sentences.size() > kMaxSentences) m_sentences.clear();
    m_sentences += line.trimmed();
    m_sentences += "\r\n";

    VehicleFix &fix = m_current.fix;
    PositionDetails &details = m_current.details;
    const QList<QByteArray> fields = content.toByteArray().split(',');
    const QByteArray type = sentence_type(fields);

    if (type == "GGA" && fields.size() >= 10) {
        /* time, latitude, N/S, longitude, E/W, quality (0 = invalid), satellites, HDOP, altitude, "M", ... */
        const std::optional<GeoCoord> coord = to_coord(fields, 2);
        if (!coord || fields[6].toInt() <= 0) return hasNoPosition();
        if (!fields[7].isEmpty()) details.satsUsed = fields[7].toInt();
        details.hdop = to_number(fields[8]).value_or(NAN);
        details.altitude = to_number(fields[9]).value_or(NAN);
        return hasPosition(fields[1], *coord);
    }
    if (type == "RMC" && fields.size() >= 10) {
        /* time, A = valid, latitude, N/S, longitude, E/W, speed in knots, direction, ddmmyy, ... */
        const std::optional<GeoCoord> coord = to_coord(fields, 3);
        if (!coord || fields[2] != "A") return hasNoPosition();
        fix.speed = to_number(fields[7]).value_or(0) * kKmhPerKnot;
        /* there is none if the vehicle doesn't move, keep the last one */
        if (const std::optional<double> direction = to_number(fields[8])) fix.direction = *direction;
        if (fields[9].size() == 6) {
            const int year = fields[9].sliced(4, 2).toInt();
            m_date =
                QDate(year + (year < 80 ? 2000 : 1900), fields[9].sliced(2, 2).toInt(), fields[9].first(2).toInt());
        }
        const bool ret = hasPosition(fields[1], *coord);
        updateTimestamp();
        return ret;
    }
    if (type == "VTG" && fields.size() >= 8) {
        /* direction, "T", magnetic direction, "M", speed in knots, "N", speed in km/h, "K" */
        if (const std::optional<double> direction = to_number(fields[1])) fix.direction = *direction;
        if (const std::optional<double> speed = to_number(fields[7])) fix.speed = *speed;
    }
    else if (type == "GSA" && fields.size() >= 3) {
        /* A/M, 1 = no position, 2 = without altitude, 3 = with altitude, ... */
        if (const int mode = fields[2].toInt(); mode >= 1 && mode <= 3 && fix.valid) fix.fixType = mode - 1;
    }
    else if (type == "GSV" && fields.size() >= 4) {
        /* number of sentences, number of this one, satellites of this kind, ... */
        if (fields[2].toInt() == 1) {
            m_visible = (m_newVisible ? 0 : m_visible) + fields[3].toInt();
            m_newVisible = false;
        }
        if (fields[1] == fields[2]) details.satsVisible = m_visible;
    }
    else if (type == "ZDA" && fields.size() >= 5) {
        /* time, day, month, year, ... */
        m_date = QDate(fields[4].toInt(), fields[3].toInt(), fields[2].toInt());
        if (m_time == fields[1]) updateTimestamp();
    }
    return false;
}

bool NmeaParser::hasPosition(const QByteArray &time, const GeoCoord &coord) {
    const bool changed = !m_current.fix.valid || (!time.isEmpty() && time != m_time);
    m_current.fix.coord = coord;
    if (!m_current.fix.valid) m_current.fix.fixType = 2;
    m_current.fix.valid = true;
    if (changed) {
        /* the next RMC or ZDA sentence has the date, which only is different after midnight */
        const bool midnight = !m_time.isEmpty() && !time.isEmpty() && time < m_time && m_time.startsWith("23") &&
                              time.startsWith("00") && m_date.isValid();
        if (midnight) m_date = m_date.addDays(1);
        m_time = time;
        m_newVisible = true;
        updateTimestamp();
    }
    return changed;
}

bool NmeaParser::hasNoPosition() {
    if (!m_current.fix.valid) return false;
    m_current.fix.valid = false;
    m_current.fix.fixType = 0;
    return true;
}

void NmeaParser::updateTimestamp() {
    const QTime time = m_time.size() >= 6
                           ? QTime(m_time.first(2).toInt(), m_time.sliced(2, 2).toInt(), m_time.sliced(4, 2).toInt())
                           : QTime();
    m_current.fix.timestampSecs =
        time.isValid() && m_date.isValid() ? QDateTime(m_date, time, QTimeZone::UTC).toSecsSinceEpoch() : 0;
}

PositionRecord NmeaParser::take() {
    PositionRecord ret = m_current;
    ret.details.nmea = std::exchange(m_sentences, {});
    return ret;
}

QByteArray to_nmea(const PositionRecord &record) {
    const VehicleFix &fix = record.fix;
    const PositionDetails &details = record.details;
    const QDateTime time = fix.timestampSecs ? QDateTime::fromSecsSinceEpoch(fix.timestampSecs, QTimeZone::UTC)
                                             : QDateTime::currentDateTimeUtc();
    const QByteArray clock = time.toString(u"HHmmss").toLatin1();
    const QByteArray place = from_degrees(fix.coord.lat, 2, "NS") + ',' + from_degrees(fix.coord.lng, 3, "EW");
    const QByteArray sats =
        details.satsUsed >= 0 ? QByteArray::number(details.satsUsed).rightJustified(2, '0') : QByteArray{};

    return sentence(
               "GPGGA," + clock + ',' + place + ',' + (fix.valid ? '1' : '0') + ',' + sats + ',' +
               number(details.hdop, 1) + ',' + number(details.altitude, 1) + ",M,,M,,") +
           sentence(
               "GPRMC," + clock + ',' + (fix.valid ? 'A' : 'V') + ',' + place + ',' +
               number(fix.speed / kKmhPerKnot, 2) + ',' + number(fix.direction, 1) + ',' +
               time.toString(u"ddMMyy").toLatin1() + ",,,A");
}
