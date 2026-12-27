#pragma once

#include <optional>

#include <QDateTime>
#include <QLocale>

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

/** How the system shows a time: `18:00` or `6:00 PM`. The language of Navit can be another one. */
NAVIT_CORE_EXPORT QLocale locale();

/** Use this instead of the one of the system */
NAVIT_CORE_EXPORT void setLocale(const std::optional<QLocale> &locale);

}  // namespace Clock
