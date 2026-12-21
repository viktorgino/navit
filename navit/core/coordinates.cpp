/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "core/coordinates.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <numbers>

#include "core/logging.h"

using std::numbers::pi;

/** Garmin units per degree */
static constexpr double garmin_units = (1 << 24) / 360.0;

/** Offsets that are used to store the zone and the hemisphere together with a UTM coordinate */
static constexpr int utm_zone_offset = 1000000, utm_south_offset = -10000000;

/** Like a cast, but without undefined behaviour for values that don't fit */
static int to_int(double value) {
    if (std::isnan(value)) return 0;
    return static_cast<int>(std::clamp<double>(value, INT_MIN, INT_MAX));
}

void CoordRect::extend(Point2i p) {
    if (isEmpty()) {
        *this = at(p);
        return;
    }
    left = std::min(left, p.x);
    right = std::max(right, p.x);
    bottom = std::min(bottom, p.y);
    top = std::max(top, p.y);
}

#pragma region Projections

QPointF mercator_from_geo(const GeoCoord &geo) {
    return {geo.lng * earth_radius * pi / 180, std::log(std::tan(pi / 4 + geo.lat * pi / 360)) * earth_radius};
}

GeoCoord geo_from_mercator(QPointF mercator) {
    return {
        .lat = std::atan(std::exp(mercator.y() / earth_radius)) / pi * 360 - 90,
        .lng = mercator.x() / earth_radius / pi * 180,
    };
}

double mercator_scale(double y) { return std::cosh(y / earth_radius); }

/**
 * Equations from USGS Bulletin 1532.
 *
 * Author of the original version: Chuck Gantz, chuck.gantz@globalstar.com
 */
GeoCoord geo_from_utm(double easting, double northing, int zone, bool northern) {
    constexpr double k0 = 0.9996;
    constexpr double a = 6378137;
    constexpr double ecc = 0.00669438;
    constexpr double ecc_prime = ecc / (1 - ecc);

    const double e1 = (1 - std::sqrt(1 - ecc)) / (1 + std::sqrt(1 - ecc));
    const double x = easting - 500000.0;
    const double y = northern ? northing : northing - 10000000.0;

    const double m = y / k0;
    const double mu = m / (a * (1 - ecc / 4 - 3 * ecc * ecc / 64 - 5 * ecc * ecc * ecc / 256));
    const double phi = mu + (3 * e1 / 2 - 27 * e1 * e1 * e1 / 32) * std::sin(2 * mu) +
                       (21 * e1 * e1 / 16 - 55 * e1 * e1 * e1 * e1 / 32) * std::sin(4 * mu) +
                       (151 * e1 * e1 * e1 / 96) * std::sin(6 * mu);

    const double s = 1 - ecc * std::sin(phi) * std::sin(phi);
    const double n1 = a / std::sqrt(s);
    const double t1 = std::tan(phi) * std::tan(phi);
    const double c1 = ecc_prime * std::cos(phi) * std::cos(phi);
    const double r1 = a * (1 - ecc) / std::pow(s, 1.5);
    const double d = x / (n1 * k0);
    const double d2 = d * d;

    const double lat =
        phi - (n1 * std::tan(phi) / r1) *
                  (d2 / 2 - (5 + 3 * t1 + 10 * c1 - 4 * c1 * c1 - 9 * ecc_prime) * d2 * d2 / 24 +
                   (61 + 90 * t1 + 298 * c1 + 45 * t1 * t1 - 252 * ecc_prime - 3 * c1 * c1) * d2 * d2 * d2 / 720);
    const double lng = (d - (1 + 2 * t1 + c1) * d2 * d / 6 +
                        (5 - 2 * c1 + 28 * t1 - 3 * c1 * c1 + 8 * ecc_prime + 24 * t1 * t1) * d2 * d2 * d / 120) /
                       std::cos(phi);
    const double zone_center = (zone - 1) * 6 - 180 + 3;
    return {.lat = lat * 180 / pi, .lng = zone_center + lng * 180 / pi};
}

GeoCoord to_geo(projection pro, Point2i c) {
    switch (pro) {
        case projection_mg:
            return geo_from_mercator(QPointF(c.x, c.y));
        case projection_garmin:
            return {.lat = c.y / garmin_units, .lng = c.x / garmin_units};
        case projection_utm: {
            const bool northern = c.y >= 0;
            return geo_from_utm(
                c.x % utm_zone_offset, northern ? c.y : c.y - utm_south_offset, c.x / utm_zone_offset, northern);
        }
        default:
            return {};
    }
}

