#include <QElapsedTimer>
#include <QTest>
#include <QTimeZone>

#include <map>
#include <optional>
#include <random>
#include <vector>

#include "benchmark/allocations.h"
#include "core/opening_hours.h"
#include "sanitizers.h"

using namespace std::chrono_literals;
using Kind = OpeningState::Kind;

namespace {

constexpr qint64 build = 2026110102;
constexpr int week_minutes = 7 * 24 * 60;

OpeningHours read(const QString &hours) { return OpeningHours::parse(hours); }
QDateTime utc(const QString &text) { return QDateTime::fromString(text, Qt::ISODate); }

PlaceClock clockAt(const QString &time, const QString &zone = "Europe/London") { return {zone, build, utc(time)}; }

/** Like "open until Mon 17:00", with the time at the place. "!" at the end if it may differ. */
QString tell(const OpeningState &state) {
    static const std::map<Kind, QString> names = {
        {Kind::Unknown, "unknown"}, {Kind::Open, "open"}, {Kind::Closed, "closed"}};
    QString ret = names.at(state.kind);
    if (state.wrong_clock) ret += ", wrong clock";
    if (const auto &change = state.change) {
        const QDateTime local(change->local_date, change->local_time, QTimeZone::UTC);
        ret += " until " + QLocale::c().toString(local, change->days < 7 ? "ddd HH:mm" : "yyyy-MM-dd HH:mm");
    }
    else if (state.always)
        ret += " always";
    return state.may_differ ? ret + "!" : ret;
}

QString tell(const QString &hours, const QString &time, const QString &zone = "Europe/London") {
    return tell(read(hours).state(clockAt(time, zone), 0s));
}

/** The time of the next change in UTC */
QString changeOf(const QString &hours, const QString &time, const QString &zone) {
    const OpeningState state = read(hours).state(clockAt(time, zone), 0s);
    return (state.kind == Kind::Open ? "closes " : "opens ") +
           (state.change ? state.change->time.toString(Qt::ISODate) : "never");
}

/** The table like "Mon-Fri 09:00-17:30 | Sat-Sun closed", today has a "*" */
QString table(const std::vector<OpeningDays> &week) {
    QStringList ret;
    for (const OpeningDays &line : week) {
        QString text = QLocale::c().dayName(line.first, QLocale::ShortFormat);
        if (line.last != line.first) text += "-" + QLocale::c().dayName(line.last, QLocale::ShortFormat);
        if (line.today) text += "*";
        if (line.kind == OpeningDays::Kind::Closed) text += " closed";
        if (line.kind == OpeningDays::Kind::AllDay) text += " all day";
        for (qsizetype i = 0; const OpeningDays::Range &range : line.ranges)
            text += (i++ ? "," : " ") + range.from.toString("HH:mm") + "-" + range.to.toString("HH:mm");
        ret << text;
    }
    return ret.join(" | ");
}

QString tableOf(const QString &hours, const QString &time, Qt::DayOfWeek first_day = Qt::Monday) {
    return table(read(hours).week(clockAt(time), first_day));
}

/** The other seasons like "1225-1225: Fri closed" */
QString seasonsOf(const QString &hours, const QString &time, Qt::DayOfWeek first_day = Qt::Monday) {
    QStringList ret;
    for (const OpeningSeason &season : read(hours).otherSeasons(clockAt(time), first_day)) {
        QStringList dates;
        for (const auto &[first, last] : season.dates) dates << first.toString("MMdd") + "-" + last.toString("MMdd");
        ret << (season.is_rest ? "rest" : dates.join(',')) + ": " + table(season.days);
    }
    return ret.join(" / ");
}

/** The minutes that belong to each of the days, see SlowHours::minutesOf() */
std::vector<std::vector<bool>> minutesOf(const OpeningDays &line) {
    std::vector<bool> minutes(2 * 1440);
    if (line.kind == OpeningDays::Kind::AllDay) std::fill_n(minutes.begin(), 1440, true);
    for (const OpeningDays::Range &range : line.ranges) {
        const int from = range.from.msecsSinceStartOfDay() / 60000, to = range.to.msecsSinceStartOfDay() / 60000;
        for (int i = from; i < (to > from ? to : to + 1440); i++) minutes[i] = true;
    }
    return std::vector<std::vector<bool>>((line.last - line.first + 7) % 7 + 1, minutes);
}

/** The same range on each day */
QString daily(int from, int to) {
    QStringList ret;
    for (int day = 0; day < 7; day++) ret << QString("%1-%2").arg(day * 1440 + from).arg(day * 1440 + to);
    return ret.join(',');
}

/** What `hours` means, slow and simple: a list with all minutes of the week */
class SlowHours {
   public:
    struct Season {
        int from = 101, to = 1231;
        std::vector<std::pair<int, int>> ranges;
    };

    explicit SlowHours(const std::vector<Season> &seasons) {
        for (const Season &season : seasons) {
            std::vector<bool> open(week_minutes);
            for (const auto &[from, to] : season.ranges)
                for (int minute = from; minute < to; minute++) open[minute % week_minutes] = true;
            /* a night up to 24 hours belongs to the day on which it begins, otherwise each day to itself */
            Week week{season.from, season.to, std::vector<signed char>(week_minutes, closed)};
            for (int start = 0; start < week_minutes; start++) {
                if (!open[start]) continue;
                const bool begins = !open[(start + week_minutes - 1) % week_minutes];
                week.days[start] = std::max<signed char>(week.days[start], 0);
                if (!begins) continue;
                int length = 0;
                while (open[(start + length) % week_minutes]) length++;
                if (length > 1440) continue;
                for (int i = 0; i < length; i++)
                    week.days[(start + i) % week_minutes] = start % 1440 + i >= 1440 ? 1 : 0;
            }
            m_weeks.push_back(std::move(week));
        }
    }

    /** @return What belongs to a day, in minutes since its beginning. @param day Since 1970 */
    std::vector<bool> minutesOf(qint64 day) const {
        const QDate date = QDate(1970, 1, 1).addDays(day);
        const Week *season = seasonOf(date);
        std::vector<bool> ret(2 * 1440);
        for (int minute = 0; minute < 2 * 1440; minute++) ret[minute] = belongsTo(season, date, minute);
        return ret;
    }
    /** @param minute What the clock shows, as minutes since 1970 */
    bool isOpen(qint64 minute) const {
        const qint64 day = minute / 1440;
        if (day != m_day) {
            m_day = day;
            m_date = QDate(1970, 1, 1).addDays(day);
            m_season = seasonOf(m_date);
            m_season_before = seasonOf(m_date.addDays(-1));
        }
        return belongsTo(m_season, m_date, int(minute % 1440)) ||
               belongsTo(m_season_before, m_date.addDays(-1), int(minute % 1440 + 1440));
    }

   private:
    static constexpr signed char closed = -1;
    struct Week {
        int from, to;
        std::vector<signed char> days; /**< For each minute how many days ago the day was that it belongs to */
    };

    const Week *seasonOf(const QDate &date) const {
        const int day = date.month() * 100 + date.day();
        const Week *ret = nullptr;
        for (const Week &week : m_weeks) {
            bool inside = false;
            for (int i = week.from; !inside; i = i == 1231 ? 101 : i + 1) {
                inside = i == day;
                if (i == week.to) break;
            }
            if (inside) ret = &week;
        }
        return ret;
    }
    static bool belongsTo(const Week *week, const QDate &date, int minute) {
        const int in_week = ((date.dayOfWeek() - 1) * 1440 + minute) % week_minutes;
        return week && week->days[in_week] == minute / 1440;
    }

