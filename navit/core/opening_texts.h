#pragma once

#include <chrono>
#include <vector>

#include <QDateTime>
#include <QLocale>
#include <QString>

#include "core/opening_hours.h"

/**
 * @file
 * @brief What the user reads about the opening hours of a place, in his language and with his clock
 *
 * All times are the ones at the place. Nothing is told if it isn't sure, see core/opening_hours.h.
 */

/** @brief How the user is used to see times and dates */
struct HoursFormat {
    /** For the days and months in a table */
    QLocale names = QLocale(QLocale::English);
    /** The same inside of a sentence. It is English as long as nobody has translated the sentences. */
    QLocale sentence = QLocale(QLocale::English);
    /** `18:00` or `6:00 PM`, and the first day of the week */
    QLocale clock = QLocale(QLocale::English, QLocale::UnitedKingdom);

    /** The language of Navit, and the clock of the system */
    static HoursFormat ofUser();
    QString time(QTime time) const;
};

/** @brief A short sentence, and its meaning for a colour. The sentence says everything, also without it. */
struct OpeningText {
    enum class Tone {
        None, /**< There is no text */
        Open,
        Soon, /**< It closes or opens soon */
        Closed
    };

    QString text;
    Tone tone = Tone::None;
    QString brief; /**< Only `Open` or `Closed`, for where there is no space for the #text */

    bool operator==(const OpeningText &) const = default;
};

/** @brief How long before a change its minutes are told */
constexpr std::chrono::minutes soon_time{30};

/** @brief Whether the place is open for at least a week. It can close at Christmas, but nobody has to know that in
 * summer. */
bool is_always_open(const OpeningState &state);
/** @brief `Open until 18:00`, `Closes in 20 min` or `Closed, opens tomorrow at 09:00`
 * @param state With #soon_time */
OpeningText opening_text(const OpeningState &state, const HoursFormat &format);
/**
 * @brief What somebody has to know who is on the way: `Closed when you arrive (19:40)`
 *
 * @param state At the time of the arrival, with #soon_time
 * @param shown_arrival The same time as the user sees it elsewhere
 * @return Nothing if the place is open then, for at least the #soon_time
 */
OpeningText arrival_text(const OpeningState &state, QTime shown_arrival, const HoursFormat &format);

/** @brief The states of several places at the same moment. It finds each time zone only once. */
class OpeningTexts {
   public:
    explicit OpeningTexts(const QDateTime &now, HoursFormat format = HoursFormat::ofUser());

    /** @brief With #soon_time
     *
     * If the hours don't tell anything about 25 or 26 December or 1 January, they may differ on these days.
     */
    OpeningState state(const PlaceHours &place);
    OpeningText text(const PlaceHours &place) { return opening_text(state(place), m_format); }
    const PlaceClock &clockOf(const PlaceHours &place);
    const HoursFormat &format() const { return m_format; }
    const QDateTime &now() const { return m_now; }

   private:
    struct Clock {
        QString timezone;
        qint64 build;
        PlaceClock clock;
    };

    QDateTime m_now;
    HoursFormat m_format;
    std::vector<Clock> m_clocks;
};

/** @brief Whether a place belongs in a list. A place whose state isn't known needs a decision of its own. */
bool is_wanted(OpenFilter filter, const OpeningState &state);

/** @brief A line of the table with all hours */
struct HoursRow {
    enum class Kind {
        Today,
        Days,
        Season, /**< The days of the year. Its hours are in the lines below if there is no #hours. */
        Note    /**< Only a #label */
    };

    Kind kind = Kind::Days;
    QString label;
    QString hours; /**< Can have several lines */

    bool operator==(const HoursRow &) const = default;
};
/**
 * @brief The hours of today and the next days, then the ones of the other seasons, and what there is to know about them
 * @param original The text of OpenStreetMap, for the last line
 * @return Empty if the hours aren't known
 */
std::vector<HoursRow> hours_table(const PlaceHours &place, const QString &original, OpeningTexts &texts);

/**
 * @brief The text of OpenStreetMap with words instead of its codes: `Mon-Fri 09:00-17:00; public holidays closed`
 *
 * What is in quotes was written by hand and stays. The times stay as well, only the words are others.
 */
QString readable_hours(const QString &original, const HoursFormat &format);