std::optional<Point2i> from_geo(projection pro, const GeoCoord &geo) {
    switch (pro) {
        case projection_mg: {
            const QPointF c = mercator_from_geo(geo);
            return Point2i{to_int(std::round(c.x())), to_int(std::round(c.y()))};
        }
        case projection_garmin:
            return Point2i{to_int(std::round(geo.lng * garmin_units)), to_int(std::round(geo.lat * garmin_units))};
        default:
            return std::nullopt;
    }
}

Point2i convert_projection(Point2i c, projection from, projection to) {
    if (from == to) return c;
    return from_geo(to, to_geo(from, c)).value_or(c);
}

CoordRect convert_area(const CoordRect &area, projection from, projection to) {
    if (from == to || area.isEmpty()) return area;
    CoordRect result = CoordRect::at(convert_projection({area.left, area.bottom}, from, to));
    for (const Point2i corner : {Point2i{area.left, area.top}, {area.right, area.bottom}, {area.right, area.top}})
        result.extend(convert_projection(corner, from, to));
    return result;
}

#pragma endregion
#pragma region Parser

namespace {
struct ProjectionName {
    projection pro;
    const char *name;
};
constexpr std::array projection_names = {
    ProjectionName{projection_none, ""},
    ProjectionName{projection_mg, "mg"},
    ProjectionName{projection_garmin, "garmin"},
    ProjectionName{projection_utm, "utm"},
};

/* The functions of the C library depend on the language of the user */
constexpr bool is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }
constexpr char to_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr int hex_digit(char c) {
    if (is_digit(c)) return c - '0';
    const char l = to_lower(c);
    return l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
}

/** Reads the parts of a text one after the other */
class Scanner {
    std::string_view m_text;
    size_t m_pos = 0;

    char at(size_t pos) const { return pos < m_text.size() ? m_text[pos] : '\0'; }
    size_t skipDigits(size_t pos) const {
        while (is_digit(at(pos))) pos++;
        return pos;
    }

   public:
    explicit Scanner(std::string_view text) : m_text(text) {}

    int position() const { return static_cast<int>(m_pos); }

    void skipSpace() {
        while (is_space(at(m_pos))) m_pos++;
    }

    std::optional<char> letter() {
        if (m_pos >= m_text.size()) return std::nullopt;
        return m_text[m_pos++];
    }

    bool skip(char c) {
        if (at(m_pos) != c || m_pos >= m_text.size()) return false;
        m_pos++;
        return true;
    }

    /** A decimal number like -12.5 */
    std::optional<double> number() {
        skipSpace();
        size_t pos = m_pos;
        if (at(pos) == '-' || at(pos) == '+') pos++;
        const size_t integer = pos;
        pos = skipDigits(pos);
        size_t digits = pos - integer;
        if (at(pos) == '.') {
            const size_t fraction = pos + 1;
            pos = skipDigits(fraction);
            digits += pos - fraction;
        }
        if (!digits) return std::nullopt;
        if (to_lower(at(pos)) == 'e') {
            size_t exponent = pos + 1;
            if (at(exponent) == '-' || at(exponent) == '+') exponent++;
            if (is_digit(at(exponent))) pos = skipDigits(exponent);
        }
        bool ok = false;
        const double ret = QByteArrayView(m_text.data() + m_pos, pos - m_pos).toDouble(&ok);
        if (!ok) return std::nullopt;
        m_pos = pos;
        return ret;
    }

    /** A decimal number or a hexadecimal one like -0x12 */
    std::optional<int> integer() {
        skipSpace();
        size_t pos = m_pos;
        const bool negative = at(pos) == '-';
        if (negative || at(pos) == '+') pos++;
        int base = 10;
        if (at(pos) == '0' && to_lower(at(pos + 1)) == 'x' && hex_digit(at(pos + 2)) >= 0) {
            base = 16;
            pos += 2;
        }
        long long value = 0;
        const size_t start = pos;
        for (int digit; (digit = hex_digit(at(pos))) >= 0 && digit < base; pos++)
            value = std::min(value * base + digit, 1LL << 32);
        if (pos == start) return std::nullopt;
        m_pos = pos;
        return static_cast<int>(negative ? -value : value);
    }
};

