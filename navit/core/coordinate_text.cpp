#include "core/coordinate_text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <utility>
#include <vector>

#include <QRegularExpression>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>

#include "core/coordinates.h"
#include "core/place_details.h"

#pragma region Coordinates

namespace {

/** Longer texts aren't a coordinate, links can be longer */
constexpr qsizetype max_coordinate_length = 200;
constexpr qsizetype max_link_length = 4'000;
constexpr int max_name_length = 120;
/** Both numbers with degrees, minutes, seconds, their signs, letters and names, and what separates them */
constexpr std::size_t max_tokens = 24;
/** More digits than anybody has, so that a number is always finite */
constexpr int max_digits = 20;

struct Token {
    enum class Type { Number, Degree, Minute, Second, North, South, East, West, Latitude, Longitude, Separator };
    Type type;
    /* only of a number */
    double value = 0;
    bool negative = false;
    bool has_sign = false;
    bool has_fraction = false;
};
using Type = Token::Type;

bool isDigit(QChar c) { return c.digitValue() >= 0; }

/** Takes a text apart. All of it has to be something that belongs to a coordinate. */
class Lexer {
   public:
    Lexer(QStringView text, bool o_is_east) : m_text(text), m_o_is_east(o_is_east) {
        /* with a point in the numbers, a comma is only between them */
        for (qsizetype i = 1; i + 1 < text.size(); i++)
            m_has_point |= text[i] == u'.' && isDigit(text[i - 1]) && isDigit(text[i + 1]);
    }

    /** @return Nothing if there is anything else in the text */
    std::optional<std::vector<Token>> read() {
        std::vector<Token> ret;
        while (m_pos < m_text.size()) {
            if (ret.size() == max_tokens) return std::nullopt;
            const QChar c = m_text[m_pos];
            if (c.isSpace() || QStringView(u"()[]{}:=").contains(c)) {
                m_pos++;
            }
            else if (isDigit(c) || isSign(c)) {
                const bool after_separator = ret.empty() || ret.back().type != Type::Number;
                const std::optional<Token> number = this->number(after_separator);
                if (!number) return std::nullopt;
                ret.push_back(*number);
            }
            else if (const std::optional<Type> type = c.isLetter() ? word() : mark()) {
                /* two signs for minutes instead of the one for seconds */
                if (type == Type::Minute && !ret.empty() && ret.back().type == Type::Minute)
                    ret.back().type = Type::Second;
                else if (type != Type::Separator || !ret.empty())
                    ret.push_back({.type = *type});
            }
            else if (c == u'.' && m_pos + 1 == m_text.size()) {
                break;
            }
            else {
                return std::nullopt;
            }
        }
        while (!ret.empty() && ret.back().type == Type::Separator) ret.pop_back();
        return ret;
    }

   private:
    QStringView m_text;
    qsizetype m_pos = 0;
    bool m_o_is_east;
    bool m_has_point = false;

    static bool isSign(QChar c) { return c == u'-' || c == u'+' || c == QChar(0x2212) || c == QChar(0x2013); }
    bool isDigitAt(qsizetype pos) const { return pos < m_text.size() && isDigit(m_text[pos]); }

    std::optional<Token> number(bool after_separator) {
        Token ret{.type = Type::Number};
        if (isSign(m_text[m_pos])) {
            ret.has_sign = true;
            ret.negative = m_text[m_pos] != u'+';
            m_pos++;
            /* "51.48 - 3.18": nobody knows whether this is a minus */
            while (after_separator && m_pos < m_text.size() && m_text[m_pos].isSpace()) m_pos++;
        }
        if (!isDigitAt(m_pos)) return std::nullopt;
        QByteArray digits;
        const auto readDigits = [&] {
            for (; isDigitAt(m_pos); m_pos++) digits += static_cast<char>('0' + m_text[m_pos].digitValue());
        };
        readDigits();
        if (isDigitAt(m_pos + 1) && (m_text[m_pos] == u'.' || (m_text[m_pos] == u',' && !m_has_point))) {
            m_pos++;
            digits += '.';
            ret.has_fraction = true;
            readDigits();
        }
        if (digits.size() > max_digits) return std::nullopt;
        ret.value = digits.toDouble();
        return ret;
    }

