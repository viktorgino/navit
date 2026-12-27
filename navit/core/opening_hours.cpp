#include "core/opening_hours.h"

#include <algorithm>

#include <QRegularExpression>
#include <QTimeZone>
#include <QVarLengthArray>

namespace {

constexpr int day_minutes = 24 * 60;
constexpr int week_minutes = 7 * day_minutes;
constexpr qint64 day_seconds = 24 * 60 * 60;
/** A place that doesn't open for so long has no next opening. With 29 February. */
constexpr qint64 year_seconds = 366 * day_seconds;

/* More than any real place has: two ranges on each day, different in each month, need less than half of it */
constexpr int max_text = 4000;
constexpr int max_periods = 50;
constexpr int max_ranges = 400;

/** Nobody uses a map that is so old, but a clock can be so wrong */
constexpr int max_years = 10;

/** @brief Read a number at the beginning of a text and remove it. It has only the digits 0 to 9. */
std::optional<int> take_number(QStringView &text) {
    qsizetype size = 0;
    int ret = 0;
    while (size < text.size() && text[size] >= u'0' && text[size] <= u'9') {
        if (size == 5) return std::nullopt;
        ret = ret * 10 + (text[size++].unicode() - u'0');
    }
    if (size == 0 || (size > 1 && text[0] == u'0')) return std::nullopt;
    text = text.sliced(size);
    return ret;
}

bool take(QStringView &text, char16_t character) {
    if (!text.startsWith(QChar(character))) return false;
    text = text.sliced(1);
    return true;
}

/** @brief Read a day of the year like `0229` */
std::optional<int> take_date(QStringView &text) {
    constexpr std::array days = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (text.size() < 4) return std::nullopt;
    int ret = 0;
    for (const QChar digit : text.first(4)) {
        if (digit < u'0' || digit > u'9') return std::nullopt;
        ret = ret * 10 + (digit.unicode() - u'0');
    }
    text = text.sliced(4);
    const int month = ret / 100, day = ret % 100;
    if (month < 1 || month > 12 || day < 1 || day > days[month - 1]) return std::nullopt;
    return ret;
}

struct Range {
    int from;
    int to;
};
using Ranges = QVarLengthArray<Range, 32>;

/**
 * @brief Join what touches or overlaps, also over the end of the week
 *
 * So it makes no difference whether a night is written as one range or as two with midnight between them.
 */
void join(Ranges &ranges) {
    std::ranges::sort(ranges, {}, &Range::from);
    qsizetype size = 0;
    for (const Range &range : ranges) {
        if (size && range.from <= ranges[size - 1].to)
            ranges[size - 1].to = std::max(ranges[size - 1].to, range.to);
        else
            ranges[size++] = range;
    }
    ranges.resize(size);
    /* the last one can go on in the next week, where the first ones are again */
    while (ranges.size() > 1 && ranges.last().to >= ranges.first().from + week_minutes) {
        ranges.last().to = std::max(ranges.last().to, ranges.first().to + week_minutes);
        ranges.erase(ranges.cbegin());
    }
    if (!ranges.isEmpty() && ranges.last().to - ranges.last().from >= week_minutes) ranges = {{0, week_minutes}};
}

/** @return 0 on Monday. The day 0 was a Thursday. */
int weekday(qint64 day) { return int(((day + 3) % 7 + 7) % 7); }

/** @return Rounded down, also before 1970 */
qint64 day_of(qint64 seconds) {
    return (seconds - ((seconds % day_seconds) + day_seconds) % day_seconds) / day_seconds;
}

/** @return Month * 100 + day */
int date_of(qint64 day) {
    const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{day}}};
    return int(unsigned(date.month()) * 100 + unsigned(date.day()));
}

QDate to_date(qint64 day) { return QDate(1970, 1, 1).addDays(day); }

}  // namespace

#pragma region PlaceClock

