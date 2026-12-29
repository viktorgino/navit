#include "core/opening_texts.h"

#include <algorithm>
#include <array>
#include <utility>

#include <QLatin1StringView>
#include <QRegularExpression>
#include <QStringList>

#include "core/clock.h"
#include "core/shown_text.h"
#include "core/translations.h"

using Translations::translate;
using namespace std::chrono_literals;

namespace {

/** Marks a text that is translated later, for xgettext */
constexpr const char *_n(const char *text) { return text; }

/** From here on the day of the week isn't enough */
constexpr int week_days = 7;
/** Nobody closes for so long because of a holiday */
constexpr int season_days = 28;

/** `18:00-02:00` with a longer line, and with spaces if the times have letters */
QString range_text(const OpeningDays::Range &range, const HoursFormat &format) {
    const QString from = format.time(range.from), to = format.time(range.to);
    const bool has_letters = std::ranges::any_of(from + to, [](QChar c) { return c.isLetter(); });
    if (has_letters) return ShownText::joined({from, to}, QStringLiteral(" \u2013 "));
    return from + QChar(0x2013) + to;
}

QString hours_text(const OpeningDays &days, const HoursFormat &format) {
    if (days.kind == OpeningDays::Kind::Closed) return translate("Closed");
    if (days.kind == OpeningDays::Kind::AllDay) return translate("Open 24 hours");
    QStringList ret;
    for (const OpeningDays::Range &range : days.ranges) ret << range_text(range, format);
    return ret.join(u'\n');
}

/** Like `1 March` */
QString date_text(const QDate &date, const QLocale &names) {
    /* What QDate::toString() needs for a day and a month, like "d. MMMM" */
    return ShownText::withUsualDigits(names.toString(date, translate("d MMMM")));
}

QString days_text(const OpeningDays &days, const HoursFormat &format) {
    const auto name = [&](int day) { return format.names.standaloneDayName(day, QLocale::ShortFormat); };
    if (days.first == days.last) return format.names.standaloneDayName(days.first);
    if ((days.last - days.first + week_days) % week_days == week_days - 1) return translate("Every day");
    return ShownText::joined({name(days.first), name(days.last)}, QStringLiteral(" \u2013 "));
}

int minutes_until(const OpeningState::Change &change) {
    /* 17:40:01 and 17:41:00 are both what a clock without seconds shows 20 and 19 minutes before 18:00 */
    return static_cast<int>(std::chrono::ceil<std::chrono::minutes>(change.left).count());
}

QString open_text(const OpeningState &state, const HoursFormat &format) {
    if (is_always_open(state)) return translate("Open 24 hours");
    const OpeningState::Change &change = *state.change;
    if (state.soon) return translate("Closes in %1 min").arg(minutes_until(change));
    const bool is_midnight = change.local_time == QTime(0, 0);
    if (is_midnight && change.days == 1) return translate("Open until midnight");
    const QString time = format.time(change.local_time);
    /* everybody understands which "02:00" that is in the evening */
    const bool is_tonight = change.left < 24h && change.local_time < QTime(6, 0);
    if (change.days == 0 || is_tonight) return translate("Open until %1").arg(time);
    const QString day = format.sentence.standaloneDayName(change.local_date.dayOfWeek(), QLocale::ShortFormat);
    if (is_midnight) return translate("Open 24 hours, closed from %1").arg(day);
    if (change.days == 1) return translate("Open until tomorrow at %1").arg(time);
    return translate("Open until %1 %2").arg(day, time);
}

QString closed_text(const OpeningState &state, const HoursFormat &format) {
    if (!state.change) return translate("Closed");
    const OpeningState::Change &change = *state.change;
    if (state.soon) return translate("Opens in %1 min").arg(minutes_until(change));
    const QString time = format.time(change.local_time);
    if (change.days == 0) return translate("Closed, opens at %1").arg(time);
    if (change.days == 1) return translate("Closed, opens tomorrow at %1").arg(time);
    if (change.days < week_days) {
        const QString day = format.sentence.standaloneDayName(change.local_date.dayOfWeek(), QLocale::ShortFormat);
        return translate("Closed, opens %1 %2").arg(day, time);
    }
    const QString date = date_text(change.local_date, format.sentence);
    return change.days < season_days ? translate("Closed, opens on %1").arg(date)
                                     : translate("Closed for the season, opens %1").arg(date);
}

/** @brief Whether the text tells that the place is open on a day that is a holiday nearly everywhere, and the hours
 * don't have a word about that day
 *
 * Who writes `Mo-Fr 09:00-17:00` mostly doesn't think of Christmas. Holidays without a fixed date and the ones of a
 * single country aren't known here.
 */
bool leaves_out_holiday(const OpeningHours &hours, const OpeningState &state, const QDate &today) {
    /* what is always open is the "24/7" of the map, it means the holidays as well */
    if (state.kind == OpeningState::Kind::Unknown || state.always) return false;
    int first = 0, last = 0; /* the days on which it is open, from today on */
    if (state.kind == OpeningState::Kind::Closed) {
        if (!state.change) return false;
        first = last = state.change->days;
    }
    else if (!is_always_open(state))
        last = std::max(0, state.change->days - (state.change->local_time == QTime(0, 0) ? 1 : 0));
    for (int day = first; day <= last; day++) {
        const QDate date = today.addDays(day);
        const bool is_holiday =
            (date.month() == 12 && (date.day() == 25 || date.day() == 26)) || (date.month() == 1 && date.day() == 1);
        if (is_holiday && !hours.hasOwnHours(date)) return true;
    }
    return false;
}

}  // namespace

