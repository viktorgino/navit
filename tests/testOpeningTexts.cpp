#include <QTest>
#include <QTimeZone>

#include <algorithm>
#include <optional>

#include "core/clock.h"
#include "core/opening_texts.h"
#include "core/translations.h"

using Tone = OpeningText::Tone;
using Kind = HoursRow::Kind;

namespace {

constexpr qint64 build = 2026110101;

QDateTime utc(const QString &text) { return QDateTime::fromString(text, Qt::ISODate); }

PlaceHours placeOf(const QString &hours, const QString &zone = "Europe/London") {
    return {.hours = OpeningHours::parse(hours), .timezone = zone, .build = build};
}

/** @param locale Of the system, for the clock. The language is the one that is loaded. */
HoursFormat formatOf(const char *locale) {
    Clock::setLocale(QLocale(locale));
    const HoursFormat ret = HoursFormat::ofUser();
    Clock::setLocale(std::nullopt);
    return ret;
}

/** Newer versions of the language data have other spaces before AM and PM */
QString plain(QString text) { return text.replace(QChar(0x202f), ' ').replace(QChar(0xa0), ' '); }

QString tell(
    const QString &hours, const QString &time, const char *locale = "en_GB", const QString &zone = "Europe/London") {
    OpeningTexts texts(utc(time), formatOf(locale));
    return plain(texts.text(placeOf(hours, zone)).text);
}

/** One line for each row of the table, notes begin with a "#" and seasons with a "=" */
QStringList tableOf(
    const QString &hours, const QString &time, const char *locale = "en_GB", const QString &original = {},
    const QString &zone = "Europe/London") {
    OpeningTexts texts(utc(time), formatOf(locale));
    QStringList ret;
    for (const HoursRow &row : hours_table(placeOf(hours, zone), original, texts)) {
        const QString mark = row.kind == Kind::Note     ? "# "
                             : row.kind == Kind::Season ? "= "
                             : row.kind == Kind::Today  ? "* "
                                                        : "";
        QString line = mark + row.label;
        if (!row.hours.isEmpty()) line += ": " + QString(row.hours).replace('\n', " + ");
        ret << plain(line);
    }
    /* depends on where the test runs */
    ret.removeIf([](const QString &line) { return line.contains("at the place") || line.contains("am Ort"); });
    return ret;
}

/** The same range on each day */
QString daily(int from, int to) {
    QStringList ret;
    for (int day = 0; day < 7; day++) ret << QString("%1-%2").arg(day * 1440 + from).arg(day * 1440 + to);
    return ret.join(',');
}

/** Monday to Friday from 9 to 18 */
const QString office = "540-1080,1980-2520,3420-3960,4860-5400,6300-6840";

}  // namespace

/** What the user reads about the opening hours */
class TestOpeningTexts : public QObject {
    Q_OBJECT

    static bool load(const char *language) {
        return Translations::load(QLatin1String(language), QStringLiteral(NAVIT_TEST_LOCALE_DIR));
    }

   private slots:
    void cleanup() { Translations::load(QStringLiteral("C")); }

