#pragma once

#include <optional>
#include <span>
#include <vector>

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

/** @brief A house number like `12`, `12a` or `12bis` */
struct HouseNumber {
    int number = 0;
    QStringView letters = {};

    bool operator==(const HouseNumber &) const = default;
};

/** @brief One number of an entry in the map, or a range like `29-31` */
struct HouseNumbers {
    HouseNumber first;
    HouseNumber last; /**< Never lower than #first, which it is the same as if there is only one */

    enum class Fit {
        No,
        OtherSide, /**< Between the ends, but these are both even or both odd and the number isn't: 30 of 29-31 */
        Yes
    };
    Fit fitOf(const HouseNumber &number) const;
};

/**
 * @brief Take an entry apart that is for several houses
 *
 * Maps have `13 & 15`, `2, 8 & 14`, `1 to 8`, `51-49`, `14A/B` and so on. A slash isn't a range: in some countries it
 * is between two numbers of the same house.
 *
 * @param entry In the form of normalised_house_number(). What the result has points into it.
 * @return Without what isn't a number, so that is nothing for `4th Floor`. The others of `1, Spring Gardens` are there.
 */
std::vector<HouseNumbers> split_house_numbers(QStringView entry);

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