HoursFormat HoursFormat::ofUser() {
    HoursFormat ret;
    ret.clock = Clock::locale();
    const QString language = Translations::languageOfUser();
    if (language.isEmpty()) return ret;
    ret.names = QLocale(language);
    if (!Translations::find("Open until %1").isEmpty()) ret.sentence = ret.names;
    return ret;
}

QString HoursFormat::time(QTime time) const {
    /* the one of the language "C" has seconds, that is what a small board without any settings has */
    QString format = clock.timeFormat(QLocale::ShortFormat);
    if (clock.language() == QLocale::C || format.contains(u's'))
        format = format.contains(u'a', Qt::CaseInsensitive) ? QStringLiteral("h:mm AP") : QStringLiteral("HH:mm");
    const QString ret = ShownText::withUsualDigits(clock.toString(time, format));
    /* so that `9:00` and its `AM` stay together, also in a text with the other direction */
    const bool is_right_to_left = clock.textDirection() == Qt::RightToLeft || Translations::isRightToLeft();
    return ShownText::isolated(ret, is_right_to_left);
}

bool is_always_open(const OpeningState &state) {
    return state.kind == OpeningState::Kind::Open && (!state.change || state.change->days >= week_days);
}

OpeningText opening_text(const OpeningState &state, const HoursFormat &format) {
    if (state.kind == OpeningState::Kind::Unknown) return {};
    const auto complete = [&](const QString &text) {
        return state.may_differ ? translate("%1 (may differ)").arg(text) : text;
    };
    const bool is_open = state.kind == OpeningState::Kind::Open;
    const QString text = is_open ? open_text(state, format) : closed_text(state, format);
    return {
        .text = complete(text),
        .tone = state.soon ? OpeningText::Tone::Soon
                : is_open  ? OpeningText::Tone::Open
                           : OpeningText::Tone::Closed,
        .brief = complete(
            state.soon ? text
            : is_open  ? translate("Open")
                       : translate("Closed"))};
}

OpeningText arrival_text(const OpeningState &state, QTime shown_arrival, const HoursFormat &format) {
    if (state.kind == OpeningState::Kind::Unknown) return {};
    const QString time = format.time(shown_arrival);
    const bool is_open = state.kind == OpeningState::Kind::Open;
    if (state.soon) {
        const char *text = is_open            ? state.may_differ ? _n("May close %1 min after you arrive (%2)")
                                                                 : _n("Closes %1 min after you arrive (%2)")
                                      : state.may_differ ? _n("May open %1 min after you arrive (%2)")
                                              : _n("Opens %1 min after you arrive (%2)");
        return {
            .text = translate(text).arg(minutes_until(*state.change)).arg(time),
            .tone = OpeningText::Tone::Soon,
            .brief = {}};
    }
    if (is_open) return {};
    const char *text = state.may_differ ? _n("May be closed when you arrive (%1)") : _n("Closed when you arrive (%1)");
    return {.text = translate(text).arg(time), .tone = OpeningText::Tone::Closed, .brief = {}};
}

#pragma region OpeningTexts

OpeningTexts::OpeningTexts(const QDateTime &now, HoursFormat format) : m_now(now), m_format(std::move(format)) {}

const PlaceClock &OpeningTexts::clockOf(const PlaceHours &place) {
    const auto found = std::ranges::find_if(
        m_clocks, [&](const Clock &clock) { return clock.build == place.build && clock.timezone == place.timezone; });
    if (found != m_clocks.end()) return found->clock;
    m_clocks.push_back({place.timezone, place.build, PlaceClock(place.timezone, place.build, m_now)});
    return m_clocks.back().clock;
}

