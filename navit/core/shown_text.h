#pragma once

#include <QString>
#include <QStringList>

#include "core/translations.h"

/**
 * @brief Texts for the screen that have parts with another direction, like an Arabic name in an English line
 *
 * Without help such a line is mixed up: the distance behind the name would be shown before it. So each part is put
 * between two invisible marks (U+2068 and U+2069) that keep it together. This is only for what is shown. What is saved,
 * searched, spoken, written to a file or given to another program never has these marks.
 *
 * Nothing at all is added as long as everything is written from left to right. The functions are thread-safe, and
 * usually nobody has to tell them the direction of the user interface.
 */
namespace ShownText {

/** @return A part of a line or of a sentence that keeps its own direction, like a name or a distance with its unit */
QString isolated(const QString &text, bool is_right_to_left = Translations::isRightToLeft());

/**
 * @brief Put parts that don't belong to a sentence into one line, in the direction of the user interface
 *
 * @param parts Empty ones are left out
 * @param separator With its spaces
 */
QString joined(
    const QStringList &parts, const QString &separator, bool is_right_to_left = Translations::isRightToLeft());

/**
 * @brief Put the parts of an address into one line, with commas
 *
 * It is one piece if all of it is written from left to right, so `Harbour Road, Bangor` looks the same in every
 * language. With a name in another direction it is like joined().
 */
QString address(const QStringList &parts, bool is_right_to_left = Translations::isRightToLeft());

/** @return What a line has to begin with that has the direction of the user interface, whatever comes behind it. Empty
 * if that is from left to right. */
QString mark(bool is_right_to_left = Translations::isRightToLeft());

/**
 * @brief Write a number, a date or a time of QLocale with the digits that everything else has
 *
 * For Arabic, Persian and Kurdish QLocale has other ones, but the speed, the distances, the road numbers and the times
 * of a trip have 0 to 9 in every language. Nobody should have to read both on the same line.
 */
QString withUsualDigits(QString text);

}  // namespace ShownText
