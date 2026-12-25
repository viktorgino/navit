#pragma once

#include <QDateTime>
#include <QString>
#include <QTime>

#include "navit_core_export.h"

/**
 * @brief The hours in which a street isn't open for everybody
 *
 * The routing data doesn't tell why: a permit may be needed, or the street is only for residents or for who has a
 * destination there. What is told to the driver has to be true for all of them.
 */
struct NAVIT_CORE_EXPORT StreetClosure {
    enum class Reason {
        NoThroughTraffic,
        Permit, /**< Only with a permit. No package has this yet. */
    };

    Reason reason = Reason::NoThroughTraffic;
    bool active = true;           /**< When the vehicle gets there. If not, these are the next hours. */
    QDateTime from = {}, to = {}; /**< In UTC. Invalid if it is more than a day away, or if nobody knows the time. */
    QTime local_from = {};        /**< What the clock at the street shows then, also invalid */
    QTime local_to = {};
    /** Only if it isn't active: it is still closed before this time, and the vehicle gets there a bit later. Invalid if
     * it is open since the departure. Also in UTC and on the clock at the street. */
    QDateTime opened = {};
    QTime local_opened = {};

    bool operator==(const StreetClosure &) const = default;

    /** Whether the hours can be told: they are known, and it isn't the whole day */
    bool hasHours() const { return local_from.isValid() && local_to.isValid() && local_from != local_to; }

    /** @return For the driver, like "No through traffic 07:00-19:00". Short enough for one line on a small screen. */
    QString text() const;
    /**
     * @brief What to tell the driver when the hours begin before he is there, or when he gets there before they end
     *
     * @param is_avoided There is a new route that doesn't use the street, otherwise there is no other way
     * @return It tells `opened` if that is known, otherwise the beginning. Empty without both.
     */
    QString changeText(bool is_avoided) const;
};