/** Position of a letter of the UTM grid, which has neither I nor O */
int utm_letter(char l) {
    l = to_lower(l);
    if (l < 'a' || l > 'z' || l == 'i' || l == 'o') return -1;
    return l - 'a' - (l > 'i') - (l > 'o');
}

/* The latitude bands go from C to X, the northern hemisphere starts with N */
constexpr int first_band = 2, first_northern_band = 12, last_band = 21;
}  // namespace

const char *projection_name(projection pro) {
    const auto it = std::ranges::find(projection_names, pro, &ProjectionName::pro);
    return it != projection_names.end() ? it->name : nullptr;
}

std::optional<MapCoord> projection_from_text(std::string_view name) {
    const auto it = std::ranges::find_if(projection_names, [&](const ProjectionName &p) { return p.name == name; });
    if (it != projection_names.end()) return MapCoord{{}, it->pro};

    const auto starts_with = [&](std::string_view prefix) {
        return name.size() >= prefix.size() && std::ranges::equal(name.substr(0, prefix.size()), prefix, {}, to_lower);
    };
    const bool square = starts_with("utmref");
    if (!square && !starts_with("utm")) return std::nullopt;
    Scanner scanner(name.substr(square ? 6 : 3));
    const std::optional<int> zone = scanner.integer();
    const std::optional<char> band_letter = scanner.letter();
    if (!zone || *zone < 1 || *zone > 60 || !band_letter) return std::nullopt;

    MapCoord ret{{*zone * utm_zone_offset, 0}, projection_utm};
    const int band = utm_letter(*band_letter);
    if (!square) {
        const char letter = to_lower(*band_letter);
        if (letter == 'n') return ret;
        if (letter != 's' && (band < first_band || band > last_band)) return std::nullopt;
        if (letter == 's' || band < first_northern_band) ret.point.y = utm_south_offset;
        return ret;
    }

    const std::optional<char> column = scanner.letter(), row = scanner.letter();
    if (band < first_band || band > last_band) {
        qCCritical(lcCore, "invalid zone field '%c'", *band_letter);
        return std::nullopt;
    }
    if (!column || !row || utm_letter(*column) < 0 || utm_letter(*row) < 0) return std::nullopt;
    /* the letters of the rows are repeated every 2000 km, so that the band is needed to know which one it is */
    const int base_row = static_cast<int>((band - first_northern_band) * 887.6 / 100);
    const int shifted_row = utm_letter(*row) - (*zone % 2 ? 0 : 5);
    ret.point.x += (utm_letter(*column) % 8 + 1) * 100000;
    ret.point.y = ((shifted_row - base_row + 100) % 20 + base_row) * 100000;
    return ret;
}

Point2i ParsedCoordinate::toMap(projection pro) const {
    if (map && map->pro == pro) return map->point;
    return from_geo(pro, geo).value_or(Point2i{});
}

