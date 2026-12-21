#pragma once

#include <optional>
#include <span>

#include <QString>
#include <QStringList>

#include "point2i.h"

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
