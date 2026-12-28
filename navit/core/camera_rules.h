#pragma once

#include "navit_core_export.h"

/** @brief Whether a driver may get warnings of speed cameras from his navigation system */
enum class CameraRule {
    Unknown, /**< Nothing reliable was found, or it isn't known in which country he is. Counts as forbidden. */
    Allowed,
    Forbidden,
    DangerZones, /**< Only longer parts of the street without the exact place, which Navit can't do. So it's the same.
                  */
};

/**
 * @brief Get the rule of a country
 *
 * The table with the sources is in docs/configuration/alerts.rst, both have to be changed together. It isn't legal
 * advice, and laws change.
 *
 * @param country ISO 3166-1 numeric like attr_country_id, 0 if it isn't known
 */
NAVIT_CORE_EXPORT CameraRule camera_rule(int country);

/** @brief Whether there is a source that says that it is allowed */
inline bool cameras_allowed(int country) { return camera_rule(country) == CameraRule::Allowed; }
