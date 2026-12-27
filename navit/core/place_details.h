#pragma once

#include <atomic>
#include <chrono>
#include <optional>
#include <span>
#include <vector>

#include <QString>

#include "core/found_place.h"
#include "core/map_set.h"
#include "core/opening_hours.h"
#include "core/place_index.h"

/**
 * @file
 * @brief The details of a point of interest: opening hours, phone, website and so on
 *
 * Strangers have written all of these values, so each one is checked before the user sees it. What is missing or can't
 * be read is left out, nothing here is a guess. The texts have no characters that hide something or change the
 * direction, but they can have letters that mean something in HTML.
 */

struct RegionPackage;

/** @brief One line of the card of a place, in the language of the user */
struct DetailLine {
    enum class Kind {
        Private,   /**< Who may go there, if it isn't everybody */
        Vehicles,  /**< Which ones can be charged */
        Connector, /**< Of a charging station, there is one line for each kind of plug and power */
        Fuel,      /**< What a petrol station has */
        Hours,     /**< As in OpenStreetMap. It says nothing about now. */
        Fee,
        Payment,
        Customers, /**< Only they may park here */
        Stay,      /**< How long somebody may park */
        Network,
        Phone,
        Website,
        Wheelchair,
        Capacity
    };

    Kind kind = Kind::Hours;
    QString text;
    /** What the user can open: a `tel:` or a `https:` or `http:` address. It has only ASCII letters, and nothing else
     * than what the user has to see before a website is opened. Empty for the other kinds, and for a phone number that
     * may be another one than its text. */
    QString target;

    bool operator==(const DetailLine &) const = default;
};

/**
 * @brief Make the lines for the user, the most important ones first
 *
 * @param tag What the place is, see PlaceIndex::Row::tag. At a car park the price is more important than the hours.
 * @param has_words Write the opening hours with words instead of the codes of OpenStreetMap, see readable_hours()
 */
std::vector<DetailLine> detail_lines(
    const QString &tag, std::span<const PlaceIndex::Detail> details, bool has_words = false);
/**
 * @brief The lines in short, for a single one: `2 × CCS 50 kW, 4 × Type 2 22 kW · Fee`. Empty if there are none.
 *
 * @param has_state Something else tells whether the place is open now, so this doesn't have the hours
 */
QString detail_summary(
    const QString &tag, std::span<const PlaceIndex::Detail> details, bool has_words = false, bool has_state = false);
/** @brief Whether everybody expects that such a place is always open. Then its other details are more important, but
 * somebody may still want to be sure. */
bool is_usually_open(const QString &tag);

/** @brief Read the detail `hours`
 * @param package Where it is from. Without one nobody knows the time at the place. */
PlaceHours place_hours(const QString &value, const RegionPackage *package);

#pragma region Values

/**
 * @brief A text of a stranger in one line, as the user would read it in the map
 *
 * Without control characters, marks for the direction and everything else that can't be seen but changes what one sees.
 * Empty if nothing can be seen.
 *
 * @param max_length More than that is replaced by an ellipsis
 */
QString clean_text(const QString &text, int max_length = 300);

/** @brief The host for the user, and the whole address of the website */
struct Website {
    /** Without `www.`. If it has other letters than ASCII it is in Punycode, because many of them look the same. */
    QString host;
    QString address;

    bool operator==(const Website &) const = default;
};
/** @return Nothing if it isn't an address of a website with a name that can be opened with `https` or `http`. The first
 * one if there are several. */
std::optional<Website> read_website(const QString &value);

struct PhoneNumber {
    QString text;
    /** Only digits, perhaps with a `+` at the beginning. Empty if nobody can tell from the text where it ends. */
    QString number;

    bool operator==(const PhoneNumber &) const = default;
};
/** @return Only what looks like a phone number. Each one once. */
std::vector<PhoneNumber> read_phones(const QString &value);

struct Connector {
    QString name;                /**< In the language of the user, like `CCS` or `Type 2` */
    std::optional<int> count;    /**< Nothing if it isn't known */
    std::optional<double> power; /**< In kW */

    bool operator==(const Connector &) const = default;
};
/** @return The most powerful ones first. Kinds that aren't known are left out, and so is a power that the plug can't
 * have. */
std::vector<Connector> read_connectors(std::span<const PlaceIndex::Detail> details);
/** @brief Read `22 kW`, `22kw`, `22` or `22000`
 * @return Kilowatts, nothing if it isn't the power of a charger */
std::optional<double> read_power(const QString &value);

#pragma endregion

/** @brief A place that the map shows with a symbol or a name, for somebody who has tapped it */
struct MapSymbol {
    ItemType type;
    QString name;            /**< All of it, also if the map only shows a part. Can be empty. */
    Point2i position;        /**< `projection_mg` */
    MapId map = MapId::None; /**< The one that it was read from. It can be gone by now. */
    /** The other ones nearby with the same type and the same name, usually without any. An index may only have the
     * place of one of them. Positions like the one above. */
    std::vector<Point2i> others = {};
    QString icon = {}; /**< Only for ItemType::isCustomPoi() */

    bool operator==(const MapSymbol &) const = default;
};

/** @brief The place that somebody wants to know more about */
struct PlaceDetailsRequest {
    PlaceRef ref; /**< If it is known */
    GeoCoord position;
    /** The name or the whole label. Without a #ref it has to be a point of interest with this name near the position.
     */
    QString name;
    /** Only this symbol: the place needs the same type and the same name, or neither of both has a name. The other
     * places nearby are never meant, and nothing is found if the place belongs to one of MapSymbol::others. Used
     * instead of the #name. */
    std::optional<MapSymbol> symbol = {};
    /** With the time to open the file on a slow disk */
    std::chrono::milliseconds time_limit{3000};
};

/** @brief What the maps know about a place. Everything is empty if they don't have it. */
struct PlaceDetails {
    PlaceRef ref;
    /** What it is and where, to be shown. The #details say if it isn't for everybody. */
    std::optional<FoundPlace> place;
    std::vector<PlaceIndex::Detail> details;
    PlaceHours hours; /**< Unknown if the map doesn't have them in the form of OpeningHours */
    /** See PlaceIndex::hasHours() */
    bool map_has_hours = false;
};

/** @return Whether find_place_details() can find something in these maps, without reading them */
bool can_have_details(std::span<const Map> maps, const PlaceDetailsRequest &request);
/**
 * @brief Read the details of a place, or look for it by its position and name
 *
 * It reads from the disk, see SearchService::findDetails().
 *
 * @param maps The ones for MapUse::Search
 */
PlaceDetails find_place_details(
    std::span<const Map> maps, const PlaceDetailsRequest &request, const std::atomic<bool> *canceled = nullptr);