    /** 2026-11-16 and 2027-07-05 are a Monday */
    void moments_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("time"); /* UTC */
        QTest::addColumn<QString>("english");
        QTest::addColumn<QString>("german");
        QTest::addColumn<Tone>("tone");
        const auto row = [](const char *name, const QString &hours, const char *time, const char *english,
                            const char *german, Tone tone) {
            QTest::newRow(name) << hours << QString(time) << QString(english) << QString::fromUtf8(german) << tone;
        };
        const Tone open = Tone::Open, soon = Tone::Soon, closed = Tone::Closed;
        row("before opening", office, "2026-11-16T07:00:00Z", "Closed, opens at 09:00", "Geschlossen bis 09:00",
            closed);
        row("a bit more than half an hour before", office, "2026-11-16T08:29:59Z", "Closed, opens at 09:00",
            "Geschlossen bis 09:00", closed);
        row("opens soon", office, "2026-11-16T08:30:00Z", "Opens in 30 min", "\u00d6ffnet in 30 min", soon);
        row("last second before opening", office, "2026-11-16T08:59:59Z", "Opens in 1 min", "\u00d6ffnet in 1 min",
            soon);
        row("opening", office, "2026-11-16T09:00:00Z", "Open until 18:00", "Ge\u00f6ffnet bis 18:00", open);
        row("closes soon", office, "2026-11-16T17:40:00Z", "Closes in 20 min", "Schlie\u00dft in 20 min", soon);
        row("minutes like on a clock", office, "2026-11-16T17:40:01Z", "Closes in 20 min", "Schlie\u00dft in 20 min",
            soon);
        row("last second", office, "2026-11-16T17:59:59Z", "Closes in 1 min", "Schlie\u00dft in 1 min", soon);
        row("closing time", office, "2026-11-16T18:00:00Z", "Closed, opens tomorrow at 09:00",
            "Geschlossen bis morgen 09:00", closed);
        row("weekend", office, "2026-11-20T18:00:00Z", "Closed, opens Mon 09:00", "Geschlossen bis Mo 09:00", closed);
        row("Sunday evening", office, "2026-11-22T20:00:00Z", "Closed, opens tomorrow at 09:00",
            "Geschlossen bis morgen 09:00", closed);
        row("after midnight", office, "2026-11-23T00:00:00Z", "Closed, opens at 09:00", "Geschlossen bis 09:00",
            closed);

        const QString pub = "960-1560,2400-3000,3840-4440,5280-5880,6720-7320,8160-8760,9600-10200"; /* 16-02 */
        row("until the night", pub, "2026-11-16T20:00:00Z", "Open until 02:00", "Ge\u00f6ffnet bis 02:00", open);
        row("in the night", pub, "2026-11-17T01:00:00Z", "Open until 02:00", "Ge\u00f6ffnet bis 02:00", open);
        row("last minutes of the night", pub, "2026-11-17T01:45:00Z", "Closes in 15 min", "Schlie\u00dft in 15 min",
            soon);
        row("until midnight", daily(960, 1440), "2026-11-16T20:00:00Z", "Open until midnight",
            "Ge\u00f6ffnet bis Mitternacht", open);
        row("soon over midnight", "0-20," + daily(960, 1440).section(',', 1), "2026-11-16T00:05:00Z",
            "Closes in 15 min", "Schlie\u00dft in 15 min", soon);
        row("from midnight on", daily(0, 720), "2026-11-16T20:00:00Z", "Closed, opens tomorrow at 00:00",
            "Geschlossen bis morgen 00:00", closed);
        /* from Monday 7:00 to Saturday 22:00 */
        const QString days_and_nights = "420-8520";
        row("until another day", days_and_nights, "2026-11-16T12:00:00Z", "Open until Sat 22:00",
            "Ge\u00f6ffnet bis Sa 22:00", open);
        row("until tomorrow", days_and_nights, "2026-11-20T12:00:00Z", "Open until tomorrow at 22:00",
            "Ge\u00f6ffnet bis morgen 22:00", open);
        row("closed on Sunday", "0-8640", "2026-11-16T12:00:00Z", "Open 24 hours, closed from Sun",
            "Rund um die Uhr ge\u00f6ffnet, ab So geschlossen", open);

        row("always", "0-10080", "2026-11-16T12:00:00Z", "Open 24 hours", "Rund um die Uhr ge\u00f6ffnet", open);
        row("always, but not at Christmas", "0-10080|1225-1225:", "2026-11-16T12:00:00Z", "Open 24 hours",
            "Rund um die Uhr ge\u00f6ffnet", open);
        row("Christmas is soon", "0-10080|1225-1225:", "2026-12-23T12:00:00Z", "Open 24 hours, closed from Fri",
            "Rund um die Uhr ge\u00f6ffnet, ab Fr geschlossen", open);
        row("never", "0101-1231:", "2026-11-16T12:00:00Z", "Closed", "Geschlossen", closed);

