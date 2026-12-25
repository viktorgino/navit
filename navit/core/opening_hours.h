#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <span>
#include <vector>

#include <QDate>
#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QStringView>
#include <QTime>

/**
 * @file
 * @brief Whether a place is open now, until when, and its hours in this week
 *
 * This reads the value `hours` of a map package, which the map compiler has made of `opening_hours` of OpenStreetMap.
 * See docs/package.rst for the format. Strangers have written the map, so what isn't exactly in this format counts as
 * unknown. Nothing here is a guess.
 */

/**
 * @brief The time at the places of a package, for all questions about the same moment
 *
 * It looks up the time zone only once, so make one for the whole list and not one for each place.
 *
 * On the night when the clocks go back, an hour of the local time comes twice. The first one counts: a place that
 * closes at 1:30 has closed when that hour comes again. A time that is left out in spring is the moment of the change.
 */
class PlaceClock {
   public:
    /** All times are in seconds since 1970. The local ones are what a clock shows, as if that were UTC. */
    struct Offset {
        qint64 from; /**< UTC */
        qint64 seconds;
    };

    PlaceClock() = default; /**< Isn't known */
    /**
     * @param timezone Name of the zone of the places, see RegionPackage::timezone. An unknown one is never replaced by
     * the zone of the device.
     * @param build Of the package, see RegionPackage::build. A clock that is before it is wrong, for example on a board
     * without a battery.
     */
    PlaceClock(const QString &timezone, qint64 build, const QDateTime &now);

    /** Whether the local time is known */
    bool isKnown() const { return !m_offsets.empty(); }
    /** Whether it isn't known because the clock of the device is before the build of the package or far after it */
    bool isWrong() const { return m_wrong; }
    /** @return The date at the places, an invalid one if it isn't known */
    QDate today() const;
    /** @return What is added to UTC from when on, for a bit more than a year. Empty if the local time isn't known. */
    const std::vector<Offset> &offsets() const { return m_offsets; }

   private:
    friend class OpeningHours;

    struct Moment {
        qint64 utc;
        qint64 local; /**< Not the one that was asked for if the clock leaves that out */
    };

    Moment moment(qint64 local) const;

    std::vector<Offset> m_offsets; /**< See offsets() */
    qint64 m_now = 0;
    qint64 m_local = 0;
    bool m_wrong = false;
};

/** @brief What to tell about a place now */
struct OpeningState {
    enum class Kind { Unknown, Open, Closed };
    /** When it closes or opens next */
    struct Change {
        QDateTime time;   /**< In UTC, for a timer */
        QDate local_date; /**< What the clock at the place shows then. Midnight is 0:00 of the next day. */
        QTime local_time;
        int days = 0; /**< From today at the place: 1 is tomorrow */
    };

    Kind kind = Kind::Unknown;
    bool wrong_clock = false; /**< Unknown only because of the clock, the hours can still be shown */
    bool may_differ = false;  /**< The hours leave something out, like holidays */
    bool always = false;      /**< Open, and doesn't close within a year */
    bool soon = false;        /**< The change comes within the time that was asked for */
    /** Nothing if there is none within a year */
    std::optional<Change> change;
};

/** @brief One line of the table with the hours of a week: days one after the other that are the same */
struct OpeningDays {
    enum class Kind { Closed, AllDay, Hours };
    /** In a text that runs from right to left, each time has to be isolated, or "9:00 AM" gets mixed up */
    struct Range {
        QTime from;
        QTime to; /**< Not after #from if it is on the next day. Midnight is 0:00. */
        QString from_text;
        QString to_text;

        bool operator==(const Range &) const = default;
    };

    int first = Qt::Monday; /**< A Qt::DayOfWeek, for QLocale::standaloneDayName() */
    int last = Qt::Monday;
    bool today = false; /**< Whether today is one of them */
    Kind kind = Kind::Closed;
    std::vector<Range> ranges; /**< Only for the kind Hours. What goes on after midnight is at the day before. */
};

/** @brief The hours of a place */
class OpeningHours {
   public:
    OpeningHours() = default; /**< Unknown */
    /** @brief Read the value `hours`. It is unknown if anything in it is wrong. */
    static OpeningHours parse(QStringView text);

    bool isKnown() const { return !m_periods.empty(); }
    /** Whether they leave something out, like holidays */
    bool mayDiffer() const { return m_may_differ; }

    /** @param soon How long before the next change it is "soon" */
    OpeningState state(const PlaceClock &clock, std::chrono::seconds soon) const;
    /**
     * @brief The hours of this week, beginning with the first day of the week of the language
     *
     * @return Empty if they aren't known. Also if they aren't the same in the whole year and the date isn't known.
     */
    std::vector<OpeningDays> week(const PlaceClock &clock, const QLocale &locale) const;

   private:
    /** In minutes since the midnight at which a day begins. It is at most 24 hours long, so it can end on the next. */
    struct Shift {
        int from;
        int to;

        bool operator==(const Shift &) const = default;
    };
    struct Period {
        /* month * 100 + day. If the first one is later, the turn of the year is inside. */
        int from = 101;
        int to = 1231;
        std::array<int, 8> first_shift{}; /**< In #m_shifts, for each day since Monday. The last one is the end. */
    };

    bool readPeriod(QStringView text);
    std::span<const Shift> shiftsOf(qint64 day) const;
    std::optional<qint64> openUntil(qint64 local, qint64 limit) const;
    std::optional<qint64> nextOpening(qint64 local, qint64 limit) const;

    std::vector<Period> m_periods; /**< The last one that has a day counts */
    std::vector<Shift> m_shifts;
    bool m_may_differ = false;
};
