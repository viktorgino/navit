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
    int twelfths = 0; /**< Twelve times the number, there are thirds and quarters of a mile */

    static SpokenDistance from(int meters, bool imperial);
    bool operator==(const SpokenDistance &) const = default;
};

/**
 * @brief The sentences of the old Navit, for languages that don't have the ones of PromptBuilder yet
 *
 * Translators have written them for 45 languages. They are put together from parts ("Turn %1$s%2$s
 * %3$s%4$s"), so not all of them are good. Where an old translation lacks a sentence, a similar one is used, but never
 * one that says something wrong: a waypoint isn't called a destination, and a distance isn't left out.
 */
class PromptParts {
   public:
    /** Whether the language that is loaded has enough of them for all situations */
    static bool areComplete();

    PromptParts();

    /**
     * @param distance To the maneuver in meters, 0 if it has to be done now
     * @param imperial The distances are in meters nevertheless if the language doesn't have all of the texts for miles
     * @param road After the maneuver, or its direction if there is only that. May be empty.
     * @return Empty if there is no sentence for it
     */
    QString spoken(const RouteManeuver &maneuver, int distance, bool imperial, const QString &road) const;
    QString spokenBeginning(int distance, bool imperial) const;
    /** The number stands behind the sentence, so it can be the exact one and has the units of the user */
    QString shown(const RouteManeuver &maneuver, int distance, bool imperial, const QString &road) const;

   private:
    bool m_hasMiles;

    QString timeText(int distance, bool imperial) const;
};
