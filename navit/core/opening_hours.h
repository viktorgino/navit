#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <span>
#include <vector>

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringView>
#include <QTime>

/**
 * @file
 * @brief Whether a place is open now, until when, and its hours in the next days and the rest of the year
 *
 * This reads the value `hours` of a map package, which the map compiler has made of `opening_hours` of OpenStreetMap.
 * See docs/package.rst for the format. Strangers have written the map, so what isn't exactly in this format counts as
 * unknown. Nothing here is a guess. What the user reads is made in core/opening_texts.h.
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
    /** @return What a clock at the places shows now, in Qt::UTC. An invalid one if it isn't known. */
    QDateTime local() const;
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
    qint64 m_offset = 0; /**< Of now */
    qint64 m_local = 0;  /**< In the hour that comes for the second time it is the end of the first one */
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
        std::chrono::seconds left{0};
    };

    Kind kind = Kind::Unknown;
    bool wrong_clock = false; /**< Unknown only because of the clock, the hours can still be shown */
    bool may_differ = false;  /**< The hours leave something out, like holidays */
    bool always = false;      /**< Open, and doesn't close within a year */
    bool soon = false;        /**< The change comes within the time that was asked for */
    /** Nothing if there is none within a year */
    std::optional<Change> change;
};

/** @brief Which places somebody is looking for */
enum class OpenFilter {
    None,
    Now,
    Always /**< Around the clock */
};

/** @brief One line of a table with the hours: days one after the other that are the same */
struct OpeningDays {
    enum class Kind { Closed, AllDay, Hours };
    struct Range {
        QTime from;
        QTime to; /**< Not after #from if it is on the next day. Midnight is 0:00. */

        bool operator==(const Range &) const = default;
    };

    int first = Qt::Monday; /**< A Qt::DayOfWeek, for QLocale::standaloneDayName() */
    int last = Qt::Monday;
    bool today = false; /**< It is only today */
    Kind kind = Kind::Closed;
    std::vector<Range> ranges; /**< Only for the kind Hours. What goes on after midnight is at the day before. */

    bool operator==(const OpeningDays &) const = default;
};

/** @brief A part of the next year in which the hours aren't the ones of today: a season, or some single days */
struct OpeningSeason {
    /** From the first to the last day */
    struct Dates {
        QDate first;
        QDate last;

        bool operator==(const Dates &) const = default;
    };

    std::vector<Dates> dates; /**< The next one first */
    bool is_rest = false;     /**< It is nearly all of the year, so today is something special */
    /** Beginning with the first day of the week. A weekday that these dates don't have is left out. */
    std::vector<OpeningDays> days;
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

    /** Whether somebody has thought of this day: it belongs to a few days with hours of their own, like Christmas */
    bool hasOwnHours(const QDate &date) const;

    /** @param soon How long before the next change it is "soon" */
    OpeningState state(const PlaceClock &clock, std::chrono::seconds soon) const;
    /**
     * @brief The hours of today and the next six days. Today has a line for itself.
     *
     * If the date isn't known it is any week, but only if all of them are the same.
     *
     * @param first_day Of the week. Only used if the date isn't known.
     * @return Empty if they aren't known
     */
    std::vector<OpeningDays> week(const PlaceClock &clock, Qt::DayOfWeek first_day) const;
    /** @brief The other hours in the next year, the ones that come next first. Empty if the date isn't known. */
    std::vector<OpeningSeason> otherSeasons(const PlaceClock &clock, Qt::DayOfWeek first_day) const;

    bool operator==(const OpeningHours &) const = default;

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

        bool operator==(const Period &) const = default;
    };

    bool readPeriod(QStringView text);
    const Period *periodOf(qint64 day) const;
    std::span<const Shift> shiftsOf(qint64 day) const;
    void addDay(std::vector<OpeningDays> &days, qint64 day) const;
    std::optional<qint64> openUntil(qint64 local, qint64 limit) const;
    std::optional<qint64> nextOpening(qint64 local, qint64 limit) const;

    std::vector<Period> m_periods; /**< The last one that has a day counts */
    std::vector<Shift> m_shifts;
    bool m_may_differ = false;
};

/** @brief The hours of a place with what is needed to compare them with the clock. They don't need the map. */
struct PlaceHours {
    OpeningHours hours;
    QString timezone; /**< Of its package, like the next one. See PlaceClock. */
    qint64 build = 0;

    bool operator==(const PlaceHours &) const = default;
};
