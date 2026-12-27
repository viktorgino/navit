#pragma once

#include <optional>

#include <QRgb>

#include "core/signpost.h"
#include "navit_core_export.h"

/** Colours of a sign or of the number of a road, both can be read on each other */
struct SignColors {
    QRgb background, text;

    bool operator==(const SignColors &) const = default;
};

/**
 * @brief How the signs beside a road look like in a country
 *
 * @param country ISO 3166-1 numeric, like attr_country_id
 * @param road The kind of road that the sign belongs to: on it, or that one gets to on a slip road
 * @return A form without the colours of any country if this one isn't in the table
 */
NAVIT_CORE_EXPORT SignColors sign_colors(int country, RoadClass road);

/**
 * @brief How the number of a road looks like, on signs and on maps
 *
 * @return Nothing if it isn't known. The number is shown in the colours of what is around it then.
 */
NAVIT_CORE_EXPORT std::optional<SignColors> shield_colors(int country, RoadClass road);