    std::optional<Type> word() {
        const qsizetype start = m_pos;
        while (m_pos < m_text.size() && m_text[m_pos].isLetter() && m_text[m_pos] != QChar(0x00BA)) m_pos++;
        const QStringView word = m_text.sliced(start, m_pos - start);
        const auto is = [&](std::initializer_list<QStringView> words) {
            return std::ranges::any_of(
                words, [&](QStringView other) { return !word.compare(other, Qt::CaseInsensitive); });
        };
        if (word.isEmpty()) { /* the sign for "number", which is often taken for the one for degrees */
            m_pos++;
            return Type::Degree;
        }
        if (is({u"n", u"north"})) return Type::North;
        if (is({u"s", u"south"})) return Type::South;
        if (is({u"e", u"east"}) || (m_o_is_east && is({u"o", u"ost"}))) return Type::East;
        if (is({u"w", u"west"})) return Type::West;
        if (is({u"lat", u"latitude"})) return Type::Latitude;
        if (is({u"lon", u"lng", u"long", u"longitude"})) return Type::Longitude;
        if (is({u"deg", u"degrees"})) return Type::Degree;
        return std::nullopt;
    }

    std::optional<Type> mark() {
        const char16_t c = m_text[m_pos].unicode();
        const std::optional<Type> ret = [&]() -> std::optional<Type> {
            switch (c) {
                case u',':
                case u';':
                case u'/':
                case u'|':
                    return Type::Separator;
                case 0x00B0: /* degrees */
                case 0x02DA: /* a ring */
                    return Type::Degree;
                case u'\'':
                case u'`':
                case 0x00B4: /* accent */
                case 0x2018: /* quotes */
                case 0x2019:
                case 0x2032: /* minutes */
                    return Type::Minute;
                case u'"':
                case 0x201C: /* quotes */
                case 0x201D:
                case 0x2033: /* seconds */
                    return Type::Second;
                default:
                    return std::nullopt;
            }
        }();
        if (ret) m_pos++;
        return ret;
    }
};

bool isHemisphere(Type type) { return type >= Type::North && type <= Type::West; }

/** Makes two angles of the tokens */
class CoordinateParser {
   public:
    explicit CoordinateParser(const std::vector<Token> &tokens) : m_tokens(tokens) {
        m_hemispheres = std::ranges::count_if(tokens, isHemisphere, &Token::type);
        const auto first = std::ranges::find_if(
            tokens, [](Type type) { return type != Type::Latitude && type != Type::Longitude; }, &Token::type);
        m_letters_first = first != tokens.end() && isHemisphere(first->type);
    }

    std::optional<GeoCoord> read() {
        std::optional<Angle> first = angle();
        if (is(Type::Separator)) m_pos++;
        std::optional<Angle> second = angle();
        if (!first || !second || m_pos != m_tokens.size()) return std::nullopt;
        if (!first->is_clear && !second->is_clear) return std::nullopt;
        /* "12 e 14" can be anything */
        const bool is_half = first->is_latitude.has_value() != second->is_latitude.has_value();
        if (is_half && !(first->is_clear && second->is_clear)) return std::nullopt;

        if (first->is_latitude && second->is_latitude && *first->is_latitude == *second->is_latitude)
            return std::nullopt;
        const bool latitude_first = first->is_latitude    ? *first->is_latitude
                                    : second->is_latitude ? !*second->is_latitude
                                                          : std::abs(first->value) <= 90;
        if (!latitude_first) std::swap(first, second);
        if (std::abs(first->value) > 90 || std::abs(second->value) > 180) return std::nullopt;
        return GeoCoord{.lat = first->value, .lng = second->value};
    }

   private:
    struct Angle {
        double value = 0;
        std::optional<bool> is_latitude;
        /** There is something that a number of a house, for example, doesn't have */
        bool is_clear = false;
    };

    const std::vector<Token> &m_tokens;
    std::size_t m_pos = 0;
    std::ptrdiff_t m_hemispheres = 0;
    bool m_letters_first = false; /**< `N 51` and not `51 N` */

    const Token *at(std::size_t pos) const { return pos < m_tokens.size() ? &m_tokens[pos] : nullptr; }
    bool is(Type type, std::size_t ahead = 0) const {
        const Token *token = at(m_pos + ahead);
        return token && token->type == type;
    }