PlaceClock::PlaceClock(const QString &timezone, qint64 build, const QDateTime &now) {
    /* A zone without a name would be the one of the device, and on Linux "ABC5" is one too: 5 hours behind UTC */
    static const QRegularExpression name(
        QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9_+-]{1,40}(/[A-Za-z0-9_+-]{1,40}){1,2}")));
    if (!name.match(timezone).hasMatch() || !now.isValid()) return;
    /* the last two digits only count the builds of a day */
    const QDate date(int(build / 1000000), int(build / 10000 % 100), int(build / 100 % 100));
    if (!date.isValid()) return;
    m_now = now.toSecsSinceEpoch();
    m_wrong = m_now < date.startOfDay(QTimeZone::UTC).toSecsSinceEpoch() ||
              m_now > date.addYears(max_years).startOfDay(QTimeZone::UTC).toSecsSinceEpoch();
    if (m_wrong) return;
    const QTimeZone zone(timezone.toLatin1());
    if (!zone.isValid()) return;

    /* QTimeZone can't list the changes of the clock on all systems, and some take several microseconds for each
     * question. The shortest time between two of them is the month of Ramadan in Morocco. */
    const auto offset = [&](qint64 time) {
        return qint64(zone.offsetFromUtc(QDateTime::fromSecsSinceEpoch(time, QTimeZone::UTC)));
    };
    constexpr qint64 step = 7 * day_seconds;
    qint64 time = m_now - 2 * day_seconds;
    m_offsets.push_back({time, offset(time)});
    for (const qint64 end = m_now + year_seconds + 2 * day_seconds; time < end; time += step) {
        const qint64 next = offset(time + step);
        if (next == m_offsets.back().seconds) continue;
        qint64 before = time, after = time + step;
        while (after - before > 1) {
            const qint64 middle = before + (after - before) / 2;
            (offset(middle) == next ? after : before) = middle;
        }
        m_offsets.push_back({after, next});
    }

    const auto current = std::ranges::upper_bound(m_offsets, m_now, {}, &Offset::from) - 1;
    m_offset = current->seconds;
    m_local = m_now + m_offset;
    /* in the hour that comes for the second time, everything of the first one is over */
    if (current != m_offsets.begin()) m_local = std::max(m_local, current->from + (current - 1)->seconds - 1);
}

QDate PlaceClock::today() const { return isKnown() ? to_date(day_of(m_local)) : QDate(); }

QDateTime PlaceClock::local() const {
    return isKnown() ? QDateTime::fromSecsSinceEpoch(m_now + m_offset, QTimeZone::UTC) : QDateTime();
}

/** @brief The first moment at which a clock at the places shows this time or a later one */
PlaceClock::Moment PlaceClock::moment(qint64 local) const {
    for (std::size_t i = 0;; i++) {
        const qint64 utc = local - m_offsets[i].seconds;
        if (i + 1 < m_offsets.size() && utc >= m_offsets[i + 1].from) continue;
        if (i == 0 || utc >= m_offsets[i].from) return {utc, local};
        return {m_offsets[i].from, m_offsets[i].from + m_offsets[i].seconds};
    }
}

#pragma endregion

#pragma region OpeningHours

OpeningHours OpeningHours::parse(QStringView text) {
    if (text.size() > max_text) return {};
    OpeningHours ret;
    ret.m_may_differ = text.endsWith(u'!');
    if (ret.m_may_differ) text.chop(1);
    for (bool more = true; more;) {
        const qsizetype end = text.indexOf(u'|');
        more = end >= 0;
        if (ret.m_periods.size() == max_periods || !ret.readPeriod(more ? text.first(end) : text)) return {};
        if (more) text = text.sliced(end + 1);
    }
    return ret;
}

bool OpeningHours::readPeriod(QStringView text) {
    Period period;
    const bool has_dates = text.contains(u':');
    if (has_dates) {
        const std::optional<int> from = take_date(text);
        if (!from || !take(text, u'-')) return false;
        const std::optional<int> to = take_date(text);
        if (!to || !take(text, u':')) return false;
        period.from = *from;
        period.to = *to;
    }
    else if (!m_periods.empty())
        return false; /* it would hide all periods before it, so whoever wrote it meant something else */

    Ranges ranges;
    /* only a season can be without a range, otherwise there is just something missing */
    for (bool more = !text.isEmpty() || !has_dates; more; more = take(text, u',')) {
        const std::optional<int> from = take_number(text);
        if (!from || !take(text, u'-')) return false;
        const std::optional<int> to = take_number(text);
        if (!to || *from >= week_minutes || *to <= *from || *to > *from + week_minutes) return false;
        if (ranges.size() == max_ranges) return false;
        ranges.push_back({*from, *to});
    }
    if (!text.isEmpty()) return false;
    join(ranges);

    /* What isn't longer than 24 hours belongs to the day on which it begins. Something longer is cut at midnight, so
     * that a season can begin and end on any day. */
    std::array<QVarLengthArray<Shift, 8>, 7> days;
    for (const auto &[from, to] : ranges) {
        for (int begin = from; begin < to;) {
            const int day = begin / day_minutes, midnight = day * day_minutes;
            const int end = to - from <= day_minutes ? to : std::min(to, midnight + day_minutes);
            days[day % 7].push_back({begin - midnight, end - midnight});
            begin = end;
        }
    }
    for (int day = 0; day < 7; day++) {
        std::ranges::sort(days[day], {}, &Shift::from);
        period.first_shift[day] = int(m_shifts.size());
        m_shifts.insert(m_shifts.end(), days[day].cbegin(), days[day].cend());
    }
    period.first_shift[7] = int(m_shifts.size());
    m_periods.push_back(period);
    return true;
}