std::optional<ParsedCoordinate> parse_coordinate(std::string_view text) {
    const auto position = [](size_t p) { return p == std::string_view::npos ? 0 : p; };
    const bool has_space = text.find(' ') != std::string_view::npos;
    const char separator = has_space ? ' ' : ',';

    size_t start = 0;
    MapCoord offset{{}, projection_none};
    if (const size_t colon = text.find(':'); colon < position(text.find(separator)) && colon != 0) {
        const std::string_view name = text.substr(0, colon);
        if (name != "geo") {
            const std::optional<MapCoord> pro = projection_from_text(name);
            if (!pro) {
                qCCritical(lcCore, "Unknown projection: %.*s", static_cast<int>(name.size()), name.data());
                return std::nullopt;
            }
            offset = *pro;
        }
        start = colon + 1;
    }
    const std::string_view rest = text.substr(start);
    Scanner scanner(rest);
    ParsedCoordinate ret;
    const auto finish = [&]() -> std::optional<ParsedCoordinate> {
        /* some of the conversions aren't defined for other values */
        if (!(std::abs(ret.geo.lat) <= 90 && std::abs(ret.geo.lng) <= 360)) return std::nullopt;
        ret.length = static_cast<int>(start) + scanner.position();
        return ret;
    };
    const auto finish_map = [&](MapCoord c) {
        ret.map = c;
        ret.geo = to_geo(c.pro, c.point);
        return finish();
    };

    if (!has_space) {
        const std::optional<double> lat = scanner.number();
        if (!lat || !scanner.skip(',')) return std::nullopt;
        const std::optional<double> lng = scanner.number();
        if (!lng) return std::nullopt;
        ret.geo = {.lat = *lat, .lng = *lng};
        return finish();
    }

    /* what follows the first space decides about the format */
    std::string_view second = rest.substr(std::min(rest.find(' '), rest.size()));
    second.remove_prefix(std::min(second.find_first_not_of(' '), second.size()));

    if (second.starts_with("0x") || second.starts_with("-0x")) {
        const std::optional<int> x = scanner.integer();
        const std::optional<int> y = x ? scanner.integer() : std::nullopt;
        if (!y) return std::nullopt;
        return finish_map({{*x, *y}, offset.pro == projection_none ? projection_mg : offset.pro});
    }

    const std::optional<double> first = scanner.number();
    if (!first) return std::nullopt;

    if (const char l = second.empty() ? '\0' : to_lower(second.front()); l == 'n' || l == 's') {
        if (offset.pro != projection_none) return std::nullopt;
        const auto hemisphere = [&]() {
            scanner.skipSpace();
            return to_lower(scanner.letter().value_or('\0'));
        };
        const char ns = hemisphere();
        const std::optional<double> lng = scanner.number();
        if (!lng) return std::nullopt;
        const char ew = hemisphere();
        if (!ew) return std::nullopt;
        /* DDMM.mm */
        const auto degrees = [](double value) {
            const double whole = std::floor(value / 100);
            return whole + (value - whole * 100) / 60;
        };
        ret.geo = {
            .lat = ns == 's' ? -degrees(*first) : degrees(*first), .lng = ew == 'w' ? -degrees(*lng) : degrees(*lng)};
        return finish();
    }

    const std::optional<double> y = scanner.number();
    if (!y) return std::nullopt;
    if (offset.pro == projection_utm)
        return finish_map({{to_int(*first + offset.point.x), to_int(*y + offset.point.y)}, projection_utm});
    ret.geo = {.lat = *y, .lng = *first};
    return finish();
}

#pragma endregion
#pragma region Formatting

static QString format_degrees(double degrees, coord_format format, int digits, char positive, char negative) {
    if (format == DEGREES_DECIMAL_ABSOLUTE) return QString::asprintf(digits == 2 ? "%.6f" : "%.7f", degrees);

    const char direction = degrees < 0 ? negative : positive;
    degrees = std::abs(degrees);
    const bool is_decimal =
        format != DEGREES_MINUTES && format != DEGREES_MINUTES_SECONDS && format != DEGREES_MINUTES_SECONDS_BRIEF;
    if (!is_decimal && !(degrees < 360)) return {}; /* also if it isn't a number */
    /* Round to the last digit first and split that, so that nothing is shown as 60 minutes or seconds */
    switch (format) {
        case DEGREES_MINUTES: {
            const long long units = std::llround(degrees * 600000); /* 1/10000 of a minute */
            return QString::asprintf(
                "%0*lld°%07.4f' %c", digits, units / 600000, (units % 600000) / 10000.0, direction);
        }
        case DEGREES_MINUTES_SECONDS: {
            const long long units = std::llround(degrees * 360000); /* 1/100 of a second */
            return QString::asprintf(
                "%0*lld°%02lld'%05.2f\" %c", digits, units / 360000, units / 6000 % 60, (units % 6000) / 100.0,
                direction);
        }
        case DEGREES_MINUTES_SECONDS_BRIEF: {
            const long long units = std::llround(degrees * 3600);
            return QString::asprintf("%lld°%lld'%lld\"%c", units / 3600, units / 60 % 60, units % 60, direction);
        }
        default:
            return QString::asprintf(digits == 2 ? "%.6f°%c" : "%.7f°%c", degrees, direction);
    }
}

QString format_latitude(double degrees, coord_format format) { return format_degrees(degrees, format, 2, 'N', 'S'); }

QString format_longitude(double degrees, coord_format format) { return format_degrees(degrees, format, 3, 'E', 'W'); }

#pragma endregion
