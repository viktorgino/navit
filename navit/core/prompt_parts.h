#pragma once

#include <QString>
#include <QStringList>

#include "core/maneuver.h"
#include "navit_core_export.h"

/** A distance as the voice says it, without decimals: 1.5 km are "one and a half kilometers" */
struct NAVIT_CORE_EXPORT SpokenDistance {
    static constexpr double feetPerMeter = 3.2808399, metersPerMile = 1609.344;
    enum class Unit { Meters, Kilometers, Feet, Miles };

    Unit unit = Unit::Meters;
    int quarters = 0; /**< Four times the number. Only a few parts of a kilometer or a mile are used. */

    /** @param roughly Like somebody who speaks: 200 instead of 180 meters. There is more time to read a number. */
    static SpokenDistance from(int meters, bool imperial, bool roughly = true);
    bool operator==(const SpokenDistance &) const = default;
};

/**
 * @brief The sentences of the old Navit, for languages that don't have the ones of PromptBuilder yet
 *
 * Translators have written them for 45 languages. They are put together from parts ("Turn %1$s%2$s
 * %3$s%4$s"), so not all of them are good. Where an old translation lacks a sentence, a similar one is used.
 */
class PromptParts {
   public:
    /** Whether the language that is loaded has enough of them for all situations */
    static bool areComplete();

    enum class When {
        Now,
        Ahead,   /**< In the distance */
        Unknown, /**< The time isn't told */
    };

    /** @param road After the maneuver, or its direction if there is only that. May be empty. */
    QString sentence(const RouteManeuver &maneuver, When when, SpokenDistance distance, const QString &road) const;
};