    /** Reads minutes or seconds, if the next number is that
     * @return `false` if it can't be right */
    bool part(double &value, double unit, Type mark, bool is_marked, bool &has_fraction) {
        const Token *token = at(m_pos);
        if (has_fraction || !token || token->type != Type::Number || token->has_sign) return true;
        const bool has_mark = is(mark, 1);
        if (!has_mark && (is(Type::Degree, 1) || is(Type::Minute, 1) || (!is_marked && m_hemispheres != 2)))
            return true;
        if (token->value >= 60) return false;
        value += token->value / unit;
        has_fraction = token->has_fraction;
        m_pos += has_mark ? 2 : 1;
        return true;
    }

    std::optional<Angle> angle() {
        Angle ret;
        bool negative = false;
        const auto hemisphere = [&] {
            const Token *token = at(m_pos);
            if (!token || !isHemisphere(token->type)) return true;
            const bool is_latitude = token->type == Type::North || token->type == Type::South;
            if (ret.is_latitude && *ret.is_latitude != is_latitude) return false;
            ret.is_latitude = is_latitude;
            negative = token->type == Type::South || token->type == Type::West;
            ret.is_clear = true;
            m_pos++;
            return true;
        };

        if (is(Type::Latitude) || is(Type::Longitude)) {
            ret.is_latitude = is(Type::Latitude);
            ret.is_clear = true;
            m_pos++;
        }
        if (m_letters_first && !hemisphere()) return std::nullopt;
        const Token *degrees = at(m_pos);
        if (!degrees || degrees->type != Type::Number) return std::nullopt;
        m_pos++;
        const bool is_marked = is(Type::Degree);
        if (is_marked) m_pos++;
        ret.is_clear |= is_marked || degrees->has_fraction;
        ret.value = degrees->value;
        bool has_fraction = degrees->has_fraction;
        const std::size_t before = m_pos;
        if (!part(ret.value, 60, Type::Minute, is_marked, has_fraction)) return std::nullopt;
        if (m_pos != before && !part(ret.value, 3600, Type::Second, is_marked, has_fraction)) return std::nullopt;
        if (!m_letters_first && !hemisphere()) return std::nullopt;
        if (negative || degrees->negative) ret.value = -ret.value;
        return ret;
    }
};

/** Meters in the UTM grid. Only the names that parse_coordinate() knows, it logs the other ones. */
std::optional<GeoCoord> readUtm(QStringView text) {
    static const QRegularExpression expression(
        QStringLiteral(R"(^utm(?:%1[c-hj-np-x]|ref%1[c-hj-np-x][a-hj-np-z][a-hj-np-v]):\d{1,7} \d{1,8}$)")
            .arg(QStringLiteral("(?:0?[1-9]|[1-5][0-9]|60)")));
    const QString simple = text.toString().simplified().toLower();
    if (!expression.match(simple).hasMatch()) return std::nullopt;
    const std::optional<ParsedCoordinate> parsed = parse_coordinate(simple.toStdString());
    return parsed ? std::optional(parsed->geo) : std::nullopt;
}

/** @return What is between two quotes or brackets, as mail programs write links. What is behind them doesn't count. */
QStringView withoutBrackets(QStringView text) {
    constexpr QStringView opening = u"<([{\"'\u201C\u201E\u2018\u00AB", closing = u">)]}\"'\u201D\u201C\u2019\u00BB";
    for (int i = 0; i < 3 && !text.isEmpty(); i++) {
        const qsizetype bracket = opening.indexOf(text.front());
        if (bracket < 0) break;
        const qsizetype end = text.lastIndexOf(closing[bracket]);
        text = end > 0 ? text.first(end).sliced(1) : text.sliced(1);
    }
    return text;
}

/** "@51.48,-3.18,17z", from the address of Google Maps: the zoom level, height and direction are left out */
QStringView withoutView(QStringView text) {
    static const QRegularExpression view(
        QStringLiteral(R"((?:,\s?-?\d{1,9}(?:\.\d{1,20})?\s?[zmayhtr])+(?:/\S*)?$)"),
        QRegularExpression::DontCaptureOption);
    if (text.startsWith(u'@')) text = text.sliced(1);
    const QRegularExpressionMatch match = view.matchView(text);
    return match.hasMatch() ? text.first(match.capturedStart()) : text;
}

}  // namespace