/** @param day Since 1970
 * @return `nullptr` if it is in none, then it is closed */
const OpeningHours::Period *OpeningHours::periodOf(qint64 day) const {
    const auto has = [date = date_of(day)](const Period &period) {
        return period.from <= period.to ? date >= period.from && date <= period.to
                                        : date >= period.from || date <= period.to;
    };
    const auto period = std::find_if(m_periods.rbegin(), m_periods.rend(), has);
    return period == m_periods.rend() ? nullptr : &*period;
}

bool OpeningHours::hasOwnHours(const QDate &date) const {
    /* longer than the holidays of a small company, but shorter than each month */
    constexpr int max_days = 21;
    const Period *period = date.isValid() ? periodOf(date.toJulianDay() - to_date(0).toJulianDay()) : nullptr;
    if (!period) return false;
    /* about, a month counts as 31 days */
    const auto number = [](int day) { return day / 100 * 31 + day % 100; };
    const int length = number(period->to) - number(period->from) + (period->from <= period->to ? 0 : 12 * 31);
    return length < max_days;
}

std::span<const OpeningHours::Shift> OpeningHours::shiftsOf(qint64 day) const {
    const Period *period = periodOf(day);
    if (!period) return {};
    const int first = period->first_shift[weekday(day)], end = period->first_shift[weekday(day) + 1];
    return std::span(m_shifts).subspan(first, end - first);
}

/** @return When it closes, nothing if it is closed now. It is after the limit if it doesn't close before that. */
std::optional<qint64> OpeningHours::openUntil(qint64 local, qint64 limit) const {
    qint64 end = local;
    /* the shifts are sorted by their beginning, and the ones of yesterday can still go on */
    for (qint64 day = day_of(local) - 1; day * day_seconds <= end && end <= limit; day++) {
        for (const Shift &shift : shiftsOf(day)) {
            if (day * day_seconds + shift.from * 60 <= end) end = std::max(end, day * day_seconds + shift.to * 60);
        }
    }
    return end > local ? std::optional(end) : std::nullopt;
}

/** @param local It is closed then */
std::optional<qint64> OpeningHours::nextOpening(qint64 local, qint64 limit) const {
    for (qint64 day = day_of(local); day * day_seconds <= limit; day++) {
        for (const Shift &shift : shiftsOf(day)) {
            if (const qint64 from = day * day_seconds + shift.from * 60; from > local) return from;
        }
    }
    return std::nullopt;
}

OpeningState OpeningHours::state(const PlaceClock &clock, std::chrono::seconds soon) const {
    OpeningState ret;
    ret.may_differ = m_may_differ;
    ret.wrong_clock = isKnown() && clock.isWrong();
    if (!isKnown() || !clock.isKnown()) return ret;

    qint64 local = clock.m_local;
    const qint64 limit = local + year_seconds;
    std::optional<qint64> end = openUntil(local, limit);
    const bool open = end.has_value();
    ret.kind = open ? OpeningState::Kind::Open : OpeningState::Kind::Closed;
    while (true) {
        const std::optional<qint64> next = open ? end : nextOpening(local, limit);
        if (!next || *next > limit) {
            ret.always = open;
            return ret;
        }
        const PlaceClock::Moment moment = clock.moment(*next);
        /* The clock leaves out this time. If it has left out the change after it too, there is none: a shop that is
         * open from 2:10 to 2:40 doesn't open in this night. */
        if (moment.local != *next) {
            local = moment.local;
            end = openUntil(local, limit);
            if (end.has_value() == open) continue;
        }
        const qint64 day = day_of(moment.local);
        ret.change = {
            QDateTime::fromSecsSinceEpoch(moment.utc, QTimeZone::UTC), to_date(day),
            QTime::fromMSecsSinceStartOfDay(int(moment.local - day * day_seconds) * 1000),
            int(day - day_of(clock.m_local)), std::chrono::seconds(moment.utc - clock.m_now)};
        ret.soon = ret.change->left <= soon;
        return ret;
    }
}

