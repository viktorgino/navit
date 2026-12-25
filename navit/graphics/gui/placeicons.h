#pragma once

#include <QString>
#include <QUrl>

#include "core/item_type.h"

/**
 * @file
 * @brief The icons for places in lists and on buttons
 *
 * They have a single colour, which is the one of the text beside them. The map has icons of its own.
 */

/** @param name In the folder `assets` of the interface, without the ending */
QUrl icon_asset(const char *name);

/** @param tag What the place is, like `amenity=fuel`
 * @return The one for all other places if there is none */
QUrl icon_of_tag(const QString &tag);

/** @brief The tag for a place of a map without tags. Empty if none of them has the same icon. */
QString tag_of_type(ItemType type);
