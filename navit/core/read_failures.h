#pragma once

#include <QString>
#include <QStringList>

#include "navit_core_export.h"

/**
 * @brief Files of maps that couldn't be read although they are open, for example because their disk was removed
 *
 * Whoever reads a map only leaves out what is missing. MapSwapper looks here from time to time, and finds out whether
 * the whole map is gone. Can be used by any thread.
 */
namespace ReadFailures {

/** @brief Tell that the system couldn't read a file. Not for one that has the wrong content. */
NAVIT_CORE_EXPORT void report(const QString &file);

/**
 * @return All files since the last call. A MappedFile is there each time until it is closed, because its content
 * doesn't come back. Costs nearly nothing if there are none.
 */
NAVIT_CORE_EXPORT QStringList take();

}  // namespace ReadFailures