    std::vector<Week> m_weeks;
    mutable qint64 m_day = -1;
    mutable QDate m_date;
    mutable const Week *m_season = nullptr, *m_season_before = nullptr;
};

struct RandomHours {
    QString text;
    std::vector<SlowHours::Season> seasons;
};

RandomHours randomHours(std::mt19937 &random) {
    const auto number = [&](int from, int to) { return std::uniform_int_distribution(from, to)(random); };
    const auto date = [&] {
        static const std::vector<int> special = {101, 228, 229, 301, 328, 404, 1031, 1107, 1231};
        if (number(0, 2) == 0) return special[number(0, int(special.size()) - 1)];
        return number(1, 12) * 100 + number(1, 28);
    };
    RandomHours ret;
    QStringList periods;
    const int count = number(0, 2) ? 1 : number(1, 4);
    for (int i = 0; i < count; i++) {
        SlowHours::Season season;
        const bool has_dates = i > 0 || number(0, 3) == 0;
        if (has_dates) season = {date(), date(), {}};
        /* the opening times are often close to a change of the clocks */
        const auto minute = [&] {
            const int hour = number(0, 2) ? number(0, 23) : number(0, 4);
            return hour * 60 + (number(0, 1) ? number(0, 3) * 15 : number(0, 59));
        };
        const int kind = number(0, 9);
        if (kind == 0 && !has_dates)
            season.ranges.push_back({0, week_minutes});
        else if (kind < 6) {
            for (int day = 0; day < 7; day++) {
                if (number(0, 5) == 0) continue;
                const int from = minute(), length = number(0, 4) ? number(1, 900) : number(1, 1440);
                season.ranges.push_back({day * 1440 + from, day * 1440 + from + length});
                if (number(0, 3) == 0) season.ranges.push_back({day * 1440, day * 1440 + number(1, 200)});
                if (number(0, 5) == 0) season.ranges.push_back({day * 1440 + from + length, (day + 1) * 1440 + 1439});
            }
            std::erase_if(season.ranges, [](const auto &range) {
                return range.first >= week_minutes || range.second <= range.first;
            });
        }
        else if (kind < 9) {
            for (int j = number(1, 5); j > 0; j--) {
                const int from = number(0, 6) * 1440 + minute();
                season.ranges.push_back({from, from + (number(0, 1) ? number(1, 600) : number(1, week_minutes))});
            }
        }
        if (season.ranges.empty() && !has_dates) season.ranges.push_back({2220, 2340});
        std::ranges::shuffle(season.ranges, random);
        QStringList ranges;
        for (const auto &[from, to] : season.ranges) ranges << QString("%1-%2").arg(from).arg(to);
        const QString dates = QString("%1-%2:").arg(season.from, 4, 10, QChar('0')).arg(season.to, 4, 10, QChar('0'));
        periods << (has_dates ? dates : QString()) + ranges.join(',');
        ret.seasons.push_back(std::move(season));
    }
    ret.text = periods.join('|');
    return ret;
}

/** What the clock at a place shows in each minute of more than a year. It stands still while an hour is repeated. */
struct SlowClock {
    SlowClock(const char *name, const QDateTime &start) : zone(name), first(start.toSecsSinceEpoch() / 60) {
        const qint64 before = first - 2 * 1440;
        qint64 offset = 0, latest = 0;
        for (qint64 minute = before; minute < first + 400 * 1440; minute++) {
            /* all of them change the clock at a half or a full hour */
            if (minute % 30 == 0 || minute == before)
                offset = zone.offsetFromUtc(QDateTime::fromSecsSinceEpoch(minute * 60, QTimeZone::UTC)) / 60;
            latest = std::max(latest, minute + offset);
            if (minute >= first) shown.push_back(latest);
        }
    }
    QTimeZone zone;
    qint64 first;
    std::vector<qint64> shown;
};

/** Each day of the next year has the hours of its season, and the others have the ones of today */
void checkSeasons(
    const std::vector<OpeningSeason> &seasons, const SlowHours &slow, qint64 today, const QByteArray &what) {
    std::map<int, std::vector<bool>> others;
    for (qint64 day = today; day < today + 365; day++) {
        const QDate date = QDate(1970, 1, 1).addDays(day);
        std::map<int, std::vector<bool>> week;
        for (const OpeningSeason &season : seasons) {
            const bool has = std::ranges::any_of(
                season.dates, [&](const auto &dates) { return date >= dates.first && date <= dates.last; });
            if (!has) continue;
            QVERIFY2(week.empty(), what);
            for (const OpeningDays &line : season.days) {
                for (int i = 0; const std::vector<bool> &minutes : minutesOf(line))
                    week[(line.first - 1 + i++) % 7 + 1] = minutes;
            }
            QVERIFY2(week.contains(date.dayOfWeek()), what);
        }
        const std::vector<bool> expected = slow.minutesOf(day);
        if (week.empty())
            QVERIFY2(others.try_emplace(date.dayOfWeek(), expected).first->second == expected, what);
        else
            QVERIFY2(week.at(date.dayOfWeek()) == expected, what);
    }
}

}  // namespace

/** Whether a place is open, from the evaluated hours in a map package */
class TestOpeningHours : public QObject {
    Q_OBJECT

