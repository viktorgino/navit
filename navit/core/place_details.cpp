#include "core/place_details.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QLatin1StringView>
#include <QLocale>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

#include "core/opening_texts.h"
#include "core/place_questions.h"
#include "core/place_texts.h"
#include "core/region_package.h"
#include "core/shown_text.h"
#include "core/text_normaliser.h"
#include "core/translations.h"

using Translations::translate;
using Kind = DetailLine::Kind;

namespace {

/** Marks a text that is translated later, for xgettext */
constexpr const char *_n(const char *text) { return text; }

const QString separator = QStringLiteral(" \u00b7 ");

/** All kinds of them, for a regular expression */
constexpr const char *dashes = "\u2010-\u2015-";

QString value_of(std::span<const PlaceIndex::Detail> details, QLatin1StringView key) {
    const auto found = std::ranges::find(details, key, &PlaceIndex::Detail::key);
    return found == details.end() ? QString() : found->value;
}

/** Nobody chooses these because of their opening hours. The price or the plug is more important. */
bool is_for_cars(const QString &tag) {
    return tag == QLatin1StringView("amenity=parking") || tag == QLatin1StringView("amenity=charging_station");
}

struct Restriction {
    QLatin1StringView access;
    const char *title;
};
/* The same as private_access of the package, which are the places that aren't in the lists of what is nearby */
constexpr std::array restrictions = {
    Restriction{QLatin1StringView("private"), _n("Private")},
    Restriction{QLatin1StringView("no"), _n("Private")},
    Restriction{QLatin1StringView("residents"), _n("Private")},
    Restriction{QLatin1StringView("employee"), _n("Private")},
    Restriction{QLatin1StringView("employees"), _n("Private")},
    Restriction{QLatin1StringView("staff"), _n("Private")},
    Restriction{QLatin1StringView("members"), _n("Private")},
    Restriction{QLatin1StringView("delivery"), _n("Private")},
    Restriction{QLatin1StringView("emergency"), _n("Private")},
    Restriction{QLatin1StringView("official"), _n("Private")},
    Restriction{QLatin1StringView("restricted"), _n("Private")},
    Restriction{QLatin1StringView("permit"), _n("Permit holders only")},
    Restriction{QLatin1StringView("disabled"), _n("Only for disabled people")},
    Restriction{QLatin1StringView("coach"), _n("Coaches only")},
    Restriction{QLatin1StringView("tourist_bus"), _n("Coaches only")},
};

QString restriction_text(const QString &access) {
    const auto found = std::ranges::find(restrictions, access.trimmed().toLower(), &Restriction::access);
    return found == restrictions.end() ? QString() : translate(found->title);
}

#pragma region Connectors

struct Socket {
    QLatin1StringView key; /**< After `socket:` */
    const char *name;      /**< Most are the same in all languages */
    /** In kW. Many write the number of plugs, the current or the power of the whole station instead of the power. */
    double least = 1, most = 1000;
};
/* OpenStreetMap has two keys for CCS, a place with both has them only once. All others stay different: a car needs its
 * own cable for "Type 2", and the CCS of Tesla isn't for all cars. */
constexpr std::array sockets = {
    Socket{QLatin1StringView("type2_combo"), "CCS", 10, 1000},
    Socket{QLatin1StringView("ccs"), "CCS", 10, 1000},
    Socket{QLatin1StringView("type1_combo"), _n("CCS Type 1"), 10, 1000},
    Socket{QLatin1StringView("tesla_supercharger_ccs"), "Tesla CCS", 10, 1000},
    Socket{QLatin1StringView("tesla_supercharger"), "Tesla", 10, 250},
    Socket{QLatin1StringView("tesla_destination"), "Tesla Destination", 2, 50},
    Socket{QLatin1StringView("nacs"), "NACS", 2, 1000},
    Socket{QLatin1StringView("chademo"), "CHAdeMO", 10, 400},
    Socket{QLatin1StringView("type2"), _n("Type 2"), 2, 50},
    Socket{QLatin1StringView("type2_cable"), _n("Type 2 cable"), 2, 50},
    Socket{QLatin1StringView("type1"), _n("Type 1"), 2, 20},
    Socket{QLatin1StringView("type1_cable"), _n("Type 1 cable"), 2, 20},
    Socket{QLatin1StringView("type3c"), _n("Type 3C"), 2, 50},
    Socket{QLatin1StringView("bs1363"), "BS 1363", 1, 4},
    Socket{QLatin1StringView("schuko"), "Schuko", 1, 4},
    Socket{QLatin1StringView("cee_blue"), _n("CEE blue"), 1, 15},
};

/** @return Nothing for `yes`, a list or what isn't a number between 1 and the maximum */
std::optional<int> read_number(const QString &value, int maximum) {
    bool is_number = false;
    const int ret = value.trimmed().toInt(&is_number);
    return is_number && ret >= 1 && ret <= maximum ? std::optional(ret) : std::nullopt;
}

/** @brief The connectors of one socket. The numbers and the powers can be lists, `6;4` of `350 kW;40 kW`. */
std::vector<Connector> read_socket(const Socket &socket, const QString &count_value, const QString &power_value) {
    const QStringList counts = count_value.split(u';', Qt::SkipEmptyParts);
    const QStringList powers = power_value.split(u';', Qt::SkipEmptyParts);
    const auto is_none = [](const QString &count) {
        return count.trimmed() == QLatin1StringView("0") || count.trimmed() == QLatin1StringView("no");
    };
    std::vector<Connector> ret;
    if (!counts.isEmpty() && std::ranges::all_of(counts, is_none)) return ret;
    const qsizetype size = std::clamp<qsizetype>(powers.size(), 1, 4);
    for (qsizetype i = 0; i < size; i++) {
        Connector connector{.name = translate(socket.name), .count = {}, .power = read_power(powers.value(i))};
        if (connector.power && (*connector.power < socket.least || *connector.power > socket.most))
            connector.power.reset();
        /* it isn't known which ones they are otherwise */
        if (counts.size() == size) {
            if (is_none(counts[i])) continue;
            connector.count = read_number(counts[i], 999);
        }
        /* several groups can have the same power */
        const auto same = std::ranges::find(ret, connector.power, &Connector::power);
        if (same == ret.end())
            ret.push_back(std::move(connector));
        else
            same->count =
                same->count && connector.count ? std::optional(*same->count + *connector.count) : std::nullopt;
    }
    return ret;
}

/** Add the ones of a socket. The place may have them already, with the other key for the same plug. */
void add_connectors(std::vector<Connector> &connectors, const std::vector<Connector> &added) {
    const std::size_t others = connectors.size();
    for (const Connector &connector : added) {
        const auto end = connectors.begin() + static_cast<std::ptrdiff_t>(others);
        const auto same = std::find_if(connectors.begin(), end, [&](const Connector &other) {
            return other.name == connector.name &&
                   (!other.power || !connector.power || *other.power == *connector.power);
        });
        if (same == end) {
            connectors.push_back(connector);
            continue;
        }
        if (!same->power) same->power = connector.power;
        same->count = std::max(same->count, connector.count);
    }
}

/** For numbers. There is no language as long as the texts are English, which would be one without groups of digits. */
QLocale number_locale() {
    const QLocale ret(Translations::language());
    return ret.language() == QLocale::C ? QLocale(QLocale::English) : ret;
}

QString power_text(double power) {
    const QLocale locale = number_locale();
    return translate("%1 kW").arg(
        ShownText::withUsualDigits(locale.toString(power, 'f', power == std::floor(power) ? 0 : 1)));
}

QString connector_text(const Connector &connector) {
    const QString text = connector.power ? connector.name + u' ' + power_text(*connector.power) : connector.name;
    return connector.count.value_or(1) > 1
               ? QStringLiteral("%1 \u00d7 %2").arg(*connector.count).arg(ShownText::isolated(text))
               : text;
}

#pragma endregion

#pragma region Fuels

struct Fuel {
    QLatin1StringView key; /**< After `fuel:` */
    const char *name;
};
/* The numbers are on the pumps, and so are E5 and E10 */
constexpr std::array fuels = {
    Fuel{QLatin1StringView("diesel"), _n("Diesel")},
    Fuel{QLatin1StringView("HGV_diesel"), _n("Truck diesel")},
    Fuel{QLatin1StringView("GTL_diesel"), _n("GTL diesel")},
    Fuel{QLatin1StringView("biodiesel"), _n("Biodiesel")},
    Fuel{QLatin1StringView("octane_91"), _n("Petrol 91")},
    Fuel{QLatin1StringView("octane_95"), _n("Petrol 95")},
    Fuel{QLatin1StringView("octane_97"), _n("Petrol 97")},
    Fuel{QLatin1StringView("octane_98"), _n("Petrol 98")},
    Fuel{QLatin1StringView("octane_99"), _n("Petrol 99")},
    Fuel{QLatin1StringView("octane_100"), _n("Petrol 100")},
    Fuel{QLatin1StringView("e5"), "E5"},
    Fuel{QLatin1StringView("e10"), "E10"},
    Fuel{QLatin1StringView("e85"), "E85"},
    Fuel{QLatin1StringView("lpg"), _n("LPG")},
    Fuel{QLatin1StringView("cng"), _n("CNG")},
    Fuel{QLatin1StringView("lng"), _n("LNG")},
    Fuel{QLatin1StringView("h35"), _n("Hydrogen 350 bar")},
    Fuel{QLatin1StringView("h70"), _n("Hydrogen 700 bar")},
    Fuel{QLatin1StringView("adblue"), "AdBlue"},
};

/** @return All in one line. What the station doesn't have isn't told: most have only noted what it has. */
QString fuel_text(std::span<const PlaceIndex::Detail> details) {
    QStringList ret;
    for (const Fuel &fuel : fuels) {
        const auto has_fuel = [&](const PlaceIndex::Detail &detail) {
            return detail.key.startsWith(QLatin1StringView("fuel:")) && QStringView(detail.key).mid(5) == fuel.key &&
                   detail.value == QLatin1StringView("yes");
        };
        if (std::ranges::any_of(details, has_fuel)) ret << translate(fuel.name);
    }
    return ShownText::joined(ret, QStringLiteral(", "));
}

#pragma endregion

/** @return Empty if the text says nothing, like `unknown` or `?` */
QString known_text(const QString &value) {
    const QString text = clean_text(value);
    const bool has_words = std::ranges::any_of(text.toUcs4(), [](uint c) { return QChar::isLetterOrNumber(c); });
    return has_words && text.compare(QLatin1StringView("unknown"), Qt::CaseInsensitive) != 0 ? text : QString();
}

/** @return `0.30 GBP/kWh` as `£0.30/kWh`. Empty for other texts. */
QString price_text(const QString &text) {
    static const QRegularExpression price(
        QStringLiteral("^([0-9]{1,5}(?:\\.[0-9]{1,2})?) ?(GBP|EUR|USD)(?: ?/ ?([a-zA-Z]{1,10}))?$"));
    const QRegularExpressionMatch match = price.match(text);
    if (!match.hasMatch()) return {};
    const QString symbol = match.captured(2) == QLatin1StringView("GBP")   ? QStringLiteral("\u00a3")
                           : match.captured(2) == QLatin1StringView("EUR") ? QStringLiteral("\u20ac")
                                                                           : QStringLiteral("$");
    const QString amount =
        ShownText::withUsualDigits(number_locale().toCurrencyString(match.captured(1).toDouble(), symbol, 2));
    return match.captured(3).isEmpty() ? amount : amount + u'/' + match.captured(3);
}

/** @param charge The price, if somebody has written that as well */
QString fee_text(const QString &value, const QString &charge) {
    static const QRegularExpression nothing(
        QStringLiteral("^(no|none|free|0+(\\.0+)?( ?[A-Z]{3})?( ?/ ?[a-z]+)?)$"),
        QRegularExpression::CaseInsensitiveOption);
    const auto is_free = [](const QString &text) { return nothing.match(text).hasMatch(); };
    const auto is_yes = [](const QString &text) {
        return text.compare(QLatin1StringView("yes"), Qt::CaseInsensitive) == 0;
    };
    const QString fee = known_text(value), price = known_text(charge);
    const bool has_price = !price.isEmpty() && !is_free(price) && !is_yes(price);
    /* "free 1 hour" fits to "no", but with an amount one of both is wrong. Nobody should have to pay by surprise. */
    const QString amount = has_price ? price_text(price) : QString();
    if (!amount.isEmpty()) return translate("Fee: %1").arg(ShownText::isolated(amount));
    if (is_free(fee) || (fee.isEmpty() && is_free(price))) return translate("Free");
    if (has_price) return translate("Fee: %1").arg(ShownText::isolated(price));
    if (is_yes(fee) || (fee.isEmpty() && is_yes(price))) return translate("Fee");
    return fee.isEmpty() ? QString() : translate("Fee: %1").arg(ShownText::isolated(fee));
}

QString wheelchair_text(const QString &value) {
    if (value == QLatin1StringView("yes") || value == QLatin1StringView("designated"))
        return translate("Wheelchair accessible");
    if (value == QLatin1StringView("limited")) return translate("Limited wheelchair access");
    if (value == QLatin1StringView("no")) return translate("Not wheelchair accessible");
    return {};
}

/** `2 hours` in the language of the user. Everything else is left out, for many it isn't clear for whom it is. */
QString stay_text(const QString &value) {
    static const QRegularExpression time(QStringLiteral("^([1-9][0-9]{0,2}) (minute|hour|day)s?$"));
    const QRegularExpressionMatch match = time.match(value.trimmed());
    if (!match.hasMatch()) return {};
    const int count = match.captured(1).toInt();
    const QString unit = match.captured(2);
    if (unit == QLatin1StringView("minute"))
        return translate("At most %1 minute", "At most %1 minutes", count).arg(count);
    if (unit == QLatin1StringView("hour")) return translate("At most %1 hour", "At most %1 hours", count).arg(count);
    return translate("At most %1 day", "At most %1 days", count).arg(count);
}

/** The text of OpenStreetMap. A space after each rule, so that the lines are broken there. */
QString hours_text(const QString &value) {
    static const QRegularExpression rule_end(QStringLiteral("\\s*;\\s*"));
    return known_text(value).replace(rule_end, QStringLiteral("; ")).trimmed();
}

/** A label with a name at the beginning, like `Smith, Jones & Co, High Street 5, Cardiff`. All as normalised words. */
struct NameInLabel {
    QString name;
    QString address; /**< What follows */
};

QString words_of(const QString &text) { return normalised_words(text).join(u' '); }

/** @brief The name can end at each of the commas */
std::vector<NameInLabel> possible_names(const QString &label) {
    std::vector<NameInLabel> ret{{.name = words_of(label), .address = {}}};
    for (qsizetype comma = label.indexOf(u','); comma >= 0; comma = label.indexOf(u',', comma + 1))
        ret.push_back({.name = words_of(label.left(comma)), .address = words_of(label.mid(comma + 1))});
    return ret;
}

/** @return How well a label fits to a point of interest, 0 if it is another one */
int compare_name(const PlaceIndex::Row &row, const std::vector<NameInLabel> &labels, double distance) {
    /* the place was found in this map before */
    constexpr double max_same_place = 5;
    const bool is_same_place = distance <= max_same_place;
    /* "Ivy Street, Cardiff" is the street and not the car park with its name. The label of a point of interest has the
     * street that it is in. */
    const auto fits_address = [&](const QString &address) {
        const QString street = words_of(row.street);
        return address.isEmpty() || is_same_place ||
               (!street.isEmpty() && QString(u' ' + address + u' ').contains(QString(u' ' + street + u' ')));
    };
    const auto is_in_label = [&](const QString &name) {
        const QString words = words_of(name);
        return !words.isEmpty() && std::ranges::any_of(labels, [&](const NameInLabel &label) {
            return label.name == words && fits_address(label.address);
        });
    };
    if (std::ranges::any_of(row.names, is_in_label)) return 3;
    if (is_in_label(row.brand)) return 2;
    /* what has no name is called by its kind, and there can be several car parks next to each other */
    return is_same_place && (is_in_label(row.operated_by) || is_in_label(kind_title(row.tag))) ? 1 : 0;
}

/** In meters. The label of the map isn't exactly where the index has the place. */
constexpr double max_name_distance = 50;

/** The same for a symbol without a name. A map has a large car park at its middle and its index perhaps at the
 * entrance, so it can be further away. But then nobody can tell it from the next car park, which has other prices. */
constexpr double max_nameless_distance = 10;
/** Two maps have rounded the position of the same thing */
constexpr double max_same_spot = 2;

/** Whether a row has the kind of a symbol. Another kind of map can have another symbol for the same thing. */
bool has_kind(const PlaceIndex::Row &row, const MapSymbol &symbol) {
    return row.item == symbol.type || (!row.tag.isEmpty() && row.tag == tag_of_symbol(symbol.type));
}

/** Whether a row has the name of a symbol. If one of both has one and the other one not they are different places. */
bool has_name(const PlaceIndex::Row &row, const MapSymbol &symbol) {
    if (symbol.name.isEmpty()) return row.names.isEmpty();
    const QString words = words_of(symbol.name);
    return std::ranges::any_of(row.names, [&](const QString &name) {
        return name == symbol.name || (!words.isEmpty() && words_of(name) == words);
    });
}

/** Whether a row is the place of another symbol, because that is closer to it */
bool belongs_to_another(const PlaceIndex::Row &row, const PlaceDetailsRequest &request) {
    const double distance = meters_between(request.position, row.position);
    return std::ranges::any_of(request.symbol->others, [&](const Point2i &other) {
        /* the same thing can also be in two maps, and both have drawn it */
        return meters_between(to_geo(projection_mg, other), row.position) + max_same_spot < distance;
    });
}

FoundPlace to_place(const PlaceIndex::Row &row, const PlaceRef &ref) {
    FoundPlace ret;
    ret.kind = FoundPlace::Kind::Poi;
    ret.ref = ref;
    ret.item = row.item;
    ret.tag = row.tag;
    ret.name = row.names.value(0);
    if (ret.name.isEmpty()) ret.name = row.brand.isEmpty() ? row.operated_by : row.brand;
    ret.address.district = row.district;
    ret.address.town = row.town;
    ret.context = ret.address.toString();
    ret.address.house_number = row.house_number;
    ret.address.street = row.street;
    /* without a number it is only the closest one */
    ret.address.near_street = !row.street.isEmpty() && row.house_number.isEmpty();
    ret.address.postal = row.postcode;
    ret.position = row.position;
    return ret;
}

/** The map shows the symbol. This is safer than the area of a package, whose border isn't that exact. */
bool has_drawn(const Map &map, const PlaceDetailsRequest &request) {
    return request.symbol && map.withDriver(request.symbol->map);
}

bool can_search(const Map &map, const PlaceDetailsRequest &request) {
    return map.driver().placeIndex() && (request.symbol || !request.name.isEmpty()) &&
           (!map.package() || has_drawn(map, request) || map.package()->contains(request.position));
}

/** Letters that have no picture, and one of Braille without dots */
bool is_blank_letter(char32_t c) { return c == 0x115f || c == 0x1160 || c == 0x2800 || c == 0x3164 || c == 0xffa0; }

/** @return What the user would dial, empty if that isn't sure */
QString number_to_dial(QString text) {
    /* the number after the slash is another one, or only its last digits */
    static const QRegularExpression separators(QStringLiteral("\\s*/\\s*|\\s+[%1]\\s+").arg(QString::fromUtf8(dashes)));
    static const QRegularExpression not_dialed(QStringLiteral("[^0-9]"));
    static const QRegularExpression zero_in_brackets(QStringLiteral("\\( *0([0-9 ]*)\\)"));
    /* there the zero belongs to the number, wherever the call comes from: Italy, San Marino, Ivory Coast, Congo */
    static const QRegularExpression keeps_zero(QStringLiteral("^(39|378|225|242)"));
    const auto digits = [&](QStringView part) { return part.toString().remove(not_dialed); };

    const QString prefix = text.startsWith(u'+')                      ? QStringLiteral("+")
                           : text.startsWith(QLatin1StringView("00")) ? QStringLiteral("00")
                                                                      : QString();
    const bool has_country = !prefix.isEmpty();
    text.remove(0, prefix.size());
    if (has_country && !keeps_zero.match(digits(text)).hasMatch()) {
        /* the zero is only for calls inside of the country */
        if (const QRegularExpressionMatch match = zero_in_brackets.match(text); match.hasMatch())
            text.replace(match.capturedStart(), match.capturedLength(), match.captured(1));
    }

    QString ret;
    qsizetype start = 0;
    for (const QRegularExpressionMatch &match : separators.globalMatch(text)) {
        ret += digits(QStringView(text).mid(start, match.capturedStart() - start));
        start = match.capturedEnd();
        const bool is_complete = ret.size() >= (has_country ? 10 : 9);
        if (is_complete) return match.captured().contains(u'/') ? prefix + ret : QString();
        const bool is_area = has_country ? ret.size() <= 7 : ret.startsWith(u'0') && ret.size() <= 6;
        const QString next = digits(QStringView(text).mid(start));
        if (!is_area || next.size() < 3 || next.startsWith(u'0')) return {};
    }
    return prefix + ret + digits(QStringView(text).mid(start));
}

}  // namespace