/** Add a day to a table, or to its last line if that is the day before with the same hours */
void OpeningHours::addDay(std::vector<OpeningDays> &days, qint64 day) const {
    const std::span<const Shift> shifts = shiftsOf(day);
    const int number = weekday(day) + 1;
    OpeningDays line;
    line.first = line.last = number;
    if (shifts.size() == 1 && shifts[0] == Shift{0, day_minutes})
        line.kind = OpeningDays::Kind::AllDay;
    else if (!shifts.empty())
        line.kind = OpeningDays::Kind::Hours;
    if (line.kind == OpeningDays::Kind::Hours) {
        for (const auto &[from, to] : shifts)
            line.ranges.push_back({QTime(from / 60, from % 60), QTime(to / 60 % 24, to % 60)});
    }
    if (!days.empty()) {
        OpeningDays &before = days.back();
        const bool is_next = !before.today && before.last % 7 + 1 == number;
        if (is_next && before.kind == line.kind && before.ranges == line.ranges) {
            before.last = number;
            return;
        }
    }
    days.push_back(std::move(line));
}

/** @return How many days a weekday is after the first one of the week */
static int days_since(Qt::DayOfWeek first_day, qint64 day) { return (weekday(day) + 1 - first_day + 7) % 7; }

std::vector<OpeningDays> OpeningHours::week(const PlaceClock &clock, Qt::DayOfWeek first_day) const {
    const bool same_all_year = m_periods.size() == 1 && m_periods[0].from == 101 && m_periods[0].to == 1231;
    if (!isKnown() || (!clock.isKnown() && !same_all_year)) return {};
    const qint64 today = day_of(clock.m_local);
    const qint64 first = clock.isKnown() ? today : today - days_since(first_day, today);
    std::vector<OpeningDays> ret;
    for (qint64 day = first; day < first + 7; day++) {
        addDay(ret, day);
        if (clock.isKnown() && day == today) ret.back().today = true;
    }
    return ret;
}

std::vector<OpeningSeason> OpeningHours::otherSeasons(const PlaceClock &clock, Qt::DayOfWeek first_day) const {
    if (!isKnown() || !clock.isKnown()) return {};
    /* two periods can have the same hours, and what is in none of them is closed like one without any */
    const auto shifts = [&](const Period *period) {
        return period ? std::span(m_shifts).subspan(
                            period->first_shift[0], period->first_shift[7] - period->first_shift[0])
                      : std::span<const Shift>();
    };
    const auto is_same = [&](const Period *a, const Period *b) {
        if (a == b) return true;
        const std::span<const Shift> one = shifts(a), other = shifts(b);
        if (!std::ranges::equal(one, other)) return false;
        for (int i = 0; !one.empty() && i < 7; i++) {
            if (a->first_shift[i] - a->first_shift[0] != b->first_shift[i] - b->first_shift[0]) return false;
        }
        return true;
    };

    struct Found {
        const Period *period;
        OpeningSeason season;
        int count = 0;
        std::array<std::optional<qint64>, 7> weekdays; /**< One of each, in the order of the week */
    };
    std::vector<Found> found;
    const qint64 today = day_of(clock.m_local);
    const qint64 end = to_date(today).addYears(1).toJulianDay() - to_date(0).toJulianDay();
    const Period *now = periodOf(today);
    for (qint64 day = today + 1; day < end; day++) {
        const Period *period = periodOf(day);
        if (is_same(period, now)) continue;
        auto season = std::ranges::find_if(found, [&](const Found &other) { return is_same(other.period, period); });
        if (season == found.end()) season = found.insert(found.end(), {.period = period, .season = {}, .weekdays = {}});
        std::vector<OpeningSeason::Dates> &dates = season->season.dates;
        const QDate date = to_date(day);
        if (!dates.empty() && dates.back().last.addDays(1) == date)
            dates.back().last = date;
        else
            dates.push_back({date, date});
        season->count++;
        season->weekdays[days_since(first_day, day)] = day;
    }

    constexpr int most_of_the_year = 300;
    std::vector<OpeningSeason> ret;
    for (Found &season : found) {
        season.season.is_rest = found.size() == 1 && season.count > most_of_the_year;
        for (const std::optional<qint64> &day : season.weekdays) {
            if (day) addDay(season.season.days, *day);
        }
        ret.push_back(std::move(season.season));
    }
    return ret;
}

#pragma endregion