        const QString season = "0301-1031:" + daily(600, 1020);
        row("season", season, "2026-11-16T12:00:00Z", "Closed for the season, opens 1 March",
            "Saisonpause bis 1. M\u00e4rz", closed);
        row("a week before the season", season, "2027-02-20T12:00:00Z", "Closed, opens on 1 March",
            "Geschlossen bis 1. M\u00e4rz", closed);
        row("the day before the season", season, "2027-02-28T12:00:00Z", "Closed, opens tomorrow at 10:00",
            "Geschlossen bis morgen 10:00", closed);
        row("in the season", season, "2027-07-05T12:00:00Z", "Open until 17:00", "Ge\u00f6ffnet bis 17:00", open);
        row("last day of the season", season, "2027-10-31T18:00:00Z", "Closed for the season, opens 1 March",
            "Saisonpause bis 1. M\u00e4rz", closed);
        row("open once a week", "540-1080", "2026-11-16T19:00:00Z", "Closed, opens on 23 November",
            "Geschlossen bis 23. November", closed);

        row("may differ", office + "!", "2026-11-16T12:00:00Z", "Open until 18:00 (may differ)",
            "Ge\u00f6ffnet bis 18:00 (evtl. anders)", open);
        row("may differ, closed", office + "!", "2026-11-20T20:00:00Z", "Closed, opens Mon 09:00 (may differ)",
            "Geschlossen bis Mo 09:00 (evtl. anders)", closed);
        row("may differ, soon", office + "!", "2026-11-16T17:50:00Z", "Closes in 10 min (may differ)",
            "Schlie\u00dft in 10 min (evtl. anders)", soon);

        /* summer time: the same clock at the place, another UTC */
        row("summer time", office, "2027-07-05T16:40:00Z", "Closes in 20 min", "Schlie\u00dft in 20 min", soon);
        row("summer time, closed", office, "2027-07-05T17:00:00Z", "Closed, opens tomorrow at 09:00",
            "Geschlossen bis morgen 09:00", closed);
        /* The clocks go from 1:00 to 2:00 in the night to 2027-03-28, so this is only 30 minutes before 2:15 */
        row("night in which an hour is left out", daily(0, 135), "2027-03-28T00:45:00Z", "Closes in 30 min",
            "Schlie\u00dft in 30 min", soon);
        /* and from 2:00 to 1:00 on 2027-10-31, so it is an hour longer until 3:00 */
        row("night with an hour twice", daily(0, 180), "2027-10-31T00:45:00Z", "Open until 03:00",
            "Ge\u00f6ffnet bis 03:00", open);