QString clean_text(const QString &text, int max_length) {
    QString ret;
    int marks = 0;
    bool is_visible = false;
    bool is_space = true; /* none at the beginning */
    for (qsizetype i = 0; i < text.size(); i++) {
        char32_t c = text[i].unicode();
        if (text[i].isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate()) {
            c = QChar::surrogateToUcs4(text[i], text[i + 1]);
            i++;
        }
        const QChar::Category category = QChar::category(c);
        /* some languages need these two inside of words */
        const bool is_joiner = c == 0x200c || c == 0x200d;
        if ((category == QChar::Other_Format && !is_joiner) || category == QChar::Other_Surrogate ||
            category == QChar::Other_PrivateUse || category == QChar::Other_NotAssigned)
            continue;
        if (QChar::isSpace(c) || category == QChar::Other_Control || is_blank_letter(c)) {
            if (!is_space) ret += u' ';
            is_space = true;
            continue;
        }
        /* a pile of accents covers the lines around it */
        marks = QChar::isMark(c) ? marks + 1 : 0;
        if (marks > 4) continue;
        if (ret.size() >= max_length) return ret.trimmed() + QChar(0x2026);
        ret += QChar::fromUcs4(c);
        is_space = false;
        if (!is_joiner && marks == 0) is_visible = true;
    }
    return is_visible ? ret.trimmed() : QString();
}

