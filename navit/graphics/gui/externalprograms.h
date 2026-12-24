#pragma once

#include <QString>

/** @brief Whether the system has a program that opens an address like `https:` or `tel:` */
namespace ExternalPrograms {

/** Whether there can be other programs beside Navit. On a device without a window system there is only this one. Has to
 * be called by the thread of the user interface. */
bool canShow();
/**
 * @brief Whether a program is registered for a scheme
 *
 * It can read some small files, so it isn't for the thread of the user interface.
 *
 * @param scheme In small letters, without the colon
 */
bool exist(const QString &scheme);

}  // namespace ExternalPrograms
