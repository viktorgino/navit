#pragma once

#include <optional>
#include <span>

#include <QString>
#include <QStringList>
#include <QStringView>

#include "point2i.h"

/**
 * @brief Compare two house numbers like somebody who walks along the street: 2, 2a, 10, 10-12
 *
 * It is the same for other texts with numbers, so "flat 2" is before "flat 10". There is an order for any texts.
 *
 * @param a, b In the form of normalised_house_number(), so that `12A` and `12 a` are the same
 * @return Negative if `a` comes first, 0 if they are the same
 */
int compare_house_numbers(QStringView a, QStringView b);

/** @brief The house numbers along a line, of which only the ones at its ends are known */
struct HouseNumberRange {
    QString first; /**< The lower one, for example `12` or `12a` */
    QString last;
    int increment = 1;     /**< 2 if one side of the street has the odd or even numbers */
    bool with_ends = true; /**< Whether #first and #last are buildings that are on the line */
    bool reversed = false; /**< The line starts with the higher number */

    /** @param text A number, or two of them with a `-` in between. Nothing if it is empty. */
    static std::optional<HouseNumberRange> parse(const QString &text, int increment, bool with_ends);

    /** @return All numbers, beginning with the lowest one */
    QStringList numbers() const;
    /** Estimate where a number is. Nothing if the line is empty. */
    std::optional<Point2i> position(const QString &number, std::span<const Point2i> line) const;
};
