#pragma once

#include <QDateTime>

#include "navit_core_export.h"

/**
 * @brief The clock of the device, for everything that depends on the time of the day
 *
 * Tests can stop it at any time. All functions are thread-safe.
 */
namespace Clock {

NAVIT_CORE_EXPORT QDateTime now(); /**< In UTC */

/** Stop it at this time, an invalid one lets it run again */
NAVIT_CORE_EXPORT void set(const QDateTime &time);

}  // namespace Clock