std::optional<GeoCoord> read_coordinates(QStringView text, bool o_is_east) {
    text = text.trimmed();
    if (text.isEmpty() || text.size() > max_coordinate_length) return std::nullopt;
    text = withoutView(withoutBrackets(text));
    if (text.startsWith(u"utm", Qt::CaseInsensitive)) return readUtm(text);
    const std::optional<std::vector<Token>> tokens = Lexer(text, o_is_east).read();
    return tokens ? CoordinateParser(*tokens).read() : std::nullopt;
}

#pragma endregion
#pragma region Links

namespace {

QString decoded(QStringView text) {
    return QUrl::fromPercentEncoding(text.toString().replace(u'+', u' ').toUtf8()).trimmed();
}

/** @return Nothing for 0, 0: links have that if they don't know a position */
std::optional<GeoCoord> position(double lat, double lng) {
    if (!(std::abs(lat) <= 90 && std::abs(lng) <= 180) || (lat == 0 && lng == 0)) return std::nullopt;
    return GeoCoord{.lat = lat, .lng = lng};
}

/** @brief A place in a part of a link */
struct PlaceText {
    GeoCoord position;
    QString name = {};
};

/** What is behind a position: "(Cardiff Castle)", "_Cardiff Castle_A note" in links of Bing, or
 * ",Cardiff Castle" in the ones of HERE */
QString nameBehind(QStringView rest) {
    rest = rest.trimmed();
    if (rest.startsWith(u'(')) {
        const qsizetype end = rest.lastIndexOf(u')');
        return (end > 0 ? rest.first(end) : rest).sliced(1).trimmed().toString();
    }
    /* and not a height or a zoom level */
    if (rest.startsWith(u',') && !rest.sliced(1).trimmed().isEmpty() && rest.sliced(1).trimmed().front().isLetter())
        return rest.sliced(1).trimmed().toString();
    return rest.startsWith(u'_') ? rest.sliced(1).toString().section(u'_', 0, 0).trimmed() : QString();
}

/** The position in a part of a link, it can have a height, a zoom level or a name behind it */
std::optional<PlaceText> linkedPlace(const QString &text, bool longitude_first = false) {
    static const QRegularExpression expression(
        QStringLiteral(R"(^(?:loc:|ll\.|point\.|pos\.)?\s*([-+]?\d{1,3}(?:\.\d{1,20})?)\s*[,~_]\s*)"
                       R"(([-+]?\d{1,3}(?:\.\d{1,20})?)(?![\d.°])(.*)$)"),
        QRegularExpression::DotMatchesEverythingOption);
    const auto written = [&]() -> std::optional<PlaceText> {
        const std::optional<GeoCoord> ret = read_coordinates(text);
        return ret ? std::optional(PlaceText{.position = *ret}) : std::nullopt;
    };
    const QRegularExpressionMatch match = expression.match(text);
    if (!match.hasMatch()) return written();
    /* "12, 14 High Street" is an address, and "51.48, 3.18 W" isn't in the east */
    static const QRegularExpression end(
        QStringLiteral(R"(^\s*(?:$|[(_]|,\s*-?\d{1,9}(?:\.\d{1,20})?[a-z]?\s*(?:$|,)))"));
    if (!end.matchView(match.capturedView(3)).hasMatch()) {
        if (const std::optional<PlaceText> ret = written()) return ret;
        if (!match.capturedView(1).contains(u'.') || !match.capturedView(2).contains(u'.')) return std::nullopt;
    }
    const double first = match.captured(1).toDouble(), second = match.captured(2).toDouble();
    const std::optional<GeoCoord> found = longitude_first ? position(second, first) : position(first, second);
    if (!found) return std::nullopt;
    return PlaceText{.position = *found, .name = nameBehind(match.capturedView(3))};
}

/** The same if the name doesn't matter */
std::optional<GeoCoord> linkedPosition(const QString &text, bool longitude_first = false) {
    const std::optional<PlaceText> ret = linkedPlace(text, longitude_first);
    return ret ? std::optional(ret->position) : std::nullopt;
}

/**
 * @brief The short form of a position on OpenStreetMap, like `0EEQjE--` in `osm.org/go/0EEQjE--?m`
 *
 * Each letter has three bits of the longitude and three of the latitude, the first ones are the most important. What
 * is behind them is only the zoom level.
 */
std::optional<GeoCoord> shortPosition(QStringView code) {
    static constexpr QStringView letters = u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_~";
    quint64 x = 0, y = 0;
    int bits = 0;
    for (const QChar c : code) {
        if (c == u'-' || c == u'=') break;
        /* older links have the other one */
        const qsizetype value = letters.indexOf(c == u'@' ? QChar(u'~') : c);
        if (value < 0 || bits >= 30) return std::nullopt;
        for (int bit = 5; bit > 0; bit -= 2) {
            x = x << 1 | (value >> bit & 1);
            y = y << 1 | (value >> (bit - 1) & 1);
        }
        bits += 3;
    }
    /* a single letter is a part of the earth, and not a place */
    if (bits < 9) return std::nullopt;
    const double size = std::ldexp(1.0, bits);
    return position(
        (static_cast<double>(y) + 0.5) / size * 180 - 90, (static_cast<double>(x) + 0.5) / size * 360 - 180);
}

/** @brief A geohash, which Waze has in its short links: five bits for each letter, the first one is of the longitude */
std::optional<GeoCoord> geohashPosition(QStringView code) {
    static constexpr QStringView letters = u"0123456789bcdefghjkmnpqrstuvwxyz";
    if (code.size() < 6 || code.size() > 12) return std::nullopt;
    double lat[] = {-90, 90}, lng[] = {-180, 180};
    bool is_lng = true;
    for (const QChar c : code) {
        const qsizetype value = letters.indexOf(c.toLower());
        if (value < 0) return std::nullopt;
        for (int bit = 4; bit >= 0; bit--) {
            double(&range)[2] = is_lng ? lng : lat;
            range[value >> bit & 1 ? 0 : 1] = (range[0] + range[1]) / 2;
            is_lng = !is_lng;
        }
    }
    return position((lat[0] + lat[1]) / 2, (lng[0] + lng[1]) / 2);
}

/** @brief A website with a map, and what the parameters of its links mean */
struct MapSite {
    const char *host;                     /**< Its end, without `www.` */
    std::vector<const char *> places;     /**< Where the place is */
    std::vector<const char *> texts;      /**< What it is called, or what was searched for */
    std::vector<const char *> views;      /**< What the map shows */
    std::vector<const char *> names = {}; /**< What the place is called, if #texts are something else */
    bool longitude_first = false;
    /** The stops of a route with their separator, the last one is the destination. Always with the latitude first. */
    const char *route = nullptr;
    char separator = ';';
};

const std::vector<MapSite> &mapSites() {
    static const std::vector<MapSite> sites = {
        {"google", {"q", "query", "cbll"}, {"q", "query"}, {"ll", "center"}},
        {"maps.apple.com", {"coordinate", "q", "ll"}, {"q", "address"}, {"sll", "center"}, {"name", "q"}},
        {"openstreetmap.org", {"to", "query"}, {"query"}, {}, {}, false, "route", ';'},
        {"osm.org", {"to", "query"}, {"query"}, {}, {}, false, "route", ';'},
        {"bing.com", {"sp", "q", "where1"}, {"q", "where1"}, {"cp"}, {}, false, "rtp", '~'},
        {"here.com", {}, {}, {"map"}},
        {"waze.com", {"ll", "latlng", "to"}, {"q"}, {}},
        {"osmand.net", {"pin"}, {}, {}},
        {"yandex.com", {"pt"}, {"text"}, {"ll"}, {}, true, "rtext", '~'},
        {"yandex.ru", {"pt"}, {"text"}, {"ll"}, {}, true, "rtext", '~'},
    };
    return sites;
}

/** @param host In small letters */
const MapSite *findSite(QStringView host) {
    if (host.startsWith(u"www.")) host = host.sliced(4);
    /* each country has its own one, and "maps" can be in front of it */
    static const QRegularExpression google(QStringLiteral(R"(^(?:maps\.)?google(?:\.[a-z]{2,3}){1,2}$)"));
    if (google.matchView(host).hasMatch()) return &mapSites().front();
    for (const MapSite &site : mapSites()) {
        const QLatin1StringView name(site.host);
        if (host == name || (host.endsWith(name) && host[host.size() - name.size() - 1] == u'.')) return &site;
    }
    return nullptr;
}

/** The websites that make short links for places, nobody else is ever asked */
struct ShortLinks {
    const char *host;
    const char *path; /**< Its beginning */
    const char *owner;
};
constexpr ShortLinks short_links[] = {
    {"maps.app.goo.gl", "/", "Google"}, {"goo.gl", "/maps/", "Google"},
    {"maps.apple", "/p/", "Apple"},     {"her.is", "/", "HERE"},
    {"binged.it", "/", "Bing"},
};

LinkedPlace readGeoLink(QStringView link) {
    LinkedPlace ret;
    const qsizetype question = link.indexOf(u'?');
    const QStringView head = question < 0 ? link : link.first(question);
    const qsizetype semicolon = head.indexOf(u';');
    const bool other_system = semicolon >= 0 && head.sliced(semicolon).contains(u";crs=", Qt::CaseInsensitive) &&
                              !head.contains(u";crs=wgs84", Qt::CaseInsensitive);
    if (!other_system) {
        const std::optional<PlaceText> place = linkedPlace(decoded(semicolon < 0 ? head : head.first(semicolon)));
        if (place) ret.position = place->position, ret.name = place->name;
    }
    if (question < 0) return ret;
    for (const QStringView item : link.sliced(question + 1).split(u'&')) {
        if (!item.startsWith(u"q=", Qt::CaseInsensitive)) continue;
        const QString query = decoded(item.sliced(2));
        if (const std::optional<PlaceText> marker = linkedPlace(query))
            ret.position = marker->position, ret.name = marker->name;
        else
            ret.text = query;
    }
    /* "geo:51.48,-3.18?q=Cardiff Castle" is the place with its name */
    if (ret.position && ret.name.isEmpty()) ret.name = ret.text;
    return ret;
}

/**
 * @brief The destination of a route in the path of a link of Google
 *
 * @param stops What is between `dir` and the view, not empty
 * @param data The last part of the path
 */
LinkedPlace readRoute(const QStringList &stops, const QString &data) {
    LinkedPlace ret{.is_route = true};
    ret.text = decoded(stops.last());
    ret.position = linkedPosition(ret.text);
    if (ret.position) return ret;
    ret.name = ret.text;
    /* The exact positions, with the longitude first. Usually only the stops with a name have one, so if there are fewer
     * of them it isn't known which one is the destination. A point where the route was dragged to has "!1m2". */
    static const QRegularExpression stop(QStringLiteral(R"(!2m2!1d(-?\d{1,3}\.\d{1,20})!2d(-?\d{1,3}\.\d{1,20}))"));
    std::vector<std::optional<GeoCoord>> positions;
    for (auto i = stop.globalMatch(data); i.hasNext();) {
        const QRegularExpressionMatch match = i.next();
        positions.push_back(position(match.captured(2).toDouble(), match.captured(1).toDouble()));
    }
    const auto with_name =
        std::ranges::count_if(stops, [](const QString &text) { return !linkedPosition(decoded(text)); });
    if (!positions.empty() &&
        (std::cmp_equal(positions.size(), with_name) || std::cmp_equal(positions.size(), stops.size())))
        ret.position = positions.back();
    return ret;
}

LinkedPlace readSiteLink(const QUrl &url) {
    LinkedPlace ret;
    const QUrlQuery query(url.query(QUrl::FullyEncoded));
    const auto value = [&](const char *name) {
        return decoded(query.queryItemValue(QLatin1StringView(name), QUrl::FullyEncoded));
    };
    const auto number = [&](std::initializer_list<const char *> names) -> std::optional<double> {
        for (const char *name : names) {
            bool ok = false;
            if (const double ret = value(name).toDouble(&ok); ok) return ret;
        }
        return std::nullopt;
    };
    const std::optional<double> lat = number({"mlat", "lat", "latitude"}),
                                lng = number({"mlon", "lon", "lng", "long", "longitude"});
    if (lat && lng) ret.position = position(*lat, *lng);
    const MapSite *site = findSite(url.host().toLower());
    if (ret.position || !site) return ret;

    const auto find = [&](const std::vector<const char *> &names) -> std::optional<PlaceText> {
        for (const char *name : names) {
            if (auto found = linkedPlace(value(name), site->longitude_first)) return found;
        }
        return std::nullopt;
    };
    /* what a route shows is somewhere between its start and the destination, so that is never used */
    if (site->route && query.hasQueryItem(QLatin1StringView(site->route))) {
        ret.is_route = true;
        ret.text = decoded(query.queryItemValue(QLatin1StringView(site->route), QUrl::FullyEncoded)
                               .replace(QLatin1StringView("%3B"), QLatin1StringView(";"), Qt::CaseInsensitive)
                               .replace(QLatin1StringView("%7E"), QLatin1StringView("~"), Qt::CaseInsensitive)
                               .section(QLatin1Char(site->separator), -1));
        if (const std::optional<PlaceText> place = linkedPlace(ret.text))
            ret.position = place->position, ret.name = place->name;
        /* the address in a link of Bing */
        if (ret.text.startsWith(QLatin1StringView("adr."))) ret.text.remove(0, 4);
        return ret;
    }
    for (const char *name : {"daddr", "destination"}) {
        /* old links of Google can have several ones: "Tenby to:Cardiff" */
        ret.text = value(name).section(QLatin1StringView(" to:"), -1);
        if (ret.text.isEmpty()) continue;
        ret.is_route = true;
        ret.position = linkedPosition(ret.text);
        return ret;
    }

    /* .../place/Cardiff+Castle/@51.482,-3.183,17z/data=..., with "dir" there are several places */
    const QStringList path = url.path(QUrl::FullyEncoded).split(u'/', Qt::SkipEmptyParts);
    const auto isPath = [&path](qsizetype i, const char *name) {
        return path.value(i).compare(QLatin1StringView(name), Qt::CaseInsensitive) == 0;
    };
    /* openstreetmap.org/go/0EEQjE--?m */
    if (isPath(0, "go") && path.size() == 2 && site->route == QLatin1StringView("route")) {
        ret.position = shortPosition(QUrl::fromPercentEncoding(path[1].toUtf8()));
        return ret;
    }
    /* waze.com/ul/hgcjqz0u7m */
    if (isPath(0, "ul") && path.value(1).startsWith(u'h') && site->host == QLatin1StringView("waze.com"))
        ret.position = geohashPosition(QStringView(path[1]).sliced(1));
    ret.is_route = path.contains(QLatin1StringView("directions")) || path.contains(QLatin1StringView("dir"));
    /* here.com/directions/drive/Tenby:51.67,-4.70/Cardiff-Castle:51.48,-3.18, and share.here.com/r/... */
    if (site->host == QLatin1StringView("here.com") && path.size() > 1 && (ret.is_route || isPath(0, "r"))) {
        ret.is_route = true;
        const QString last = decoded(path.last());
        static const QRegularExpression named(
            QStringLiteral(R"(^([^:]{0,200}):(-?\d{1,2}\.\d{1,20},-?\d{1,3}\.\d{1,20})$)"));
        if (const QRegularExpressionMatch match = named.match(last); match.hasMatch()) {
            ret.position = linkedPosition(match.captured(2));
            ret.name = match.captured(1).replace(u'-', u' ');
        }
        else if (last.contains(u'.')) {
            ret.position = linkedPosition(last);
        }
        return ret;
    }
    const auto action = std::ranges::find_if(path, [](const QString &part) {
        return part == QLatin1StringView("place") || part == QLatin1StringView("search") ||
               part == QLatin1StringView("dir") || part == QLatin1StringView("l");
    });
    std::optional<GeoCoord> view;
    for (const QString &part : path) {
        if (part.startsWith(u'@')) view = linkedPosition(decoded(QStringView(part).sliced(1)));
    }
    if (action != path.end()) {
        const auto end = std::find_if(action + 1, path.end(), [](const QString &part) {
            return part.startsWith(u'@') || part.startsWith(QLatin1StringView("data="));
        });
        const QString data = end != path.end() && !path.last().startsWith(u'@') ? path.last() : QString();
        if (*action == QLatin1StringView("dir"))
            return action + 1 != end ? readRoute(QStringList(action + 1, end), data) : ret;

        if (action + 1 != end) ret.text = decoded(action[1]);
        if (const std::optional<PlaceText> place = linkedPlace(ret.text))
            ret.position = place->position, ret.name = place->name;
        else if (!ret.position && *action != QLatin1StringView("l"))
            ret.name = ret.text;
        static const QRegularExpression place(QStringLiteral(R"(!3d(-?\d{1,3}\.\d{1,20})!4d(-?\d{1,3}\.\d{1,20}))"));
        for (auto i = place.globalMatch(data); i.hasNext();) {
            const QRegularExpressionMatch match = i.next();
            ret.position = position(match.captured(1).toDouble(), match.captured(2).toDouble());
        }
        /* it is in the middle of the picture */
        if (!ret.position && *action == QLatin1StringView("place")) ret.position = view;
    }
    if (!ret.position) {
        if (const std::optional<PlaceText> place = find(site->places))
            ret.position = place->position, ret.name = place->name;
    }
    if (ret.position) {
        for (const char *name : site->names) {
            if (ret.name.isEmpty() && !linkedPosition(value(name))) ret.name = value(name);
        }
        return ret;
    }
    ret.name.clear();
    /* "to=place.ChIJ...", only the website knows it */
    if (ret.is_route) return ret;

    for (const char *name : site->texts) {
        if (ret.text.isEmpty()) ret.text = value(name);
    }
    if (!view) {
        if (const std::optional<PlaceText> place = find(site->views)) view = place->position;
    }
    if (!view) {
        /* #map=15/51.48/-3.18 or #15/51.48/-3.18 */
        static const QRegularExpression expression(
            QStringLiteral(R"((?:^|map=)\d{1,2}(?:\.\d{1,20})?/(-?\d{1,2}\.\d{1,20})/(-?\d{1,3}\.\d{1,20}))"));
        const QRegularExpressionMatch match = expression.match(url.fragment());
        if (match.hasMatch()) view = position(match.captured(1).toDouble(), match.captured(2).toDouble());
    }
    ret.position = view;
    ret.is_view = view && !ret.text.isEmpty();
    return ret;
}

}  // namespace

