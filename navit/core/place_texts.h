#pragma once

#include <utility>

#include <QString>

#include "core/found_place.h"

/**
 * @file
 * @brief What the user reads about the results of a search, in his language
 *
 * Plain functions of plain values. The names come from the map: they can be long, and they can have letters that mean
 * something in HTML. Only line breaks are removed.
 *
 * place_kind(), place_where(), place_detail() and category_title() are only for the screen, see ShownText. The labels
 * are also saved and searched, so they have no invisible marks.
 */

/** @brief What a place is, like `Pharmacy` for `amenity=pharmacy`. Empty if there is no text for it. */
QString kind_title(const QString &tag);

/** @brief The tag for a place of a map without tags, or for a symbol of the map. Empty if there is none that surely
 * means the same. */
QString tag_of_type(ItemType type);

/** @brief The same with more kinds, only to say what a symbol of the map is: bus stops, telephones and so on
 *
 * The lists of places use the symbols of the map for them, and nobody goes to one that has no name. */
QString tag_of_symbol(ItemType type);

/** @brief Several places of a category, like `Petrol stations`
 * @param id See SearchCategory::id
 * @return Empty if there is no text for it */
QString category_title(const QString &id);
/** @brief `Petrol stations near Tenby`, or `Petrol stations nearby`
 * @param is_around_map Without a place it is around what the map shows, and not around the vehicle
 * @return Empty if there is no text for any of its ids */
QString category_title(const PlaceResults::Category &category, bool is_around_map = false);
/** @brief The kind of place that stands for a category, for its icon. Empty if the category isn't known. */
QString category_tag(const QString &id);

/** @brief The name of a result, or what it is if it has none */
QString place_name(const FoundPlace &place);
/**
 * @brief What a result is: `Pharmacy`, or `Cardiff · City` with its other name
 *
 * It begins with what the user has to know first: that the house number isn't in the map, or that the position is only
 * approximate. Empty if there is nothing to say, for example for a house.
 */
QString place_kind(const FoundPlace &place);
/** @brief What the user has to know about a result that was found for a link with a route. Empty for all others. */
QString link_notice(const FoundPlace &place);
/** @brief Where a result is: `Bute Street 8, Cardiff`, or `Near Bute Street, Cardiff` if the street is only the closest
 * one. Can be empty. */
QString place_where(const FoundPlace &place);
/**
 * @brief What tells a result from others with the same name: `Pharmacy · Bute Street 8, Cardiff`
 *
 * It is place_kind() and place_where(). What is missing in the map is left out, so this can be empty.
 */
QString place_detail(const FoundPlace &place);
/** @brief The name and the address, for the destination and the lists of the user */
QString place_label(const FoundPlace &place);

/** @brief Latitude and longitude in degrees, like `51.48160, -3.17910` */
QString position_text(const GeoCoord &position);

/** @brief The name and the rest of the label of a SavedPlace, which is only one text: "Zoo" and "Park Street 7, Town"
 */
std::pair<QString, QString> split_label(const QString &label);
