#pragma once

#include <optional>

#include <QString>
#include <QStringView>
#include <QUrl>

#include "core/geo_coord.h"

/**
 * @file
 * @brief Coordinates as people write them or copy them from somewhere else
 *
 * This is for what the user types. parse_coordinate() is for files: it takes two plain numbers as longitude and
 * latitude, people mean it the other way round. Nothing here writes to the log, and the time is limited for any text.
 */

/**
 * @brief Read a text that is a coordinate and nothing else
 *
 *  - `51.48, -3.18`, `51.48 -3.18`, `(51,48; -3,18)`: latitude first, except if it can't be one
 *  - `51.48N 3.18W`, `N 51.48° W 3.18°`, `lat 51.48 lon -3.18`: in any order
 *  - `51°28'48.5"N 3°10'48"W`, `51° 28.8' N, 3° 10.8' W`, `51 28 48 N 3 10 48 W`
 *  - `@51.48,-3.18,17z`, as in the address of Google Maps, and all of them in quotes or brackets
 *  - `utm30n:487500 5703600`: meters in the UTM grid, see projection_from_text()
 *
 * Two whole numbers without anything that tells what they are aren't a coordinate.
 *
 * @param o_is_east Whether the letter O means east, like in German. In French and Spanish it means west, so without
 * this a text with it isn't understood.
 */
std::optional<GeoCoord> read_coordinates(QStringView text, bool o_is_east = false);

/** @brief What a link to a map says about a place. All texts are from somebody else, see clean_text(). */
struct LinkedPlace {
    std::optional<GeoCoord> position = {};
    /** The #position is only what the link shows around the place with the name #text. The view of a route isn't used:
     * nobody wants to go to the middle between its start and its destination. */
    bool is_view = false;
    /** What to search for if there is no position: from the link, otherwise what was written around it. Can be empty,
     * for example for a short link. */
    QString text = {};
    /** What the link calls the place at the #position. Empty if it only has the position. */
    QString name = {};
    /** The link describes a route, and this is only its destination */
    bool is_route = false;
    /** It is a short link: only this website knows what it means, see LinkLookup. There can be a #text nevertheless, if
     * something was written around it. */
    QUrl lookup = {};
};

/**
 * @brief Read a `geo:` link, or one of a website with a map, that is the text or a part of it
 *
 * Only what is written in the link counts, nothing is loaded. If there are several ones, it is the first one that says
 * something about a place. Websites that aren't known only count if they name the
 * numbers `lat` and `lon`: some of them have the longitude first.
 *
 * @return Nothing if there is no link in the text
 */
std::optional<LinkedPlace> read_map_link(QStringView text);

/** @brief Who makes the short links of a website, like "Google". Empty if it isn't one that Navit asks. */
QString short_link_owner(const QUrl &link);

/**
 * @brief Whose website an address belongs to, if it may be asked where a short link of the same owner leads to
 *
 * That is a short list, and only with encryption. is_map_website() knows more of them, but these are only read.
 *
 * @return The same name as short_link_owner(), empty for all other websites
 */
QString link_owner(const QUrl &link);

/** @brief Whether an address belongs to one of the websites whose links read_map_link() knows */
bool is_map_website(const QUrl &link);
