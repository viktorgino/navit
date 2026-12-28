#pragma once

#include <vector>

#include <QByteArray>
#include <QDate>
#include <QTime>

#include "core/position.h"
#include "navit_core_export.h"

/**
 * @brief Reads what GPS receivers send
 *
 * Uses the sentences GGA, RMC, VTG, GSA, GSV and ZDA of all satellite systems. The others are ignored.
 */
class NAVIT_CORE_EXPORT NmeaParser {
   public:
    /** @param ignoreChecksum Also use sentences with a checksum that is wrong or missing */
    explicit NmeaParser(bool ignoreChecksum = false) : m_ignoreChecksum(ignoreChecksum) {}

    /**
     * @brief Read a sentence, without anything that belongs to the next one
     *
     * @return Whether it is the first one that has a position for a new time, or says that there is none any more. More
     *         sentences for the same time can follow.
     */
    bool parse(QByteArrayView line);

    /** Get what is known now, without the sentences */
    const PositionRecord &current() const { return m_current; }

    /** Get what is known now, with the sentences since the last call of this */
    PositionRecord take();

    /** Get the time of day in a sentence, empty if it has none. Sentences with the same one belong together. */
    static QByteArray timeOf(QByteArrayView line);

   private:
    const bool m_ignoreChecksum;
    PositionRecord m_current{.fix = {.hasDirection = false}};
    QByteArray m_time;         /**< of the last position, as it is in the sentence */
    QDate m_date;              /**< of the last position */
    QByteArray m_sentences;    /**< since the last take() */
    int m_visible = 0;         /**< Satellites in the GSV sentences since the last position */
    bool m_newVisible = false; /**< The next GSV sentence is the first one for a position */

    bool hasPosition(const QByteArray &time, const GeoCoord &coord);
    bool hasNoPosition();
    void updateTimestamp();
};

/** Write sentences (GGA and RMC) for a position that wasn't received as NMEA */
NAVIT_CORE_EXPORT QByteArray to_nmea(const PositionRecord &record);