   private slots:
    void readsTheFormat_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<bool>("known");
        const auto good = [](const char *hours) { QTest::newRow(hours) << QString(hours) << true; };
        const auto bad = [](const char *hours) { QTest::newRow(hours) << QString(hours) << false; };
        good("540-1020,1980-2460");
        good("0-10080");
        good("0-10080!");
        good("10079-20159"); /* from the last minute of the week, for a week */
        good("1980-2460,540-1020,600-700");
        good("0401-1031:0-10080");
        good("1101-0229:540-1020");
        good("0229-0229:540-1020");
        good("0101-1231:");
        good("0101-1231:!");
        good("540-1020|1225-1226:|0101-0101:!");
        bad("");
        bad("!");
        bad("|");
        bad("540");
        bad("540-");
        bad("-1020");
        bad("540-1020,");
        bad(",540-1020");
        bad("540-1020,,1980-2460");
        bad("540-1020!!");
        bad("!540-1020");
        bad("540-1020!|1225-1225:");
        bad("540-1020|");
        bad("|540-1020");
        bad("540-1020|1980-2460");         /* the first one could never be used */
        bad("0401-1031:0-10080|540-1020"); /* the same */
        bad("540-540");
        bad("1020-540");
        bad("9960-120"); /* over the end of the week it is 9960-10200 */
        bad("10080-10200");
        bad("0-10081");
        bad("540-10621");
        bad("99999-100000");
        bad("540-99999999999999999999");
        bad("0540-1020");
        bad("00-1020");
        bad("+540-1020");
        bad("540--1020");
        bad("540 - 1020");
        bad(" 540-1020");
        bad("540-1020\n");
        bad("540.5-1020");
        bad("09:00-17:00");
        bad("24/7");
        bad("Mo-Fr 09:00-17:00");
        bad(":");
        bad(":540-1020");
        bad("0401:540-1020");
        bad("401-1031:540-1020");
        bad("0401-1031");
        bad("0401-1031:540-1020:");
        bad("0401-1031:540-1020,");
        bad("0401-1031:,");
        bad("0431-1031:540-1020");
        bad("0230-1031:540-1020");
        bad("0001-1031:540-1020");
        bad("0100-1031:540-1020");
        bad("1301-1031:540-1020");
        bad("04010-1031:540-1020");
        bad("0401-10310:540-1020");
        QTest::newRow("other digits") << QString::fromUtf8("\u0665\u0664\u0660-1020") << false;
        QTest::newRow("wide digits") << QString::fromUtf8("\uff15\uff14\uff10-1020") << false;
        QTest::newRow("a zero") << QString("540-1020") + QChar(0) << false;
        QTest::newRow("too long") << QStringList(2000, "540-1020").join(',') << false;
        QTest::newRow("too many ranges") << QStringList(900, "0-1").join(',') << false;
        QTest::newRow("too many seasons") << QStringList(60, "0101-1231:").join('|') << false;
        QString months;
        for (int month = 1; month <= 12; month++)
            months +=
                QString("|%1-%2:").arg(month * 100 + 1, 4, 10, QChar('0')).arg(month * 100 + 28, 4, 10, QChar('0')) +
                daily(540, 720) + "," + daily(780, 1020 + month);
        QTest::newRow("other hours in each month") << daily(540, 1020) + months << true;
    }
    void readsTheFormat() {
        QFETCH(QString, hours);
        QFETCH(bool, known);
        const OpeningHours result = read(hours);
        QCOMPARE(result.isKnown(), known);
        const PlaceClock clock = clockAt("2026-11-18T12:00:00Z");
        QCOMPARE(result.state(clock, 30min).kind != Kind::Unknown, known);
        QCOMPARE(result.week(clock, Qt::Monday).empty(), !known);
        if (known) QCOMPARE(result.mayDiffer(), hours.endsWith('!'));
    }

    /** Whatever is in the file, it can only be known or unknown */
    void survivesDamagedText() {
        std::mt19937 random(25);
        const auto number = [&](int to) { return int(random() % unsigned(to)); };
        const QString characters = "0123456789-,:|! \u0663";
        const PlaceClock clock = clockAt("2026-11-18T12:00:00Z");
        int known = 0;
        for (int i = 0; i < 20000; i++) {
            QString text = randomHours(random).text;
            for (int j = number(4); j >= 0 && !text.isEmpty(); j--) {
                const int at = number(int(text.size())), what = number(3);
                if (what == 0) text[at] = characters[number(int(characters.size()))];
                if (what == 1) text.remove(at, 1 + number(5));
                if (what == 2) text.insert(at, characters[number(int(characters.size()))]);
            }
            const OpeningHours hours = read(text);
            known += hours.isKnown();
            QCOMPARE(hours.state(clock, 30min).kind != Kind::Unknown, hours.isKnown());
            QVERIFY(hours.week(clock, Qt::Monday).size() <= 7);
            QVERIFY(hours.otherSeasons(clock, Qt::Monday).size() <= 50);
        }
        QVERIFY(known > 1000 && known < 19000);
    }

    /**
     * Opening hours of places in Wales, with what the map compiler should make of them. The results are written by hand
     * from the text. Most values of `hours` come from a small script, the ones with seasons were made shorter by hand.
     * Empty: they can't be evaluated. 2026-11-16 and 2027-07-05 are a Monday.
     */
    void realHours_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QStringList>("results"); /* time in UTC and result */
        const auto row = [](const char *text, const QString &hours, const QStringList &results) {
            QTest::newRow(text) << hours << results;
        };
        const QString nine_to_five = "540-1020,1980-2460,3420-3900,4860-5340,6300-6780";
        row("24/7", "0-10080", {"2026-11-18T03:00Z open always", "2027-07-11T23:00Z open always"});
        row("Mo-Fr 09:00-17:00; Sa off; Su off", nine_to_five,
            {"2026-11-16T08:59Z closed until Mon 09:00", "2026-11-16T09:00Z open until Mon 17:00",
             "2026-11-20T17:00Z closed until Mon 09:00", "2027-07-05T08:00Z open until Mon 17:00"});
        row("Mo-Su 07:00-22:00", "420-1320,1860-2760,3300-4200,4740-5640,6180-7080,7620-8520,9060-9960",
            {"2026-11-22T22:00Z closed until Mon 07:00", "2027-07-07T20:59Z open until Wed 22:00"});
        row("Mo-Sa 09:00-17:30; Su 10:00-16:00", "540-1050,1980-2490,3420-3930,4860-5370,6300-6810,7740-8250,9240-9600",
            {"2026-11-22T09:30Z closed until Sun 10:00", "2026-11-21T17:29Z open until Sat 17:30"});
        row("Mo-Su 00:00-24:00", "0-1440,1440-2880,2880-4320,4320-5760,5760-7200,7200-8640,8640-10080",
            {"2026-11-22T23:59Z open always"});
        row("Mo-Sa 06:00-00:00; Su 10:00-16:00", "360-1440,1800-2880,3240-4320,4680-5760,6120-7200,7560-8640,9240-9600",
            {"2026-11-21T23:59Z open until Sun 00:00", "2026-11-22T00:00Z closed until Sun 10:00",
             "2026-11-17T00:00Z closed until Tue 06:00"});
        row("Mo-Su 06:00-00:00", "360-1440,1800-2880,3240-4320,4680-5760,6120-7200,7560-8640,9000-10080",
            {"2026-11-22T23:30Z open until Mon 00:00", "2026-11-23T00:00Z closed until Mon 06:00"});
        row("closed", "0101-1231:", {"2026-11-18T12:00Z closed"});
        row("Mo-Sa 08:00-22:00; Su 10:00-16:00; PH 08:00-20:00",
            "480-1320,1920-2760,3360-4200,4800-5640,6240-7080,7680-8520,9240-9600!",
            {"2026-11-22T16:00Z closed until Mon 08:00!"});
        row("Mo-Tu 09:00-16:30; We 10:00-16:30; Th-Fr 09:00-16:30; Sa 09:00-12:00; Su closed",
            "540-990,1980-2430,3480-3870,4860-5310,6300-6750,7740-7920",
            {"2026-11-21T12:00Z closed until Mon 09:00", "2026-11-17T16:30Z closed until Wed 10:00"});
        row("Mo-Fr 09:00-13:00,15:30-17:30; Sa 09:00-13:00; Su 09:00-12:00",
            "540-780,930-1050,1980-2220,2370-2490,3420-3660,3810-3930,4860-5100,5250-5370,6300-6540,6690-6810,"
            "7740-7980,9180-9360",
            {"2026-11-16T13:00Z closed until Mon 15:30", "2026-11-22T11:00Z open until Sun 12:00"});
        row("Mo-Th 08:30-12:15,13:15-17:00; Fr 08:30-12:15,13:15-16:30; Sa Off Su Off",
            "510-735,795-1020,1950-2175,2235-2460,3390-3615,3675-3900,4830-5055,5115-5340,6270-6495,6555-6750",
            {"2026-11-20T16:29Z open until Fri 16:30", "2026-11-20T16:30Z closed until Mon 08:30"});
        row("Mo off; Tu 16:00-23:00; We-Th 12:00-15:00,17:00-23:00; Fr-Sa 12:00-23:00; Su 12:00-22:00",
            "2400-2820,3600-3780,3900-4260,5040-5220,5340-5700,6480-7140,7920-8580,9360-9960",
            {"2026-11-16T12:00Z closed until Tue 16:00", "2026-11-18T15:00Z closed until Wed 17:00",
             "2026-11-21T22:59Z open until Sat 23:00"});
        row("Su-Th 16:00-24:00, Fr,Sa 16:00-02:00",
            "960-1440,2400-2880,3840-4320,5280-5760,6720-7320,8160-8760,9600-10080",
            {"2026-11-21T01:59Z open until Sat 02:00", "2026-11-22T02:00Z closed until Sun 16:00",
             "2026-11-20T00:00Z closed until Fri 16:00", "2026-11-21T20:00Z open until Sun 02:00"});
        row("Su-Th 08:00-24:00; Fr-Sa 08:00-01:00",
            "480-1440,1920-2880,3360-4320,4800-5760,6240-7260,7680-8700,9120-10080",
            {"2026-11-21T00:30Z open until Sat 01:00", "2026-11-23T00:30Z closed until Mon 08:00"});
        row("Mo-We 12:00-22:30; Th 12:00-23:00; Fr 12:00-00:30; Sa 11:00-00:30; Su 12:00-23:30",
            "720-1350,2160-2790,3600-4230,5040-5700,6480-7230,7860-8670,9360-10050",
            {"2026-11-21T00:29Z open until Sat 00:30", "2026-11-21T00:30Z closed until Sat 11:00"});
        row("Mo-Th 07:00-00:00; Fr 16:00-00:00; Sa 12:00-00:00; Su 00:00-01:00,12:00-23:30",
            "420-1440,1860-2880,3300-4320,4740-5760,6720-7200,7920-8640,8640-8700,9360-10050",
            {"2026-11-21T23:59Z open until Sun 01:00", "2026-11-22T00:30Z open until Sun 01:00"});
        row("Mo-Th 00:00-01:00,17:00-00:00; Fr 00:00-01:00,17:00-00:00; Sa-Su 00:00-02:00,17:00-00:00",
            "1020-1500,2460-2940,3900-4380,5340-5820,6780-7320,8220-8760,9660-10140",
            {"2026-11-16T00:30Z open until Mon 01:00", "2026-11-22T23:00Z open until Mon 01:00",
             "2026-11-22T01:30Z open until Sun 02:00"});
        row("Mo-Th 08:00-24:00; Fr-Sa 08:00-25:00; Su 08:00-12:00",
            "480-1440,1920-2880,3360-4320,4800-5760,6240-7260,7680-8700,9120-9360",
            {"2026-11-22T00:59Z open until Sun 01:00", "2026-11-22T12:00Z closed until Mon 08:00"});
        row("Mo-Su 10:00-02:00", "600-1560,2040-3000,3480-4440,4920-5880,6360-7320,7800-8760,9240-10200",
            {"2026-11-16T01:00Z open until Mon 02:00", "2026-11-22T23:00Z open until Mon 02:00"});
        row("Mo-Su 09:00-09:00", "540-1980,1980-3420,3420-4860,4860-6300,6300-7740,7740-9180,9180-10620",
            {"2026-11-16T09:00Z open always"});
        row("Mo-Sa 12:00-01:00", "720-1500,2160-2940,3600-4380,5040-5820,6480-7260,7920-8700",
            {"2026-11-22T01:00Z closed until Mon 12:00"});
        row("Mo-Su 00:00-00:15,16:00-00:00", "960-1455,2400-2895,3840-4335,5280-5775,6720-7215,8160-8655,9600-10095",
            {"2026-11-19T00:14Z open until Thu 00:15", "2026-11-22T20:00Z open until Mon 00:15"});
        row("Mo-Su 08:00-17:00; Tu off", "480-1020,3360-3900,4800-5340,6240-6780,7680-8220,9120-9660",
            {"2026-11-16T17:00Z closed until Wed 08:00"});
        row("Tu 13:00-15:00", "2220-2340",
            {"2026-11-17T14:00Z open until Tue 15:00", "2026-11-17T15:00Z closed until 2026-11-24 13:00"});
        row("Mo-Fr Off; Sa 07:00-12:00; Su Off", "7620-7920", {"2026-11-22T10:00Z closed until Sat 07:00"});
        row("Mo-Su 07:00-11:00, 11:30-16:30, 17:00-21:30",
            "420-660,690-990,1020-1290,1860-2100,2130-2430,2460-2730,3300-3540,3570-3870,3900-4170,4740-4980,5010-5310,"
            "5340-5610,6180-6420,6450-6750,6780-7050,7620-7860,7890-8190,8220-8490,9060-9300,9330-9630,9660-9930",
            {"2026-11-19T16:45Z closed until Thu 17:00", "2026-11-19T11:30Z open until Thu 16:30"});
        /* the second rule for Friday replaces the first one */
        row("Mo-Sa 08:00-14:30; Fr 17:00-20:00; Su 09:30-11:30,12:00-16:00",
            "480-870,1920-2310,3360-3750,4800-5190,6780-6960,7680-8070,9210-9330,9360-9600",
            {"2026-11-20T10:00Z closed until Fri 17:00"});
        row("Fr-Sa 22:00-03:30", "7080-7410,8520-8850",
            {"2026-11-22T03:29Z open until Sun 03:30", "2026-11-22T03:30Z closed until Fri 22:00"});
        /* the second result is in the night to summer time */
        row("Th,Fr,Su 22:00-06:00; Sa 20:00-06:00", "5640-6120,7080-7560,8400-9000,9960-10440",
            {"2026-11-16T05:00Z open until Mon 06:00", "2027-03-28T04:59Z open until Sun 06:00",
             "2026-11-16T06:00Z closed until Thu 22:00"});
        row("We,Sa 22:00-04:00", "4200-4560,8520-8880", {"2026-11-19T04:00Z closed until Sat 22:00"});
        row("Mo-Fr 09:00-17:00; Sa-Su \"by appointment\"", nine_to_five + "!",
            {"2026-11-21T10:00Z closed until Mon 09:00!"});

        row("Apr-Oct 00:00-24:00", "0401-1031:0-10080",
            {"2026-11-16T12:00Z closed until 2027-04-01 00:00", "2027-07-05T12:00Z open until 2027-11-01 00:00"});
        row("Oct-Mar Mo-Su 09:00-17:00; Apr-Sep Mo-Su 09:00-19:00",
            "1001-0331:540-1020,1980-2460,3420-3900,4860-5340,6300-6780,7740-8220,9180-9660|"
            "0401-0930:540-1140,1980-2580,3420-4020,4860-5460,6300-6900,7740-8340,9180-9780",
            {"2027-09-30T17:30Z open until Thu 19:00", "2027-10-01T16:30Z closed until Sat 09:00",
             "2026-12-31T18:00Z closed until Fri 09:00"});
        const QString ten_to_five = "600-1020,2040-2460,3480-3900,4920-5340,6360-6780,7800-8220,9240-9660";
        row("Mo-Su 10:00-17:00; Dec 25 off", ten_to_five + "|1225-1225:",
            {"2026-12-24T17:00Z closed until Sat 10:00", "2026-12-25T12:00Z closed until Sat 10:00",
             "2026-12-24T12:00Z open until Thu 17:00"});
        row("Mo-Su 09:30-17:00; PH 09:30-17:00; Dec 26 off; Dec 25 off; Jan 01 off",
            "570-1020,2010-2460,3450-3900,4890-5340,6330-6780,7770-8220,9210-9660|1226-1226:|1225-1225:|0101-0101:!",
            {"2026-12-24T18:00Z closed until Sun 09:30!", "2026-12-31T18:00Z closed until Sat 09:30!"});
        row("Mo-Su 09:00-16:00; Mar-Oct Mo-Su 09:00-17:30",
            "540-960,1980-2400,3420-3840,4860-5280,6300-6720,7740-8160,9180-9600|"
            "0301-1031:540-1050,1980-2490,3420-3930,4860-5370,6300-6810,7740-8250,9180-9690",
            {"2027-02-28T16:00Z closed until Mon 09:00", "2027-03-01T17:00Z open until Mon 17:30",
             "2027-10-31T17:00Z open until Sun 17:30", "2027-11-01T16:00Z closed until Tue 09:00"});
        row("Mo-Su 09:00-18:00; Nov-Mar Mo-Su 09:00-16:00",
            "540-1080,1980-2520,3420-3960,4860-5400,6300-6840,7740-8280,9180-9720|"
            "1101-0331:540-960,1980-2400,3420-3840,4860-5280,6300-6720,7740-8160,9180-9600",
            {"2026-11-16T16:30Z closed until Tue 09:00", "2027-07-05T16:30Z open until Mon 18:00"});
        row("Apr-Oct Su 11:00-15:00", "0401-1031:9300-9540",
            {"2026-11-16T12:00Z closed until 2027-04-04 11:00", "2027-10-31T15:00Z closed until 2028-04-02 11:00"});
        row("Mar 30-Nov 01 10:00-17:00; Nov 02-Mar 29 We-Su 10:00-16:00; Dec 24-Dec 26 off; Jan 01 off",
            "0330-1101:" + ten_to_five +
                "|1102-0329:3480-3840,4920-5280,6360-6720,7800-8160,9240-9600|1224-1226:|0101-0101:",
            {"2026-12-23T16:00Z closed until Sun 10:00", "2027-01-01T12:00Z closed until Sat 10:00",
             "2027-03-29T12:00Z closed until Tue 10:00"});
        /* whoever wrote this has forgotten 29 February, but the map says so */
        row("Mar 01-Jun 30,Sep 01-Oct 31 09:30-17:00; Jul 01-Aug 31 09:30-18:00; Nov 01-Feb 28 10:00-16:00; "
            "Dec 24-26 off; Jan 01 off",
            "0301-1031:570-1020,2010-2460,3450-3900,4890-5340,6330-6780,7770-8220,9210-9660|"
            "0701-0831:570-1080,2010-2520,3450-3960,4890-5400,6330-6840,7770-8280,9210-9720|"
            "1101-0228:600-960,2040-2400,3480-3840,4920-5280,6360-6720,7800-8160,9240-9600|1224-1226:|0101-0101:",
            {"2028-02-28T16:00Z closed until Wed 09:30", "2027-02-28T16:00Z closed until Mon 09:30",
             "2027-08-31T16:30Z open until Tue 18:00", "2027-09-01T16:30Z closed until Thu 09:30"});
        row("Oct 24-29 08:00-18:30; Oct 30-Nov 06 08:00-17:30; Nov 07-Feb 19 08:00-17:00",
            "1024-1029:480-1110,1920-2550,3360-3990,4800-5430,6240-6870,7680-8310,9120-9750|"
            "1030-1106:480-1050,1920-2490,3360-3930,4800-5370,6240-6810,7680-8250,9120-9690|"
            "1107-0219:480-1020,1920-2460,3360-3900,4800-5340,6240-6780,7680-8220,9120-9660",
            {"2027-02-19T17:00Z closed until 2027-10-24 08:00", "2027-10-29T17:00Z open until Fri 18:30",
             "2027-10-29T17:30Z closed until Sat 08:00"});
        row("Sa-Su 11:00-17:00; Apr 1-Sep 30 Mo-Su 11:00-17:00",
            "7860-8220,9300-9660|0401-0930:660-1020,2100-2460,3540-3900,4980-5340,6420-6780,7860-8220,9300-9660",
            {"2027-09-30T16:00Z closed until Sat 11:00", "2027-07-05T10:00Z open until Mon 17:00"});
        row("Mo-Fr 09:00-17:00; Sa 09:00-16:30; Dec 25-26 off",
            nine_to_five + ",7740-8190|1225-1226:", {"2026-12-24T17:00Z closed until Mon 09:00"});
        row("Jul-Aug: Mo-Su 09:30-18:00; Sep-Jun: Mo-Su 09:30-17:00",
            "0701-0831:570-1080,2010-2520,3450-3960,4890-5400,6330-6840,7770-8280,9210-9720|"
            "0901-0630:570-1020,2010-2460,3450-3900,4890-5340,6330-6780,7770-8220,9210-9660",
            {"2027-06-30T16:30Z closed until Thu 09:30", "2027-07-01T16:30Z open until Thu 18:00"});
        row("Mo-Th 16:00-22:00; Fr-Sa 12:00-23:00; Su 12:00-20:00; Dec 25 Off",
            "960-1320,2400-2760,3840-4200,5280-5640,6480-7140,7920-8580,9360-9840|1225-1225:",
            {"2026-12-25T13:00Z closed until Sat 12:00", "2026-11-20T13:00Z open until Fri 23:00"});

        for (const char *text :
             {"sunrise-sunset", "Mo-Su 16:00-18:00+", "Mo-Su \"by appointment\"", "Tu[1,3] 13:00-15:00",
              "Easter-Oct: Mo-Th 10:00-17:30"})
            row(text, "", {"2026-11-17T14:00Z unknown"});
    }
    void realHours() {
        QFETCH(QString, hours);
        QFETCH(QStringList, results);
        for (const QString &result : results) {
            const QString time = result.section(' ', 0, 0);
            QCOMPARE(time + " " + tell(hours, time), result);
        }
    }

    void soon() {
        const OpeningHours hours = read("540-1020,1980-2460");
        const auto isSoon = [&](const char *time) { return hours.state(clockAt(time), 30min).soon; };
        QVERIFY(!isSoon("2026-11-16T08:29:59Z"));
        QVERIFY(isSoon("2026-11-16T08:30:00Z"));
        QVERIFY(isSoon("2026-11-16T08:59:59Z"));
        QVERIFY(!isSoon("2026-11-16T09:00:00Z"));
        QVERIFY(!isSoon("2026-11-16T16:29:59Z"));
        QVERIFY(isSoon("2026-11-16T16:30:00Z"));
        QVERIFY(!read("0-10080").state(clockAt("2026-11-22T23:59:00Z"), 30min).soon);
        /* the clock jumps from 1:00 to 2:00, so it is really only a quarter of an hour */
        QVERIFY(read("8400-8760").state(clockAt("2027-03-28T00:45:00Z"), 15min).soon);
    }

    void tellsTheDayOfTheChange() {
        const auto days = [](const char *hours, const char *time, const char *zone) {
            return read(hours).state(clockAt(time, zone), 0s).change->days;
        };
        QCOMPARE(days("540-1020,1980-2460", "2026-11-16T07:00Z", "Europe/London"), 0);
        QCOMPARE(days("540-1020,1980-2460", "2026-11-16T17:00Z", "Europe/London"), 1);
        QCOMPARE(days("540-1440", "2026-11-16T17:00Z", "Europe/London"), 1); /* at 0:00 */
        /* it is Tuesday there already, and still Monday in America */
        QCOMPARE(days("1980-2460", "2026-11-16T19:00Z", "Asia/Kolkata"), 0);
        QCOMPARE(days("1980-2460", "2026-11-17T04:00Z", "America/New_York"), 1);
    }

    /** One text can be written in several ways */
    void rangesThatTouchAreOne() {
        const QString time = "2026-11-22T23:00Z"; /* on Sunday */
        for (const char *hours :
             {"9720-10200", "9720-10080,0-120", "0-120,9720-10080", "0-60,60-120,9720-10080",
              "0-100,20-120,9720-10079,10079-10081"}) {
            QCOMPARE(tell(hours, time), QString("open until Mon 02:00"));
            QCOMPARE(tableOf(hours, time), QString("Sun* 18:00-02:00 | Mon-Sat closed"));
        }
        QCOMPARE(tell("5000-15080", time), QString("open always"));
        QCOMPARE(tell("8640-10080,0-8640", time), QString("open always"));
        QCOMPARE(tell("0-10079", time), QString("open until Sun 23:59"));
        QCOMPARE(tell("0-10080|1225-1225:", time), QString("open until 2026-12-25 00:00"));
    }

    void seasons() {
        /* a night belongs to the day on which it begins, also at the end of a season and before a holiday */
        const QString nights = daily(1080, 1560);
        QCOMPARE(tell("0401-1031:" + nights, "2027-10-31T23:00Z"), QString("open until Mon 02:00"));
        QCOMPARE(tell("0401-1031:" + nights, "2027-11-01T02:00Z"), QString("closed until 2028-04-01 18:00"));
        QCOMPARE(tell(nights + "|1225-1225:", "2026-12-25T01:00Z"), QString("open until Fri 02:00"));
        QCOMPARE(tell(nights + "|1225-1225:", "2026-12-25T02:00Z"), QString("closed until Sat 18:00"));
        /* from Friday evening to Monday, this one is cut at each midnight. The first of April 2027 is a Thursday. */
        QCOMPARE(tell("0403-0403:6840-10200", "2027-04-02T18:00Z"), QString("closed until Sat 00:00"));
        QCOMPARE(tell("0403-0403:6840-10200", "2027-04-03T18:00Z"), QString("open until Sun 00:00"));
        /* the season begins and ends on the turn of the year */
        QCOMPARE(tell("1231-0101:" + daily(540, 1020), "2026-12-30T12:00Z"), QString("closed until Thu 09:00"));
        QCOMPARE(tell("1231-0101:" + daily(540, 1020), "2027-01-01T17:00Z"), QString("closed until 2027-12-31 09:00"));
        /* 29 February */
        QCOMPARE(tell("0229-0229:" + daily(540, 1020), "2027-01-01T17:00Z"), QString("closed"));
        QCOMPARE(tell("0229-0229:" + daily(540, 1020), "2028-02-28T17:00Z"), QString("closed until Tue 09:00"));
        QCOMPARE(tell("0-10080|0229-0229:", "2026-11-22T23:00Z"), QString("open always"));
        QCOMPARE(tell("1101-0229:0-10080", "2028-02-01T12:00Z"), QString("open until 2028-03-01 00:00"));
        QCOMPARE(tell("1101-0229:0-10080", "2027-02-01T12:00Z"), QString("open until 2027-03-01 00:00"));
        /* the last one counts */
        QCOMPARE(tell("0101-1231:0-10080|0601-0831:", "2027-07-05T12:00Z"), QString("closed until 2027-09-01 00:00"));
        QCOMPARE(tell("0601-0831:|0101-1231:0-10080", "2027-07-05T12:00Z"), QString("open always"));
    }

    void changesOfTheClock_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("zone");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("change");
        QTest::addColumn<QString>("shown");
        const auto row = [](const char *name, const QString &hours, const char *zone, const char *time,
                            const char *change, const char *shown) {
            QTest::newRow(name) << hours << QString(zone) << QString(time) << QString(change) << QString(shown);
        };
        const char *berlin = "Europe/Berlin", *howe = "Australia/Lord_Howe", *apia = "Pacific/Apia";
        /* each night until 2:30, each day from 9:00 */
        const QString late = daily(540, 1590);
        row("normal night", late, berlin, "2027-03-26T23:00:00Z", "closes 2027-03-27T01:30:00Z", "Sat 02:30");
        row("2:30 is left out", late, berlin, "2027-03-28T00:59:59Z", "closes 2027-03-28T01:00:00Z", "Sun 03:00");
        row("after it", late, berlin, "2027-03-28T01:00:00Z", "opens 2027-03-28T07:00:00Z", "Sun 09:00");
        row("2:30 comes twice", late, berlin, "2027-10-31T00:29:59Z", "closes 2027-10-31T00:30:00Z", "Sun 02:30");
        row("between them", late, berlin, "2027-10-31T00:30:00Z", "opens 2027-10-31T08:00:00Z", "Sun 09:00");
        row("in the second hour", late, berlin, "2027-10-31T01:10:00Z", "opens 2027-10-31T08:00:00Z", "Sun 09:00");
        row("until 3:00 with the second hour", daily(540, 1620), berlin, "2027-10-31T01:10:00Z",
            "closes 2027-10-31T02:00:00Z", "Sun 03:00");
        row("opens at 2:30, left out", daily(150, 360), berlin, "2027-03-28T00:30:00Z", "opens 2027-03-28T01:00:00Z",
            "Sun 03:00");
        row("opens at 2:30, twice", daily(150, 360), berlin, "2027-10-31T00:10:00Z", "opens 2027-10-31T00:30:00Z",
            "Sun 02:30");
        row("stays open then", daily(150, 360), berlin, "2027-10-31T01:10:00Z", "closes 2027-10-31T05:00:00Z",
            "Sun 06:00");
        row("not open on this night", daily(130, 160), berlin, "2027-03-28T00:30:00Z", "opens 2027-03-29T00:10:00Z",
            "Mon 02:10");
        row("no break on this night", daily(160, 1570), berlin, "2027-03-28T00:30:00Z", "closes 2027-03-29T00:10:00Z",
            "Mon 02:10");
        /* half an hour, at 2:00 */
        row("Lord Howe, twice", daily(540, 1545), howe, "2027-04-03T14:00:00Z", "closes 2027-04-03T14:45:00Z",
            "Sun 01:45");
        row("Lord Howe, second time", daily(540, 1545), howe, "2027-04-03T15:05:00Z", "opens 2027-04-03T22:30:00Z",
            "Sun 09:00");
        row("Lord Howe, left out", daily(540, 1575), howe, "2027-10-02T15:00:00Z", "closes 2027-10-02T15:30:00Z",
            "Sun 02:30");
        /* no change there, and no whole hour */
        row("India", daily(540, 1020), "Asia/Kolkata", "2027-03-28T03:29:00Z", "opens 2027-03-28T03:30:00Z",
            "Sun 09:00");
        row("Samoa", daily(540, 1020), apia, "2027-07-04T19:00:00Z", "opens 2027-07-04T20:00:00Z", "Mon 09:00");
    }
    void changesOfTheClock() {
        QFETCH(QString, hours);
        QFETCH(QString, zone);
        QFETCH(QString, time);
        QFETCH(QString, change);
        QFETCH(QString, shown);
        QCOMPARE(changeOf(hours, time, zone), change);
        QCOMPARE(tell(hours, time, zone).section(" until ", 1), shown);
    }

    /** Samoa had no 30 December 2011, that was a Friday */
    void aDayThatIsLeftOut() {
#ifdef Q_OS_WIN
        /* Qt can use the time zones of Windows, and they don't have this change */
        if (QTimeZone("Pacific/Apia").offsetFromUtc(utc("2011-12-30T11:00Z")) != 14 * 3600)
            QSKIP("Windows doesn't know that this day was left out");
#endif
        const PlaceClock clock("Pacific/Apia", 2011110100, utc("2011-12-29T22:00Z"));
        QCOMPARE(clock.today(), QDate(2011, 12, 29));
        QCOMPARE(tell(read("6300-6780").state(clock, 0s)), QString("closed until 2012-01-06 09:00"));
        /* at midnight after Thursday, Saturday begins */
        const OpeningState state = read("0-7200").state(clock, 0s);
        QCOMPARE(tell(state), QString("open until Sat 00:00"));
        QCOMPARE(state.change->time, utc("2011-12-30T10:00:00Z"));
    }

    void timeZones() {
        const auto zoneOf = [](const QString &zone) {
            const PlaceClock clock = clockAt("2026-11-16T12:00:00Z", zone);
            const OpeningState state = read("540-1020").state(clock, 0s);
            return clock.isKnown() ? tell(state) : state.wrong_clock ? "wrong clock" : tell(state);
        };
        QCOMPARE(zoneOf("Europe/London"), QString("open until Mon 17:00"));
        QCOMPARE(zoneOf("America/New_York"), QString("closed until Mon 09:00"));
        QCOMPARE(zoneOf("America/Argentina/Buenos_Aires"), QString("open until Mon 17:00"));
        QCOMPARE(zoneOf("Asia/Tokyo"), QString("closed until 2026-11-23 09:00"));
        /* An empty name would be the zone of the device, and Linux reads "ABC5" as a rule for one */
        for (const char *zone :
             {"", " ", "Europe/Londn", "Wales", "ABC5", "EST5EDT,M3.2.0,M11.1.0", "UTC+5", "+05:00",
              "../../etc/localtime", "/etc/localtime", "Europe/London\n", "Europe/", "/London", "Europe/London/",
              "Europe//London"})
            QVERIFY2(zoneOf(zone) == "unknown", zone);
        QCOMPARE(zoneOf(QString()), QString("unknown"));
        QCOMPARE(zoneOf(QString::fromUtf8("Europe/L\u00f6ndon")), QString("unknown"));
        QCOMPARE(zoneOf(QString(100000, 'a') + "/b"), QString("unknown"));
        /* it makes no difference in which zone the clock of the device is */
        const QDateTime now = utc("2026-11-16T12:00:00Z").toTimeZone(QTimeZone(-7 * 3600));
        QCOMPARE(
            tell(read("540-1020").state(PlaceClock("Europe/London", build, now), 0s)), QString("open until Mon 17:00"));
    }

    /** Then the hours can be shown, but not whether it is open */
    void wrongClock() {
        const QString hours = "540-1020!";
        QCOMPARE(tell(hours, "2026-10-31T23:59:59Z"), QString("unknown, wrong clock!"));
        QCOMPARE(tell(hours, "1970-01-01T00:00:00Z"), QString("unknown, wrong clock!"));
        QCOMPARE(tell(hours, "2026-11-01T00:00:00Z"), QString("closed until Mon 09:00!"));
        QCOMPARE(tell(hours, "2036-10-31T00:00:00Z"), QString("closed until Mon 09:00!"));
        QCOMPARE(tell(hours, "2036-11-02T00:00:00Z"), QString("unknown, wrong clock!"));
        QCOMPARE(tell("", "1970-01-01T00:00:00Z"), QString("unknown"));
        QCOMPARE(tableOf(hours, "1970-01-01T00:00:00Z"), QString("Mon 09:00-17:00 | Tue-Sun closed"));
        QCOMPARE(
            tableOf(hours, "1970-01-01T00:00:00Z", Qt::Sunday),
            QString("Sun closed | Mon 09:00-17:00 | Tue-Sat closed"));
        /* it isn't known which season it is */
        QCOMPARE(tableOf("540-1020|1225-1225:", "1970-01-01T00:00:00Z"), QString());
        QCOMPARE(seasonsOf("540-1020|1225-1225:", "1970-01-01T00:00:00Z"), QString());

        const auto stateWith = [](qint64 build_number, const QDateTime &now) {
            return tell(read("540-1020").state(PlaceClock("Europe/London", build_number, now), 0s));
        };
        /* without a date it can't be checked */
        for (const qint64 number : {0LL, -1LL, 1LL, 1000000000LL, 2026130101LL, 2026023001LL, 9999999999LL})
            QCOMPARE(stateWith(number, utc("2026-11-16T12:00:00Z")), QString("unknown"));
        QCOMPARE(stateWith(build, QDateTime()), QString("unknown"));
        QVERIFY(!clockAt("1970-01-01T00:00:00Z").today().isValid());
    }

    void week_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("lines");
        const auto row = [](const char *name, const QString &hours, const char *time, const char *lines) {
            QTest::newRow(name) << hours << QString(time) << QString(lines);
        };
        const QString shop = "540-1050,1980-2490,3420-3930,4860-5370,6300-6810,7740-8250,9240-9600";
        const char *wednesday = "2026-11-18T12:00Z";
        row("shop", shop, wednesday, "Wed* 09:00-17:30 | Thu-Sat 09:00-17:30 | Sun 10:00-16:00 | Mon-Tue 09:00-17:30");
        row("on Sunday", shop, "2026-11-22T12:00Z", "Sun* 10:00-16:00 | Mon-Sat 09:00-17:30");
        row("always", "0-10080", wednesday, "Wed* all day | Thu-Tue all day");
        row("never", "0101-1231:", wednesday, "Wed* closed | Thu-Tue closed");
        row("nights", "960-1440,2400-2880,3840-4320,5280-5760,6720-7320,8160-8760,9600-10080", wednesday,
            "Wed* 16:00-00:00 | Thu 16:00-00:00 | Fri-Sat 16:00-02:00 | Sun-Tue 16:00-00:00");
        row("two on a day", "540-780,840-1020,1980-2220,2280-2460", wednesday,
            "Wed* closed | Thu-Sun closed | Mon-Tue 09:00-13:00,14:00-17:00");
        row("over the weekend", "6840-10200", wednesday,
            "Wed* closed | Thu closed | Fri 18:00-00:00 | Sat-Sun all day | Mon 00:00-02:00 | Tue closed");
        row("for 24 hours", "540-1980", wednesday, "Wed* closed | Thu-Sun closed | Mon 09:00-09:00 | Tue closed");
        row("Christmas", daily(600, 1020) + "|1225-1225:", "2026-12-21T12:00Z",
            "Mon* 10:00-17:00 | Tue-Thu 10:00-17:00 | Fri closed | Sat-Sun 10:00-17:00");
        row("the season ends", "0401-0930:" + daily(600, 1020), "2027-09-29T12:00Z",
            "Wed* 10:00-17:00 | Thu 10:00-17:00 | Fri-Tue closed");
        /* it is still the day before in London */
        row("Sunday evening", shop, "2027-07-11T22:59Z", "Sun* 10:00-16:00 | Mon-Sat 09:00-17:30");
        row("Monday morning", shop, "2027-07-11T23:00Z", "Mon* 09:00-17:30 | Tue-Sat 09:00-17:30 | Sun 10:00-16:00");
    }
    void week() {
        QFETCH(QString, hours);
        QFETCH(QString, time);
        QTEST(tableOf(hours, time), "lines");
    }

    /** What isn't in the hours of today's season */
    void otherSeasons() {
        const QString summer = daily(600, 1020), winter = daily(660, 900);
        const QString november = "2026-11-18T12:00Z", july = "2027-07-05T12:00Z";
        QCOMPARE(seasonsOf(summer, november), QString());
        QCOMPARE(seasonsOf("0-10080", november), QString());
        QCOMPARE(seasonsOf(summer + "|1225-1225:", november), QString("1225-1225: Fri closed"));
        QCOMPARE(seasonsOf(summer + "|1225-1225:", "2026-12-25T12:00Z"), QString("rest: Mon-Sun 10:00-17:00"));
        /* it is closed on the days that have no hours */
        QCOMPARE(seasonsOf("0401-1031:" + summer, november), QString("0401-1031: Mon-Sun 10:00-17:00"));
        QCOMPARE(seasonsOf("0401-1031:" + summer, july), QString("1101-0331: Mon-Sun closed"));
        QCOMPARE(
            seasonsOf(winter + "|0401-1031:" + summer + "|1225-0101:", november),
            QString("1225-0101: Mon-Sun closed / 0401-1031: Mon-Sun 10:00-17:00"));
        /* twice in a year */
        QCOMPARE(
            seasonsOf(winter + "|0401-0430:" + summer + "|0701-0831:" + summer, november),
            QString("0401-0430,0701-0831: Mon-Sun 10:00-17:00"));
        /* the week begins where the user expects it */
        QCOMPARE(
            seasonsOf("0401-1031:540-1020", november, Qt::Sunday),
            QString("0401-1031: Sun closed | Mon 09:00-17:00 | Tue-Sat closed"));
        /* another text for the same hours isn't a season */
        QCOMPARE(seasonsOf(winter + "|0401-1031:" + winter, november), QString());
    }

    /** Compared with looking at each minute until something changes */
    void sameAsMinuteByMinute_data() {
        QTest::addColumn<QString>("zone");
        for (const char *zone :
             {"Europe/London", "America/New_York", "Asia/Kolkata", "Australia/Lord_Howe", "Pacific/Apia"})
            QTest::newRow(zone) << QString(zone);
    }
    void sameAsMinuteByMinute() {
        QFETCH(QString, zone);
        std::mt19937 random(538);
        const auto number = [&](int from, int to) { return std::uniform_int_distribution(from, to)(random); };
        int changes = 0, on_change_days = 0, none = 0, far = 0;
        /* everything is looked at minute by minute, that takes minutes in builds that check the memory */
        constexpr int tries = slower > 1 ? 120 : 600;
        /* with 29 February, and with the year in which Samoa has left out a day */
        for (const char *start : {"2011-06-01T00:00:00Z", "2027-02-01T00:00:00Z"}) {
            const SlowClock slow_clock(qPrintable(zone), utc(start));
            QVERIFY(slow_clock.zone.isValid());
            const qint64 build_number = utc(start).date().year() * 1000000LL + 10100;
            /* the minutes after which the clock was changed */
            std::vector<int> jumps;
            for (int i = 1; i < 365 * 1440; i++) {
                const qint64 step = slow_clock.shown[i] - slow_clock.shown[i - 1];
                if (step > 1 || (step == 0 && (jumps.empty() || i - jumps.back() > 1440))) jumps.push_back(i);
            }
            for (int i = 0; i < tries; i++) {
                const RandomHours text = randomHours(random);
                const SlowHours slow(text.seasons);
                const bool near_jump = !jumps.empty() && number(0, 1);
                const int first = near_jump ? std::max(0, jumps[number(0, int(jumps.size()) - 1)] + number(-1500, 300))
                                            : number(0, 365 * 1440);
                const qint64 seconds = (slow_clock.first + first) * 60 + number(0, 59);
                const QDateTime now = QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC);
                const QByteArray what = (text.text + " " + now.toString(Qt::ISODate)).toLatin1();

                const OpeningHours hours = read(text.text);
                const PlaceClock clock(zone, build_number, now);
                const OpeningState state = hours.state(clock, 0s);
                const bool open = slow.isOpen(slow_clock.shown[first]);
                QVERIFY2(state.kind == (open ? Kind::Open : Kind::Closed), what);
                int next = first;
                const int end = std::min(first + 365 * 1440, int(slow_clock.shown.size()));
                while (next < end && slow.isOpen(slow_clock.shown[next]) == open) next++;
                if (next < end) {
                    QVERIFY2(state.change, what);
                    QVERIFY2(!state.always, what);
                    QCOMPARE(state.change->time.toSecsSinceEpoch(), (slow_clock.first + next) * 60);
                    const QDateTime shown = QDateTime::fromSecsSinceEpoch(slow_clock.shown[next] * 60, QTimeZone::UTC);
                    QCOMPARE(state.change->local_date, shown.date());
                    QCOMPARE(state.change->local_time, shown.time());
                    QCOMPARE(state.change->days, int(slow_clock.shown[next] / 1440 - slow_clock.shown[first] / 1440));
                    changes++;
                    on_change_days += near_jump;
                    far += next - first > 14 * 1440;
                }
                else {
                    /* the search over there may have been shorter than a year */
                    const qint64 last = (slow_clock.first + end) * 60;
                    QVERIFY2(!state.change || state.change->time.toSecsSinceEpoch() >= last, what);
                    if (!state.change) QCOMPARE(state.always, open);
                    none++;
                }

                /* the table has the same minutes */
                const std::vector<OpeningDays> week = hours.week(clock, Qt::Monday);
                const qint64 today = slow_clock.shown[first] / 1440;
                QVERIFY2(week.front().today, what);
                qint64 day = today;
                for (const OpeningDays &line : week) {
                    QCOMPARE(line.first, QDate(1970, 1, 1).addDays(day).dayOfWeek());
                    for (const std::vector<bool> &minutes : minutesOf(line))
                        QVERIFY2(minutes == slow.minutesOf(day++), what);
                }
                QCOMPARE(day, today + 7);
                if (i % 20 == 0) checkSeasons(hours.otherSeasons(clock, Qt::Sunday), slow, today, what);
            }
        }
        qInfo(
            "%d with a change, %d of them around a change of the clock, %d after more than two weeks, %d without one",
            changes, on_change_days, far, none);
        QVERIFY(changes > 800 * tries / 600 && none > 20 * tries / 600 && far > 20 * tries / 600);
    }

    /** The list of results asks for 100 places at once */
    void isFast() {
        std::mt19937 random(100);
        std::vector<QString> texts;
        while (texts.size() < 100) texts.push_back(randomHours(random).text);
        QElapsedTimer timer;
        timer.start();
        constexpr int rounds = 100;
        int open = 0;
        for (int i = 0; i < rounds; i++) {
            const PlaceClock clock = clockAt("2026-11-18T12:00:00Z");
            for (const QString &text : texts) open += read(text).state(clock, 30min).kind == Kind::Open;
        }
        const double list = timer.nsecsElapsed() / 1e3 / rounds;
        timer.restart();
        for (int i = 0; i < rounds; i++) open += clockAt("2026-11-18T12:00:00Z").isKnown();
        const double clocks = timer.nsecsElapsed() / 1e3 / rounds;
        qInfo("%.1f us for 100 places, %.1f us of it for the time zone", list, clocks);
        QVERIFY(open > 0);
        QVERIFY(list < 20000 * slower); /* the goal is 1000, but a test can have to share the computer */

        std::vector<OpeningHours> hours;
        for (const QString &text : texts) hours.push_back(read(text));
        const PlaceClock clock = clockAt("2026-11-18T12:00:00Z");
        if (!Allocations::start()) return;
        for (const OpeningHours &place : hours) open += place.state(clock, 30min).kind == Kind::Open;
        QCOMPARE(Allocations::stop().calls, int64_t(0));
    }
};

QTEST_GUILESS_MAIN(TestOpeningHours)
#include "testOpeningHours.moc"
