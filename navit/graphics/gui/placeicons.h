#pragma once

#include <QString>
#include <QUrl>

#include "core/found_place.h"
#include "core/item_type.h"

class Layout;

/**
 * @file
 * @brief The icons for places in lists, on cards and on buttons
 *
 * A place has the pin that it also has on the map, in the colours of its layout, see place_pins.h. They change with the
 * layout, for example in the evening. What isn't a kind of place, like a street, has a symbol with a single colour,
 * which is the one of the text beside it.
 */

/** @param name In the folder `assets` of the interface, without the ending */
QUrl icon_asset(const char *name);

/**
 * @brief Get the pin for a kind of place. There is always one.
 *
 * @param layout The one of the map, `nullptr` if there is none yet
 * @param tag What the place is, like `amenity=fuel`. Only needed if the map doesn't show its type. Can be empty.
 * @param custom_icon The one of the item itself, see ItemType::isCustomPoi()
 * @return A file if the layout has one instead of a pin
 */
QUrl icon_of_kind(Layout *layout, ItemType type, const QString &tag, const QString &custom_icon = {});

/** @return Empty for a saved place, which can be anything */
QUrl icon_of_place(Layout *layout, const FoundPlace &place);
