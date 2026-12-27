#pragma once

#include <QList>
#include <QString>
#include <QStringList>

/** What kind of road something is, only as far as signs are different for it. See road_signs.h. */
enum class RoadClass {
    Unknown,
    Motorway,
    Trunk,   /**< The main roads between towns, like the primary routes in the United Kingdom */
    Primary, /**< Other important roads */
    Other,
};

/** The number of a road on a sign, like "A48" */
struct RoadNumber {
    QString text;
    RoadClass road = RoadClass::Unknown;

    bool operator==(const RoadNumber &) const = default;
};

/** What is on the signs where a road begins. Any part of it can be missing. */
struct Signpost {
    QString exit; /**< Number of the exit or the junction, like "33". Several ones have a '/' between them. */
    QList<RoadNumber> roads; /**< Where the road leads to, the same for the places. In the order of the sign. */
    QStringList places;
    RoadClass road = RoadClass::Unknown; /**< Where the sign stands, for its colours */
    int country = 0;                     /**< ISO 3166-1 numeric, 0 if it isn't known */

    bool isEmpty() const { return exit.isEmpty() && roads.isEmpty() && places.isEmpty(); }
    bool operator==(const Signpost &) const = default;
};