QString short_link_owner(const QUrl &link) {
    if (link.scheme() != "https" && link.scheme() != "http") return {};
    /* nothing that could lead to somebody else */
    if (!link.userInfo().isEmpty() || (link.port() != -1 && link.port() != 443 && link.port() != 80)) return {};
    const QString host = link.host().toLower(), path = link.path();
    for (const ShortLinks &links : short_links) {
        const QLatin1StringView start(links.path);
        if (host == QLatin1StringView(links.host) && path.startsWith(start) && path.size() > start.size())
            return QLatin1StringView(links.owner);
    }
    return {};
}

bool is_map_website(const QUrl &link) { return findSite(link.host().toLower()) != nullptr; }

std::optional<LinkedPlace> read_map_link(QStringView text) {
    text = text.first(std::min(text.size(), max_link_length)).trimmed();
    constexpr QStringView geo = u"geo:";
    const auto cleaned = [](LinkedPlace place) {
        place.text = clean_text(place.text);
        /* a card has two lines for it */
        place.name = clean_text(place.name, max_name_length);
        return place;
    };
    /* its text can have spaces */
    if (text.startsWith(geo, Qt::CaseInsensitive)) return cleaned(readGeoLink(text.sliced(geo.size()).trimmed()));

    for (qsizetype start = 0; start < text.size();) {
        const auto end = std::find_if(text.begin() + start, text.end(), [](QChar c) { return c.isSpace(); });
        const QStringView whole_word = text.sliced(start, end - text.begin() - start);
        const QStringView word = withoutBrackets(whole_word);
        const bool has_scheme =
            word.startsWith(u"https://", Qt::CaseInsensitive) || word.startsWith(u"http://", Qt::CaseInsensitive);
        const qsizetype slash = word.indexOf(u'/');
        std::optional<LinkedPlace> ret;
        if (word.startsWith(geo, Qt::CaseInsensitive)) {
            ret = readGeoLink(word.sliced(geo.size()));
        }
        else if (slash > 0) {
            const QUrl url(has_scheme ? word.toString() : QStringLiteral("https://") + word.toString());
            if (!short_link_owner(url).isEmpty()) {
                ret.emplace(LinkedPlace{.lookup = url});
                ret->lookup.setScheme(QStringLiteral("https"));
                ret->lookup.setPort(-1);
            }
            else if (has_scheme || findSite(word.first(slash).toString().toLower())) {
                ret = readSiteLink(url);
            }
        }
        if (ret) {
            if (ret->text.isEmpty())
                ret->text =
                    (text.first(start).toString() + text.sliced(start + whole_word.size()).toString()).trimmed();
            return cleaned(std::move(*ret));
        }
        start += whole_word.size() + 1;
    }
    return std::nullopt;
}

#pragma endregion