OpeningState OpeningTexts::state(const PlaceHours &place) {
    if (!place.hours.isKnown()) return {};
    const PlaceClock &clock = clockOf(place);
    OpeningState ret = place.hours.state(clock, soon_time);
    ret.may_differ = ret.may_differ || leaves_out_holiday(place.hours, ret, clock.today());
    return ret;
}

#pragma endregion

bool is_wanted(OpenFilter filter, const OpeningState &state) {
    if (filter == OpenFilter::Always) return is_always_open(state);
    return filter == OpenFilter::None || state.kind == OpeningState::Kind::Open;
}

std::vector<HoursRow> hours_table(const PlaceHours &place, const QString &original, OpeningTexts &texts) {
    using Kind = HoursRow::Kind;
    if (!place.hours.isKnown()) return {};
    const HoursFormat &format = texts.format();
    const PlaceClock &clock = texts.clockOf(place);
    const Qt::DayOfWeek first_day = format.clock.firstDayOfWeek();

    std::vector<HoursRow> ret;
    for (const OpeningDays &days : place.hours.week(clock, first_day)) {
        ret.push_back(
            {days.today ? Kind::Today : Kind::Days,
             days.today ? translate("Today, %1").arg(format.names.standaloneDayName(days.first))
                        : days_text(days, format),
             hours_text(days, format)});
    }
    for (const OpeningSeason &season : place.hours.otherSeasons(clock, first_day)) {
        QStringList dates;
        for (const auto &[first, last] : season.dates) {
            const QString from = date_text(first, format.names);
            dates
                << (first == last
                        ? from
                        : ShownText::joined({from, date_text(last, format.names)}, QStringLiteral(" \u2013 ")));
        }
        HoursRow &title = ret.emplace_back();
        title.kind = Kind::Season;
        title.label = season.is_rest ? translate("On all other days") : ShownText::joined(dates, QStringLiteral(", "));
        if (season.days.size() == 1) {
            title.hours = hours_text(season.days.front(), format);
            continue;
        }
        for (const OpeningDays &days : season.days)
            ret.push_back({Kind::Days, days_text(days, format), hours_text(days, format)});
    }

    const auto add_note = [&](const QString &text) { ret.push_back({Kind::Note, text, {}}); };
    if (clock.isWrong())
        add_note(translate("The date of this device is wrong, so it isn't known whether the place is open now"));
    const QDateTime there = clock.local();
    /* both in whole seconds: the time of the device has milliseconds, and the one at the place hasn't */
    const qint64 offset = there.toSecsSinceEpoch() - texts.now().toSecsSinceEpoch();
    if (there.isValid() && offset != texts.now().toLocalTime().offsetFromUtc())
        add_note(translate("The times are the ones at the place. It is %1 there.").arg(format.time(there.time())));
    if (texts.state(place).may_differ) add_note(translate("The hours may differ, for example on public holidays"));
    if (!original.isEmpty()) add_note(QStringLiteral("OpenStreetMap: ") + ShownText::isolated(original));
    return ret;
}

QString readable_hours(const QString &original, const HoursFormat &format) {
    /* in quotes, or a word. "PH" and so on are always written like this, a "mo" is a mistake. */
    static const QRegularExpression words(QStringLiteral("\"[^\"]*\"?|24/7|[A-Za-z]+"));
    static const QStringList days{"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    static const QStringList months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const auto word_for = [&](const QString &word) -> QString {
        if (const qsizetype day = days.indexOf(word); day >= 0)
            return format.sentence.standaloneDayName(static_cast<int>(day) + 1, QLocale::ShortFormat);
        if (const qsizetype month = months.indexOf(word); month >= 0)
            return format.sentence.standaloneMonthName(static_cast<int>(month) + 1, QLocale::ShortFormat);
        if (word == QLatin1StringView("PH")) return translate("public holidays");
        if (word == QLatin1StringView("SH")) return translate("school holidays");
        if (word == QLatin1StringView("24/7")) return translate("open 24 hours");
        if (word == QLatin1StringView("off") || word == QLatin1StringView("closed")) return translate("closed");
        if (word == QLatin1StringView("sunrise")) return translate("sunrise");
        if (word == QLatin1StringView("sunset")) return translate("sunset");
        return word;
    };
    QString ret;
    qsizetype end = 0;
    for (const QRegularExpressionMatch &match : words.globalMatch(original)) {
        ret += QStringView(original).mid(end, match.capturedStart() - end);
        ret += word_for(match.captured());
        end = match.capturedEnd();
    }
    ret += QStringView(original).mid(end);
    return ret;
}