        row("before the build of the map", office, "2026-10-31T12:00:00Z", "", "", Tone::None);
        row("a clock without a battery", office, "1970-01-01T00:01:00Z", "", "", Tone::None);
        row("far after the build", office, "2045-01-01T12:00:00Z", "", "", Tone::None);
        row("not known", "", "2026-11-16T12:00:00Z", "", "", Tone::None);
        row("can't be read", "540-1080;", "2026-11-16T12:00:00Z", "", "", Tone::None);
    }
    void moments() {
        QFETCH(QString, hours);
        QFETCH(QString, time);
        QFETCH(Tone, tone);
        QTEST(tell(hours, time), "english");
        QCOMPARE(OpeningTexts(utc(time), formatOf("en_GB")).text(placeOf(hours)).tone, tone);
        QVERIFY(load("de"));
        QTEST(tell(hours, time, "de_DE"), "german");
    }

    /** The clock of the system, whatever the language is */
    void clocks() {
        const QString time = "2026-11-16T12:00:00Z", evening = "2026-11-20T20:00:00Z";
        QCOMPARE(tell(office, time, "en_US"), "Open until 6:00 PM");
        QCOMPARE(tell(office, evening, "en_US"), "Closed, opens Mon 9:00 AM");
        QCOMPARE(tell(office, time, "C"), "Open until 18:00"); /* a small board without any settings */
        QVERIFY(load("de"));
        QCOMPARE(tell(office, evening, "en_US"), QString::fromUtf8("Geschlossen bis Mo 9:00 AM"));
        Translations::load("C");
        /* another direction and other digits stay together */
        const QString arabic = tell(office, time, "ar_EG");
        QVERIFY2(arabic.contains(QChar(0x2068)) && arabic.contains(QChar(0x2069)), qPrintable(arabic));
        QVERIFY2(!arabic.contains("18"), qPrintable(arabic));
    }

    /** Only some languages have these texts. A sentence isn't half of one and half of the other. */
    void otherLanguages() {
        QVERIFY(load("fr"));
        QCOMPARE(tell(office, "2026-11-20T20:00:00Z", "fr_FR"), "Closed, opens Mon 09:00");
        QCOMPARE(
            tell("0301-1031:" + daily(600, 1020), "2026-11-16T12:00:00Z", "fr_FR"),
            "Closed for the season, opens 1 March");
        /* the names of the table stand for themselves */
        QCOMPARE(
            tableOf(daily(600, 1020), "2026-11-16T12:00:00Z", "fr_FR").value(1),
            QString::fromUtf8("mar. \u2013 dim.: 10:00\u201317:00"));
    }

    void timeZones() {
        const QString time = "2026-11-16T12:00:00Z";
        QCOMPARE(tell(office, time, "en_GB", "America/New_York"), "Closed, opens at 09:00");    /* 7:00 */
        QCOMPARE(tell(office, time, "en_GB", "Asia/Tokyo"), "Closed, opens tomorrow at 09:00"); /* 21:00 */
        QCOMPARE(tell(office, time, "en_GB", "Asia/Kolkata"), "Closes in 30 min");              /* 17:30 */
        QCOMPARE(tell(office, time, "en_GB", "Nowhere"), "");
        QCOMPARE(tell(office, time, "en_GB", ""), "");
        /* several maps in the same list */
        OpeningTexts texts(utc(time), formatOf("en_GB"));
        QCOMPARE(texts.text(placeOf(office)).text, "Open until 18:00");
        QCOMPARE(texts.text(placeOf(office, "Asia/Kolkata")).text, "Closes in 30 min");
        QCOMPARE(texts.text(placeOf(office)).text, "Open until 18:00");
        PlaceHours newer = placeOf(office);
        newer.build = 2026120101;
        QCOMPARE(texts.text(newer).text, "");
    }

    void arrival_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("english");
        QTest::addColumn<QString>("german");
        const auto row = [](const char *name, const QString &hours, const char *time, const char *english,
                            const char *german) {
            QTest::newRow(name) << hours << QString(time) << QString(english) << QString::fromUtf8(german);
        };
        row("open", office, "2026-11-16T12:00:00Z", "", "");
        row("open for a bit more than half an hour", office, "2026-11-16T17:29:59Z", "", "");
        row("closes after it", office, "2026-11-16T17:50:00Z", "Closes 10 min after you arrive (17:50)",
            "Schlie\u00dft 10 min nach Ihrer Ankunft (17:50)");
        row("closed", office, "2026-11-16T19:40:00Z", "Closed when you arrive (19:40)",
            "Bei Ihrer Ankunft geschlossen (19:40)");
        row("closed to the second", office, "2026-11-16T18:00:00Z", "Closed when you arrive (18:00)",
            "Bei Ihrer Ankunft geschlossen (18:00)");
        row("opens after it", office, "2026-11-16T08:45:00Z", "Opens 15 min after you arrive (08:45)",
            "\u00d6ffnet 15 min nach Ihrer Ankunft (08:45)");
        row("may be closed", office + "!", "2026-11-16T19:40:00Z", "May be closed when you arrive (19:40)",
            "Bei Ihrer Ankunft evtl. geschlossen (19:40)");
        row("may close", office + "!", "2026-11-16T17:50:00Z", "May close 10 min after you arrive (17:50)",
            "Schlie\u00dft evtl. 10 min nach Ihrer Ankunft (17:50)");
        row("may open", office + "!", "2026-11-16T08:45:00Z", "May open 15 min after you arrive (08:45)",
            "\u00d6ffnet evtl. 15 min nach Ihrer Ankunft (08:45)");
        row("not known", "", "2026-11-16T19:40:00Z", "", "");
        row("wrong clock", office, "2025-11-16T19:40:00Z", "", "");
    }
    void arrival() {
        QFETCH(QString, hours);
        QFETCH(QString, time);
        const auto tell = [&](const char *locale) {
            OpeningTexts texts(utc(time), formatOf(locale));
            return arrival_text(texts.state(placeOf(hours)), utc(time).time(), texts.format()).text;
        };
        QTEST(tell("en_GB"), "english");
        QVERIFY(load("de"));
        QTEST(tell("de_DE"), "german");
    }

    void table_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("locale");
        QTest::addColumn<QStringList>("lines");
        const auto row = [](const char *name, const QString &hours, const char *time, const char *language,
                            const char *locale, const QStringList &lines) {
            QTest::newRow(name) << hours << QString(time) << QString(language) << QString(locale) << lines;
        };
        const char *monday = "2026-11-16T12:00:00Z";
        row("office", office, monday, "C", "en_GB",
            {"* Today, Monday: 09:00\u201318:00", "Tue \u2013 Fri: 09:00\u201318:00", "Sat \u2013 Sun: Closed"});
        row("office in German", office, monday, "de", "de_DE",
            {"* Heute, Montag: 09:00\u201318:00", "Di \u2013 Fr: 09:00\u201318:00", "Sa \u2013 So: Geschlossen"});
        row("12 hours", office, "2026-11-22T12:00:00Z", "C", "en_US",
            {"* Today, Sunday: Closed", "Mon \u2013 Fri: 9:00 AM \u2013 6:00 PM", "Saturday: Closed"});
        row("two times a day", "540-720,780-1080", monday, "C", "en_GB",
            {"* Today, Monday: 09:00\u201312:00 + 13:00\u201318:00", "Tue \u2013 Sun: Closed"});
        row("always", "0-10080", monday, "C", "en_GB",
            {"* Today, Monday: Open 24 hours", "Tue \u2013 Sun: Open 24 hours"});
        row("seasons", "0401-1031:" + daily(600, 1020) + "|1225-0101:" + daily(720, 840) + "!", monday, "C", "en_GB",
            {"* Today, Monday: Closed", "Tue \u2013 Sun: Closed", "= 25 December \u2013 1 January: 12:00\u201314:00",
             "= 1 April \u2013 31 October: 10:00\u201317:00",
             "# The hours may differ, for example on public holidays"});
        row("season with days", "0401-1031:" + office, monday, "de", "de_DE",
            {"* Heute, Montag: Geschlossen", "Di \u2013 So: Geschlossen", "= 1. April \u2013 31. Oktober",
             "Mo \u2013 Fr: 09:00\u201318:00", "Sa \u2013 So: Geschlossen"});
        row("Christmas", daily(600, 1020) + "|1225-1225:", monday, "C", "en_GB",
            {"* Today, Monday: 10:00\u201317:00", "Tue \u2013 Sun: 10:00\u201317:00", "= 25 December: Closed"});
        row("on Christmas", daily(600, 1020) + "|1225-1225:", "2026-12-25T12:00:00Z", "C", "en_GB",
            {"* Today, Friday: Closed", "Sat \u2013 Thu: 10:00\u201317:00", "= On all other days: 10:00\u201317:00",
             "# The hours may differ, for example on public holidays"}); /* on 26 December */
        row("wrong clock", daily(600, 1020), "1970-01-01T00:00:00Z", "C", "en_GB",
            {"Every day: 10:00\u201317:00",
             "# The date of this device is wrong, so it isn't known whether the place is open now"});
        row("wrong clock in America", office, "1970-01-01T00:00:00Z", "C", "en_US",
            {"Sunday: Closed", "Mon \u2013 Fri: 9:00 AM \u2013 6:00 PM", "Saturday: Closed",
             "# The date of this device is wrong, so it isn't known whether the place is open now"});
        row("not known", "", monday, "C", "en_GB", {});
    }
    void table() {
        QFETCH(QString, hours);
        QFETCH(QString, time);
        QFETCH(QString, language);
        QFETCH(QString, locale);
        load(qPrintable(language));
        QTEST(tableOf(hours, time, qPrintable(locale)), "lines");
        /* what somebody has written is the last line */
        QFETCH(QStringList, lines);
        if (lines.isEmpty()) return;
        QCOMPARE(
            tableOf(hours, time, qPrintable(locale), "Mo-Fr 09:00-18:00; PH off").last(),
            "# OpenStreetMap: Mo-Fr 09:00-18:00; PH off");
    }

    /** The user has to know that they aren't the times of his own clock */
    void tableOfAnotherZone() {
        const QDateTime now = utc("2026-11-16T12:00:00Z");
        const auto noteOf = [&](const QString &zone) {
            OpeningTexts texts(now, formatOf("en_GB"));
            const std::vector<HoursRow> table = hours_table(placeOf(office, zone), "", texts);
            return table.back().kind == Kind::Note ? table.back().label : QString();
        };
        const int here = now.toLocalTime().offsetFromUtc();
        QCOMPARE(noteOf("Asia/Tokyo").isEmpty(), here == 9 * 3600);
        QCOMPARE(noteOf("Europe/London").isEmpty(), here == 0);
        if (here != 9 * 3600) QCOMPARE(noteOf("Asia/Tokyo"), "The times are the ones at the place. It is 21:00 there.");
    }

    /** The clock of the device has milliseconds. That must not look like another zone, whatever its offset is. */
    void tableOfTheSameZone() {
        for (const char *day : {"2026-11-16T12:00:00.500Z", "2027-07-05T11:00:00.001Z", "2027-07-05T11:00:00.999Z"}) {
            const QDateTime now = QDateTime::fromString(day, Qt::ISODateWithMs);
            QVERIFY(now.isValid() && now.time().msec() > 0);
            /* any zone with the same time as the device, the tests also run elsewhere */
            const int here = now.toLocalTime().offsetFromUtc();
            int count = 0;
            for (const char *zone :
                 {"Europe/London", "Europe/Berlin", "Europe/Helsinki", "America/New_York", "America/Los_Angeles",
                  "Asia/Tokyo", "Atlantic/Reykjavik", "Asia/Kolkata"}) {
                OpeningTexts texts(now, formatOf("en_GB"));
                const std::vector<HoursRow> table = hours_table(placeOf(office, zone), "", texts);
                const bool has_note = table.back().kind == Kind::Note;
                const bool is_here = QTimeZone(zone).offsetFromUtc(now) == here;
                QCOMPARE(has_note, !is_here);
                count += is_here;
            }
            if (!count) QSKIP("The device is in a zone that isn't in the list");
        }
    }

    /** The map doesn't know when a public holiday is, but these ones are the same everywhere */
    void holidays_data() {
        QTest::addColumn<QString>("hours");
        QTest::addColumn<QString>("time");
        QTest::addColumn<QString>("expected");
        const auto row = [](const char *name, const QString &hours, const char *time, const char *expected) {
            QTest::newRow(name) << hours << QString(time) << QString(expected);
        };
        const QString museum = daily(600, 1020);
        row("Christmas", museum, "2026-12-25T12:00:00Z", "Open until 17:00 (may differ)");
        row("second day", museum, "2026-12-26T16:50:00Z", "Closes in 10 min (may differ)");
        row("New Year", museum, "2027-01-01T12:00:00Z", "Open until 17:00 (may differ)");
        row("the day before", museum, "2026-12-24T12:00:00Z", "Open until 17:00");
        row("the evening before", museum, "2026-12-24T18:00:00Z", "Closed, opens tomorrow at 10:00 (may differ)");
        row("the day after", museum, "2026-12-27T12:00:00Z", "Open until 17:00");
        row("the hours have that day", museum + "|1225-1225:", "2026-12-25T12:00:00Z",
            "Closed, opens tomorrow at 10:00 (may differ)");
        row("they have both days", museum + "|1225-1226:", "2026-12-25T12:00:00Z", "Closed, opens Sun 10:00");
        row("they have the whole week", museum + "|1224-0102:" + daily(720, 840), "2027-01-01T12:30:00Z",
            "Open until 14:00");
        row("a season isn't about it", "1101-0228:" + museum, "2026-12-25T12:00:00Z", "Open until 17:00 (may differ)");
        row("until midnight", daily(960, 1440), "2026-12-24T20:00:00Z", "Open until midnight");
        row("open over it", "420-8520", "2026-12-23T12:00:00Z", "Open until Sat 22:00 (may differ)");
        row("always", "0-10080", "2026-12-25T12:00:00Z", "Open 24 hours");
        row("always, but not in August", "0-10080|0801-0831:", "2026-12-25T12:00:00Z", "Open 24 hours (may differ)");
        row("closed all winter", "0401-1031:" + museum, "2026-12-25T12:00:00Z", "Closed for the season, opens 1 April");
        row("never", "0101-1231:", "2026-12-25T12:00:00Z", "Closed");
        row("may differ anyway", museum + "!", "2026-12-25T12:00:00Z", "Open until 17:00 (may differ)");
    }
    void holidays() {
        QFETCH(QString, hours);
        QFETCH(QString, time);
        QTEST(tell(hours, time), "expected");
    }

    void ownHours() {
        const auto has = [](const char *hours, int month, int day) {
            return OpeningHours::parse(QString(hours)).hasOwnHours(QDate(2026, month, day));
        };
        QVERIFY(has("540-1020|1225-1226:", 12, 25) && has("540-1020|1225-1226:", 12, 26));
        QVERIFY(!has("540-1020|1225-1226:", 12, 27) && !has("540-1020", 12, 25) && !has("", 12, 25));
        QVERIFY(has("540-1020|1220-0105:", 1, 1) && has("540-1020|1231-0101:", 12, 31));
        QVERIFY(!has("540-1020|1201-1231:", 12, 25) && !has("1101-0229:540-1020", 1, 1));
        QVERIFY(!OpeningHours::parse(u"540-1020|1225-1226:").hasOwnHours({}));
    }

    /** What the map compiler can't evaluate */
    void readableHours_data() {
        QTest::addColumn<QString>("original");
        QTest::addColumn<QString>("english");
        QTest::addColumn<QString>("german");
        const auto row = [](const char *original, const char *english, const char *german) {
            QTest::newRow(original) << original << QString::fromUtf8(english) << QString::fromUtf8(german);
        };
        row("Mo-Fr 09:00-17:00; PH off", "Mon-Fri 09:00-17:00; public holidays closed",
            "Mo-Fr 09:00-17:00; Feiertage geschlossen");
        row("24/7", "open 24 hours", "rund um die Uhr ge\u00f6ffnet");
        row("sunrise-sunset", "sunrise-sunset", "Sonnenaufgang-Sonnenuntergang");
        row("SH Tu,Th 10:00+", "school holidays Tue,Thu 10:00+", "Schulferien Di,Do 10:00+");
        row("Dec 25-Jan 1 closed", "Dec 25-Jan 1 closed", "Dez. 25-Jan. 1 geschlossen");
        row("\"by appointment\"", "\"by appointment\"", "\"by appointment\"");
        row("Mo \"off peak Mo\" 10:00", "Mon \"off peak Mo\" 10:00", "Mo \"off peak Mo\" 10:00");
        row("\"never closed", "\"never closed", "\"never closed");
        row("mo-fr 9-5", "mo-fr 9-5", "mo-fr 9-5"); /* it could mean anything */
        row("", "", "");
    }
    void readableHours() {
        QFETCH(QString, original);
        /* the names of the months differ between the versions of the language data */
        const auto text = [&](const char *locale) {
            return readable_hours(original, formatOf(locale)).replace("Dez ", "Dez. ").replace("Jan ", "Jan. ");
        };
        QTEST(readable_hours(original, formatOf("en_GB")), "english");
        QVERIFY(load("de"));
        QTEST(text("de_DE"), "german");
    }

    /** It is asked for while the user scrolls */
    void isFast() {
        const PlaceHours place = placeOf(office);
        OpeningTexts texts(utc("2026-11-16T12:00:00Z"), formatOf("en_GB"));
        int count = 0;
        QBENCHMARK {
            for (int i = 0; i < 100; i++) count += !texts.text(place).text.isEmpty();
        }
        QVERIFY(count >= 100);
    }
};

QTEST_GUILESS_MAIN(TestOpeningTexts)
#include "testOpeningTexts.moc"