std::optional<Website> read_website(const QString &value) {
    /* several ones, a semicolon alone can also be a part of the address */
    static const QRegularExpression next_one(
        QStringLiteral("\\s*;\\s*(https?://|www\\.)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression scheme(QStringLiteral("^(https?://)+"), QRegularExpression::CaseInsensitiveOption);
    /* a colon after the name of a host is for the port */
    static const QRegularExpression other_scheme(QStringLiteral("^[^/?#.]*:"));
    constexpr qsizetype max_length = 1000;

    QString text = value.trimmed();
    if (text.size() > max_length) return std::nullopt;
    if (const qsizetype end = text.indexOf(next_one); end >= 0) text.truncate(end);
    /* Nobody types them. They are for something that looks like another address. */
    if (std::ranges::any_of(text, [](QChar c) {
            return c.isSpace() || c.category() == QChar::Other_Control || c.category() == QChar::Other_Format ||
                   c == u'\\';
        }))
        return std::nullopt;
    if (const QRegularExpressionMatch match = scheme.match(text); match.hasMatch())
        text = match.captured(1).toLower() + text.mid(match.capturedEnd());
    else if (other_scheme.match(text).hasMatch())
        return std::nullopt;
    else
        text.prepend(QLatin1StringView("https://"));

    const QUrl url(text, QUrl::TolerantMode);
    /* "https://tesco.com@evil.com" is the website of evil.com */
    if (!url.isValid() || !url.userInfo().isEmpty()) return std::nullopt;
    if (url.scheme() != QLatin1StringView("https") && url.scheme() != QLatin1StringView("http")) return std::nullopt;
    QString host = url.host(QUrl::FullyEncoded).toLower();
    /* A name on the internet. An address with numbers is often a device at home, like the router. */
    static const QRegularExpression name(
        QStringLiteral("^([a-z0-9_]([a-z0-9_-]*[a-z0-9_])?\\.)+[a-z]([a-z0-9-]*[a-z0-9])\\.?$"));
    if (host.size() > 253 || !name.match(host).hasMatch()) return std::nullopt;
    if (host.startsWith(QLatin1StringView("www.")) && host.count(u'.') > 1) host = host.mid(4);
    if (url.port() >= 0) host += u':' + QString::number(url.port());
    return Website{.host = host, .address = url.toString(QUrl::FullyEncoded)};
}

std::vector<PhoneNumber> read_phones(const QString &value) {
    static const QRegularExpression separators(QStringLiteral("[;,]"));
    /* perhaps with a remark, "(option 1)" */
    static const QRegularExpression phone(
        QStringLiteral("^(\\+?[0-9 ()./%1]*[0-9])\\s*(\\([^()0-9+][^()]*\\))?$").arg(QString::fromUtf8(dashes)));
    std::vector<PhoneNumber> ret;
    for (const QString &part : value.split(separators, Qt::SkipEmptyParts)) {
        const QString text = clean_text(part, 60);
        const QRegularExpressionMatch match = phone.match(text);
        if (!match.hasMatch()) continue;
        const QString number = number_to_dial(match.captured(1));
        /* the longest one has 15 digits, with the code of the country */
        const qsizetype size = number.size() - (number.startsWith(u'+') ? 1 : 0);
        if (!number.isEmpty() && (size < 3 || size > 15)) continue;
        const bool is_known = std::ranges::any_of(ret, [&](const PhoneNumber &other) {
            return other.text == text || (!number.isEmpty() && other.number == number);
        });
        if (!is_known) ret.push_back({.text = text, .number = number});
    }
    return ret;
}

std::optional<double> read_power(const QString &value) {
    static const QRegularExpression power(
        QStringLiteral("^([0-9]{1,7})(?:[.,]([0-9]{1,3}))?\\s*(kw|w)?$"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = power.match(value.trimmed());
    if (!match.hasMatch()) return std::nullopt;
    double ret = QString(match.captured(1) + u'.' + match.captured(2) + u'0').toDouble();
    const QString unit = match.captured(3).toLower();
    /* no charger has 1,000 kW or more, but the smallest plug has more than 1 kW */
    if (unit == QLatin1StringView("w") || (unit.isEmpty() && ret >= 1000)) ret /= 1000;
    ret = std::round(ret * 10) / 10;
    return ret > 1 && ret < 1000 ? std::optional(ret) : std::nullopt;
}

std::vector<Connector> read_connectors(std::span<const PlaceIndex::Detail> details) {
    std::vector<Connector> ret;
    for (const Socket &socket : sockets) {
        const QString key = QLatin1StringView("socket:") + socket.key;
        const auto has_key = [&](const PlaceIndex::Detail &detail) {
            return detail.key == key || detail.key == key + QLatin1StringView(":output");
        };
        if (std::ranges::none_of(details, has_key)) continue;
        QString count, power;
        for (const PlaceIndex::Detail &detail : details) {
            if (detail.key == key)
                count = detail.value;
            else if (has_key(detail))
                power = detail.value;
        }
        add_connectors(ret, read_socket(socket, count, power));
    }
    std::ranges::stable_sort(ret, std::ranges::greater(), &Connector::power);
    return ret;
}

bool is_usually_open(const QString &tag) { return is_for_cars(tag); }

std::vector<DetailLine> detail_lines(const QString &tag, std::span<const PlaceIndex::Detail> details, bool has_words) {
    std::vector<DetailLine> ret;
    const auto add = [&](Kind kind, const QString &text, const QString &target = {}) {
        if (!text.isEmpty()) ret.push_back({.kind = kind, .text = text, .target = target});
    };
    const bool for_cars = is_for_cars(tag);
    const QLocale locale = number_locale();

    const auto add_plugs = [&] {
        for (const Connector &connector : read_connectors(details)) add(Kind::Connector, connector_text(connector));
    };
    const auto add_fee = [&] {
        add(Kind::Fee,
            fee_text(value_of(details, QLatin1StringView("fee")), value_of(details, QLatin1StringView("charge"))));
    };
    const auto add_capacity = [&] {
        if (const auto places = read_number(value_of(details, QLatin1StringView("capacity")), 99'999))
            add(Kind::Capacity,
                translate("%1 place", "%1 places", *places).arg(ShownText::withUsualDigits(locale.toString(*places))));
    };

    add(Kind::Private, restriction_text(value_of(details, QLatin1StringView("access"))));
    if (tag == QLatin1StringView("amenity=charging_station")) {
        const QString cars = value_of(details, QLatin1StringView("motorcar"));
        if (cars == QLatin1StringView("yes")) add(Kind::Vehicles, translate("For cars"));
        /* it is one for bicycles, or for boats */
        if (cars == QLatin1StringView("no")) add(Kind::Vehicles, translate("Not for cars"));
    }
    if (for_cars) {
        add_plugs();
        add_fee();
        const QString contactless = value_of(details, QLatin1StringView("payment:contactless"));
        if (contactless == QLatin1StringView("yes")) add(Kind::Payment, translate("Contactless payment"));
        if (contactless == QLatin1StringView("no")) add(Kind::Payment, translate("No contactless payment"));
        if (value_of(details, QLatin1StringView("access")) == QLatin1StringView("customers"))
            add(Kind::Customers, translate("Customers only"));
        add(Kind::Stay, stay_text(value_of(details, QLatin1StringView("maxstay"))));
        add_capacity();
        if (const QString network = known_text(value_of(details, QLatin1StringView("network"))); !network.isEmpty())
            add(Kind::Network, translate("Network: %1").arg(ShownText::isolated(network)));
    }
    const QString hours = hours_text(value_of(details, QLatin1StringView("opening_hours")));
    add(Kind::Hours, has_words ? readable_hours(hours, HoursFormat::ofUser()) : hours);
    add(Kind::Fuel, fuel_text(details));
    if (!for_cars) {
        add_plugs();
        add_fee();
    }
    constexpr std::size_t max_phones = 3;
    std::vector<PhoneNumber> phones = read_phones(value_of(details, QLatin1StringView("phone")));
    if (phones.size() > max_phones) phones.resize(max_phones);
    for (const PhoneNumber &phone : phones)
        add(Kind::Phone, phone.text, phone.number.isEmpty() ? QString() : QLatin1StringView("tel:") + phone.number);
    if (const auto website = read_website(value_of(details, QLatin1StringView("website"))))
        add(Kind::Website, website->host, website->address);
    add(Kind::Wheelchair, wheelchair_text(value_of(details, QLatin1StringView("wheelchair")).trimmed()));
    if (!for_cars) add_capacity();
    return ret;
}

QString detail_summary(
    const QString &tag, std::span<const PlaceIndex::Detail> details, bool has_words, bool has_state) {
    std::vector<DetailLine> lines = detail_lines(tag, details, has_words);
    if (has_state) {
        /* the state is there already, and a phone number isn't important enough to stand beside it */
        std::erase_if(lines, [](const DetailLine &line) {
            return line.kind == Kind::Hours || line.kind == Kind::Phone || line.kind == Kind::Website ||
                   line.kind == Kind::Wheelchair;
        });
    }
    if (lines.empty()) return {};
    QStringList parts;
    if (lines.front().kind == Kind::Private) parts << lines.front().text;
    if (!is_for_cars(tag)) {
        if (const std::size_t next = parts.size(); next < lines.size()) parts << lines[next].text;
        return ShownText::joined(parts, separator);
    }
    const bool is_for_others = value_of(details, QLatin1StringView("motorcar")) == QLatin1StringView("no");
    QStringList connectors;
    for (const DetailLine &line : lines) {
        if (line.kind == Kind::Vehicles && is_for_others) parts << line.text;
        if (line.kind == Kind::Connector) connectors << line.text;
    }
    if (!connectors.isEmpty()) parts << ShownText::joined(connectors, QStringLiteral(", "));
    for (const DetailLine &line : lines) {
        if (line.kind == Kind::Fee || line.kind == Kind::Customers) parts << line.text;
    }
    return parts.isEmpty() ? lines.front().text : ShownText::joined(parts, separator);
}

PlaceHours place_hours(const QString &value, const RegionPackage *package) {
    if (value.isEmpty() || !package) return {};
    return {.hours = OpeningHours::parse(value), .timezone = package->timezone, .build = package->build};
}

bool can_have_details(std::span<const Map> maps, const PlaceDetailsRequest &request) {
    return std::ranges::any_of(
        maps, [&](const Map &map) { return (request.ref && map.id() == request.ref.map) || can_search(map, request); });
}

PlaceDetails find_place_details(
    std::span<const Map> maps, const PlaceDetailsRequest &request, const std::atomic<bool> *canceled) {
    const SearchStop stop = SearchStop(canceled).within(request.time_limit);
    /* Only the index around a place has its row. That is fast, it is as if somebody looks for something nearby. */
    const auto rows_around = [&](const PlaceIndex &index, double distance = max_name_distance) {
        /* Also the private ones. The map shows them like all others, and without them the closest one would be the
         * public car park beside it. */
        const PlaceIndex::Nearest query{
            .center = request.position, .distance = distance, .limit = 200, .restricted = true};
        return index.nearest(query, stop).rows;
    };
    const auto read = [&](const Map &map, const PlaceRef &ref, const PlaceIndex::Row *row) {
        const qint64 id = ref.row;
        const PlaceIndex &index = *map.driver().placeIndex();
        PlaceDetails ret{
            .ref = ref,
            .place = row ? std::optional(to_place(*row, ref)) : std::nullopt,
            .details = index.details({&id, 1}, stop),
            .hours = {},
            .map_has_hours = index.hasHours(stop)};
        ret.hours = place_hours(value_of(ret.details, QLatin1StringView("hours")), map.package());
        return ret;
    };

    if (const Map map = find_map(maps, request.ref.map); map && map.driver().placeIndex()) {
        const std::vector<PlaceIndex::Row> rows = rows_around(*map.driver().placeIndex());
        const auto found = std::ranges::find(rows, request.ref.row, &PlaceIndex::Row::id);
        return read(map, request.ref, found == rows.end() ? nullptr : &*found);
    }
    if (request.symbol) {
        const double max_distance = request.symbol->name.isEmpty() ? max_nameless_distance : max_name_distance;
        for (const bool drawn : {true, false}) {
            for (const Map &map : maps) {
                if (!can_search(map, request) || has_drawn(map, request) != drawn) continue;
                std::vector<PlaceIndex::Row> rows = rows_around(*map.driver().placeIndex(), max_distance);
                std::erase_if(rows, [&](const PlaceIndex::Row &row) {
                    return !has_name(row, *request.symbol) || belongs_to_another(row, request);
                });
                /* the closest one is the first */
                auto found = std::ranges::find_if(
                    rows, [&](const PlaceIndex::Row &row) { return has_kind(row, *request.symbol); });
                /* a bakery that is also a cafe can be one of them in the tiles and the other one in the index */
                if (found == rows.end() && !request.symbol->name.isEmpty()) {
                    found = std::ranges::find_if(rows, [&](const PlaceIndex::Row &row) {
                        return meters_between(request.position, row.position) <= max_same_spot;
                    });
                }
                if (found != rows.end()) return read(map, {map.id(), found->id}, &*found);
            }
        }
        return {};
    }
    /* the map may be gone, or have another number because there is a new build of it */
    const std::vector<NameInLabel> labels = possible_names(request.name);
    for (const Map &map : maps) {
        if (!can_search(map, request)) continue;
        const PlaceIndex::Row *best = nullptr;
        int best_match = 0;
        const std::vector<PlaceIndex::Row> rows = rows_around(*map.driver().placeIndex());
        for (const PlaceIndex::Row &row : rows) {
            /* the closest one of the ones that fit equally well */
            const int match = compare_name(row, labels, meters_between(request.position, row.position));
            if (match > best_match) {
                best = &row;
                best_match = match;
            }
        }
        if (best) return read(map, {map.id(), best->id}, best);
    }
    return {};
}
