#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <vector>

#include "config_loader.h"
#include "core/driver_alerts.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/prompt_builder.h"
#include "core/prompt_parts.h"
#include "core/router.h"
#include "core/street_flags.h"
#include "core/translations.h"
#include "core/vehicle_profile.h"
#include "lane_text.h"
#include "map_fixture.h"
#include "simulated_drive.h"

namespace {

using enum ManeuverAction;

/** The languages whose prompts are in tests/data/prompts, with names like the ones on their roads */
struct Language {
    const char *code;
    QString street, abbreviated; /**< Two streets */
    QString road, motorway;      /**< Numbers */
    QString places;              /**< On the sign of a motorway, there may be several */
};

const std::vector<Language> languages = {
    {"en", "High Street", "Station Rd", "A 41", "M1", "Watford;London"},
    {"de", "Hauptstraße", "Bahnhofstr.", "B 13", "A 9", "Nürnberg;Berlin"},
    {"fr", "Rue de la Paix", "Av. Jean Jaurès", "D 906", "A 6", "Lyon;Mâcon"},
    {"hu", "Kossuth Lajos utca", "Szent István krt.", "81", "M1", "Budapest;Tatabánya"},
};

const std::vector<std::pair<const char *, ManeuverAction>> actions = {
    {"straight on", Straight},      {"slightly left", SlightLeft},    {"left", Left},
    {"sharply left", SharpLeft},    {"slightly right", SlightRight},  {"right", Right},
    {"sharply right", SharpRight},  {"keep left", KeepLeft},          {"keep right", KeepRight},
    {"exit on the left", ExitLeft}, {"exit on the right", ExitRight}, {"merge left", MergeLeft},
    {"merge right", MergeRight},
};

/** Everything that can be said, but not with each distance */
std::vector<RouteManeuver> allManeuvers(const Language &language) {
    std::vector<RouteManeuver> ret;
    const auto add = [&](RouteManeuver maneuver) {
        ret.push_back(maneuver);
        maneuver.streetName = language.street;
        ret.push_back(maneuver);
        maneuver.streetNameSystematic = language.road;
        ret.push_back(maneuver);
        maneuver.streetName.clear();
        ret.push_back(maneuver);
        maneuver.streetNameSystematic.clear();
        maneuver.destination = language.places;
        ret.push_back(maneuver);
    };
    for (const auto &[name, action] : actions) add({.action = action});
    add({.action = UTurnLeft});
    add({.action = UTurnRight});
    for (const int exit : {1, 2, 3, 5, 6, 7, 10, 11}) add({.action = RoundaboutExit, .exitNumber = exit});
    for (const ManeuverAction action : {Waypoint, Arrive}) {
        for (const int away : {0, 160, 1100}) ret.push_back({.action = action, .distanceToPlace = away});
    }
    return ret;
}

struct LaneName {
    int count, first, end; /**< How many there are, and which ones are right */
};
/** The ones that have a name */
constexpr LaneName laneNames[] = {{3, 0, 1}, {3, 0, 2}, {4, 0, 3}, {3, 2, 3},
                                  {3, 1, 3}, {4, 1, 4}, {3, 1, 2}, {4, 1, 3}};

Lanes theLanes(int count, int first, int end) {
    Lanes ret;
    for (int i = 0; i < count; i++) {
        const bool isRight = i >= first && i < end;
        ret.push_back(
            {.arrows = isRight     ? LaneArrow::Through
                       : i < first ? LaneArrow::Left
                                   : LaneArrow::Right,
             .advice = isRight ? LaneAdvice::Recommended : LaneAdvice::Wrong});
    }
    return ret;
}

QString readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).remove(QLatin1Char('\r')) : QString();
}

}  // namespace

/**
 * The instructions for the driver in all languages that have a file in the folder locale of the build.
 *
 * The ones in English, German, French and Hungarian are in tests/data/prompts/<language>.txt, so that somebody who
 * speaks the language can read them. After a change they are written again if NAVIT_UPDATE_GOLDEN is set.
 */
class TestPrompts : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::vector<VehicleProfile> m_profiles;

    static bool load(const QString &language) { return Translations::load(language, NAVIT_TEST_LOCALE_DIR); }

    static QStringList allLanguages() {
        QStringList ret = QDir(NAVIT_TEST_LOCALE_DIR).entryList({"navit_*.qm"});
        for (QString &file : ret) file = file.mid(6, file.size() - 9);
        return ret;
    }

    /** From a town over a motorway to the next one, with two turns in quick succession, a waypoint and a destination
     * that is away from the street */
    static QByteArray routeMap(const Language &language) {
        const auto way = [](const QByteArray &type, int flags, const QByteArray &names, const QByteArray &points) {
            return "type=" + type + " flags=" + QByteArray::number(AF_ALL | flags) + names + '\n' + points;
        };
        const auto name = [](const QString &text) { return " street_name=\"" + text.toUtf8() + '"'; };
        const auto number = [](const QString &text) { return " street_name_systematic=\"" + text.toUtf8() + '"'; };
        const auto sign = [](const QString &text) { return " street_destination=\"" + text.toUtf8() + '"'; };
        const QByteArray street = "street_3_city", motorway = "highway_land";
        const int around = AF_ONEWAY | AF_ROUNDABOUT;
        return way(street, 0, name(language.street), "11.5000 48.1000\n11.5150 48.1000\n") +
               way(street, 0, name("Other"), "11.5150 48.1000\n11.5200 48.1000\n") +
               way(street, 0, name(language.abbreviated), "11.5150 48.1000\n11.5150 48.10912\n") +
               way(street, around, {}, "11.5150 48.10912\n11.51527 48.1093\n") +
               way(street, around, {}, "11.51527 48.1093\n11.5150 48.10948\n") +
               way(street, around, {}, "11.5150 48.10948\n11.51473 48.1093\n") +
               way(street, around, {}, "11.51473 48.1093\n11.5150 48.10912\n") +
               way(street, 0, name("Other"), "11.51527 48.1093\n11.5200 48.1093\n") +
               way(street, 0, name("Other"), "11.51473 48.1093\n11.5100 48.1093\n") +
               way("street_3_land", 0, number(language.road), "11.5150 48.10948\n11.5150 48.1200\n") +
               way("street_3_land", 0, number(language.road), "11.5150 48.1200\n11.5150 48.1250\n") +
               way("ramp", AF_ONEWAY, sign(language.places), "11.5150 48.1200\n11.5170 48.1212\n11.5197 48.1300\n") +
               way(motorway, AF_ONEWAY, number(language.motorway), "11.5200 48.1150\n11.5197 48.1300\n") +
               way(motorway, AF_ONEWAY, number(language.motorway), "11.5197 48.1300\n11.5197 48.1700\n") +
               way(motorway, AF_ONEWAY, number(language.motorway), "11.5197 48.1700\n11.5197 48.1900\n") +
               way("ramp", AF_ONEWAY, sign(language.places), "11.5197 48.1700\n11.5205 48.1712\n11.5230 48.1720\n") +
               way(street, 0, name("Other"), "11.5230 48.1720\n11.5230 48.1760\n") +
               way(street, 0, name(language.street), "11.5230 48.1720\n11.5231 48.1713\n") +
               way(street, 0, name("Other"), "11.5231 48.1713\n11.5225 48.1713\n") +
               way(street, 0, name(language.abbreviated), "11.5231 48.1713\n11.5400 48.1713\n");
    }

    /** What is shown and said while a vehicle drives the whole route */
    QString drive(const Language &language, bool imperial) {
        const QString path = m_dir.filePath(QStringLiteral("route.txt"));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return {};
        file.write(routeMap(language));
        file.close();
        const Map map = MapFixture::open("textfile", path);
        if (!map) return {};

        Router router;
        router.setMaps(MapCollection({map}));
        router.setProfile(&*std::ranges::find(m_profiles, QStringLiteral("car"), &VehicleProfile::name));
        Navigation navigation;
        navigation.setImperial(imperial);
        SimulatedDrive vehicle(router, navigation);
        navigation.setRouter(&router);
        const auto place = [](double lat, double lng) { return *from_geo(projection_mg, {lat, lng}); };
        /* its first position is some way beside the street */
        router.setPosition(place(48.1022, 11.5010), projection_mg, false);
        router.setDestinations(
            {{place(48.1713, 11.5300), projection_mg, {}}, {place(48.1743, 11.5390), projection_mg, {}}}, false);
        const RouteState state = router.state();
        QString list;
        for (const Maneuver &maneuver : navigation.maneuvers()) list += "           " + maneuver.longText + '\n';

        vehicle.speedLimit = [&](double driven) {
            const auto next = std::ranges::upper_bound(state.route->segments, driven, {}, &RouteSegment::distanceTo);
            return next == state.route->segments.begin() ? 50. : std::max(std::prev(next)->speed, 50);
        };
        for (const RouteManeuver &maneuver : state.route->maneuvers) {
            const bool isTurn =
                maneuver.action == Left || maneuver.action == Right || maneuver.action == RoundaboutExit;
            if (isTurn) vehicle.slowPlaces.push_back({static_cast<double>(maneuver.distanceTo), 25});
        }
        vehicle.run();
        QString ret;
        for (const SimulatedDrive::Prompt &prompt : vehicle.prompts)
            ret += QStringLiteral("  %1 m  %2\n").arg(qRound(prompt.driven), 5).arg(prompt.text);
        return QStringLiteral(" On the screen at the start:\n") + list + " The voice, and how far the vehicle is:\n" +
               ret;
    }

    /** All situations in the language that is loaded */
    static QString situations(const Language &language) {
        const PromptBuilder prompts;
        QString ret;
        const auto add = [&](const QString &title, const RouteManeuver &maneuver, int distance, bool imperial = false) {
            const QString voice = prompts.spoken(maneuver, distance, imperial).text();
            const QString screen = prompts.shown(maneuver, distance, imperial);
            ret += QStringLiteral("  %1 | %2").arg(title, -38).arg(voice);
            if (screen != voice) ret += " | " + screen;
            ret += '\n';
        };
        ret += "SITUATIONS (voice | screen, if it is different)\n";
        for (const auto &[name, action] : actions) {
            const QString title = QLatin1String(name);
            add(title + ", now", {.action = action}, 0);
            add(title + ", now, street", {.action = action, .streetName = language.street}, 0);
            add(title + ", now, place", {.action = action, .destination = language.places}, 0);
            add(title + ", 500 m", {.action = action}, 500);
            add(title + ", 500 m, number", {.action = action, .streetNameSystematic = language.road}, 500);
            add(title + ", 500 m, place", {.action = action, .destination = language.places}, 500);
        }
        add("turn around, now", {.action = UTurnLeft}, 0);
        add("turn around, 500 m", {.action = UTurnLeft}, 500);
        for (int exit = 1; exit <= 11; exit++)
            add(QStringLiteral("roundabout, exit %1").arg(exit), {.action = RoundaboutExit, .exitNumber = exit}, 0);
        add("roundabout, now, street", {.action = RoundaboutExit, .streetName = language.street, .exitNumber = 2}, 0);
        add("roundabout, now, place", {.action = RoundaboutExit, .destination = language.places, .exitNumber = 2}, 0);
        add("roundabout, 500 m", {.action = RoundaboutExit, .exitNumber = 2}, 500);
        add("roundabout, 500 m, number",
            {.action = RoundaboutExit, .streetNameSystematic = language.road, .exitNumber = 2}, 500);
        add("roundabout, 500 m, place", {.action = RoundaboutExit, .destination = language.places, .exitNumber = 2},
            500);
        for (const auto &[name, action] : {std::pair("waypoint", Waypoint), std::pair("destination", Arrive)}) {
            const QString title = QLatin1String(name);
            add(title + ", now", {.action = action}, 0);
            add(title + ", 500 m", {.action = action}, 500);
            add(title + " 300 m beside the road, now", {.action = action, .distanceToPlace = 300}, 0);
            add(title + " 300 m beside it, 500 m", {.action = action, .distanceToPlace = 300}, 500);
        }

        ret += "\nTWO MANEUVERS IN ONE PROMPT (voice)\n";
        const auto both = [&](const QString &title, const RouteManeuver &first, const RouteManeuver &second,
                              int distance) {
            ret += QStringLiteral("  %1 | %2\n")
                       .arg(title, -38)
                       .arg(prompts.spoken(first, distance, false, &second).text());
        };
        const RouteManeuver left{.action = Left, .streetName = language.street};
        for (const auto &[name, action] : actions) {
            if (action != Straight)
                both(QStringLiteral("left, then %1").arg(QLatin1String(name)), left, {.action = action}, 0);
        }
        both("left, then turn around", left, {.action = UTurnLeft}, 0);
        both("left, then a roundabout", left, {.action = RoundaboutExit, .exitNumber = 2}, 0);
        both("left, then the waypoint", left, {.action = Waypoint}, 0);
        both("left, then the destination", left, {.action = Arrive}, 0);
        both("200 m, left, then right", left, {.action = Right}, 200);
        both(
            "roundabout, then right", {.action = RoundaboutExit, .streetName = language.street, .exitNumber = 2},
            {.action = Right}, 0);
        both("exit, then keep left", {.action = ExitRight, .destination = language.places}, {.action = KeepLeft}, 0);

        ret += "\nEXITS WITH A NUMBER (voice | screen)\n";
        for (const bool isJunction : {true, false}) {
            for (const auto &[side, action] : {std::pair("left", ExitLeft), std::pair("right", ExitRight)}) {
                const auto exit = [&, action = action](const QString &distance, int meters, const QStringList &places) {
                    add(QStringLiteral("%1 on the %2%3%4")
                            .arg(
                                QLatin1String(isJunction ? "junction" : "exit"), QLatin1String(side), distance,
                                QLatin1String(places.isEmpty() ? "" : ", place")),
                        {.action = action, .sign = {.exit = "32", .places = places, .country = isJunction ? 826 : 0}},
                        meters);
                };
                exit(", now", 0, {});
                exit(", now", 0, {language.places.section(';', 0, 0)});
                exit(", 500 m", 500, {});
                exit(", 500 m", 500, {language.places.section(';', 0, 0)});
            }
        }

        ret += "\nLANES (after an instruction | where nobody turns)\n";
        for (const auto &[count, first, end] : laneNames) {
            const Lanes lanes = theLanes(count, first, end);
            ret += QStringLiteral("  %1 | %2 | %3\n")
                       .arg(LaneText::of(lanes).constData(), -38)
                       .arg(
                           prompts.withLanes(prompts.spoken({.action = Right}, 200, false), lanes).text(),
                           prompts.spokenLanes(lanes, 500, false).text());
        }

        ret += "\nROADS (name and number on the map | voice | screen)\n";
        const auto road = [&](ManeuverAction action, const QString &name, const QString &number,
                              ItemType type = type_street_3_city) {
            const RouteManeuver maneuver{
                .action = action, .streetName = name, .streetNameSystematic = number, .nextRoadType = type};
            add(name + (name.isEmpty() || number.isEmpty() ? "" : " + ") + number, maneuver, 0);
        };
        road(Left, language.abbreviated, {});
        road(Left, language.street, language.road);
        road(KeepLeft, language.street, language.road);
        road(MergeLeft, language.street, language.motorway, type_highway_land);
        road(Left, {}, language.motorway + ";E 45");
        road(Left, {}, "81");
        for (const QString &sign :
             {language.road + ' ' + language.places.section(';', 0, 0), QStringLiteral("A4067 Pontardawe, Neath (W)")})
            add("exit: " + sign, {.action = ExitLeft, .destination = sign}, 0);

        ret += "\nDISTANCES (voice | screen)\n";
        for (const bool imperial : {false, true}) {
            const QList<int> meters = imperial ? QList<int>{10,   30,   60,   150,  240,  402,  536,  805,   1073,
                                                            1207, 1609, 2012, 2414, 3219, 4023, 4828, 19312, 80467}
                                               : QList<int>{10,   30,   80,   150,   300,   900,   1000,  1500,
                                                            2000, 2500, 3000, 12000, 21000, 45000, 130000};
            for (const int distance : meters)
                add(QStringLiteral("%1 m%2").arg(distance).arg(imperial ? ", imperial" : ""), {.action = Left},
                    distance, imperial);
        }
        ret += "\nTHE ROUTE BEGINS SOMEWHERE ELSE (voice)\n";
        for (const bool imperial : {false, true}) {
            for (const int distance : {170, 402, 805, 1000, 1207, 1609, 2414, 4023, 8000})
                ret += QStringLiteral("  %1 | %2\n")
                           .arg(QStringLiteral("%1 m%2").arg(distance).arg(imperial ? ", imperial" : ""), -38)
                           .arg(prompts.spokenBeginning(distance, imperial).text());
        }
        return ret;
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(MapFixture::init());
        NavitVehicleProfilesConfig config;
        QString error;
        QVERIFY2(
            ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, &error),
            qPrintable(error));
        m_profiles = VehicleProfile::fromConfig(config);
    }

    void cleanup() { Translations::load("C"); }

    void prompts_data() {
        QTest::addColumn<int>("index");
        for (std::size_t i = 0; i < languages.size(); i++) QTest::newRow(languages[i].code) << static_cast<int>(i);
    }

    /** Compares with the files that can be read by somebody who speaks the language */
    void prompts() {
        QFETCH(int, index);
        const Language &language = languages[index];
        QVERIFY(load(language.code));
        const QString text = QStringLiteral("Prompts in the language \"%1\", written by test_prompts\n\n")
                                 .arg(QLatin1String(language.code)) +
                             "A ROUTE\n" + drive(language, false) + "\nTHE SAME ROUTE WITH MILES\n" +
                             drive(language, true) + '\n' + situations(language);
        const QString path = QStringLiteral(NAVIT_TEST_DATA_DIR "/prompts/%1.txt").arg(QLatin1String(language.code));
        if (qEnvironmentVariableIsSet("NAVIT_UPDATE_GOLDEN")) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text.toUtf8());
            return;
        }
        const QStringList lines = text.split('\n'), expected = readFile(path).split('\n');
        for (qsizetype i = 0; i < std::min(lines.size(), expected.size()); i++) QCOMPARE(lines[i], expected[i]);
        QCOMPARE(lines.size(), expected.size());
    }

    /** Each language has either all of the sentences, or enough of the old ones, or it is in English */
    void sourceOfEachLanguage() {
        QStringList complete, english;
        int old = 0;
        for (const QString &language : allLanguages()) {
            QVERIFY(load(language));
            const PromptBuilder::Source source = PromptBuilder().source();
            if (source == PromptBuilder::Source::Sentences) complete << language;
            if (source == PromptBuilder::Source::OldSentences) old++;
            if (source == PromptBuilder::Source::English && !language.startsWith("en")) english << language;
        }
        /* A new translation may be added to the first list. If one is missing there, a text has been changed. */
        QCOMPARE(complete, (QStringList{"de", "de_CH", "fr", "fr_CH", "hu"}));
        QCOMPARE_GE(old, 45);
        /* not more than before, their translations have never been complete */
        QVERIFY2(english.size() <= 24, qPrintable(english.join(' ')));

        Translations::load("C");
        QCOMPARE(PromptBuilder().source(), PromptBuilder::Source::English);
    }

    void allLanguagesArePlausible_data() {
        QTest::addColumn<QString>("language");
        for (const QString &language : allLanguages()) QTest::newRow(qPrintable(language)) << language;
    }

    /** No language says something with holes, wrong numbers or English words in it */
    void allLanguagesArePlausible() {
        QFETCH(QString, language);
        static const QRegularExpression word("\\p{L}+"), number("\\d+");
        /* "exit", "route" and the units are also words of other languages */
        static const QSet<QString> englishWords = {
            "turn",       "left",   "right",  "keep",     "take",    "the",         "onto",     "towards", "merge",
            "roundabout", "reach",  "you",    "have",     "your",    "destination", "ends",     "feet",    "miles",
            "now",        "soon",   "first",  "second",   "third",   "from",        "waypoint", "make",    "straight",
            "continue",   "meters", "around", "slightly", "sharply", "easily",      "strongly"};
        /* words that are the same, or that were borrowed */
        static const QSet<QString> borrowed = {"fr destination", "fr continue", "fr_CH destination", "fr_CH continue",
                                               "fr miles",       "fr_CH miles", "pt continue",       "sv destination",
                                               "ta turn",        "tr feet",     "da destination",    "it waypoint"};
        const Language names{"", "Xaver", "", "Q 47", "", "Zagreb"};
        std::vector<std::vector<Prompt>> english;
        const std::vector<RouteManeuver> maneuvers = allManeuvers(names);
        const QList<int> distances{0, 30, 500, 1000, 1500, 3000, 5000, 20000};

        const PromptBuilder original;
        QVERIFY(load(language));
        const PromptBuilder prompts;
        const bool isEnglish = prompts.source() == PromptBuilder::Source::English;
        const bool isOld = prompts.source() == PromptBuilder::Source::OldSentences;
        for (const bool imperial : {false, true}) {
            for (const RouteManeuver &maneuver : maneuvers) {
                for (const int distance : distances) {
                    const QString voice = prompts.spoken(maneuver, distance, imperial).text();
                    /* the old translations don't have it, and find_maneuvers() doesn't use it */
                    if (isOld && maneuver.action == Straight && voice.isEmpty()) continue;
                    /* the old ones only say it at the end */
                    const bool isAway = PromptBuilder::isAway(maneuver);
                    QCOMPARE(voice.isEmpty(), isOld && isAway && distance > 0);
                    if (isEnglish) {
                        QCOMPARE(voice, original.spoken(maneuver, distance, imperial).text());
                        continue;
                    }
                    const QString screen = prompts.shown(maneuver, distance, imperial);
                    QVERIFY2(
                        !distance || screen.contains(PromptBuilder::shownDistance(distance, imperial)),
                        qPrintable(screen));
                    for (const QString &text :
                         {voice.isEmpty() ? screen : voice, screen, prompts.shownAction(maneuver, imperial)}) {
                        QVERIFY2(!text.isEmpty(), qPrintable(QString::number(int(maneuver.action))));
                        for (const char *wrong : {"%", "|", "  ", " ,", " :", "()"})
                            QVERIFY2(!text.contains(QLatin1String(wrong)), qPrintable(text));
                        QCOMPARE(text.trimmed(), text);
                        QVERIFY2(!text[0].isLower(), qPrintable(text));
                        for (const QRegularExpressionMatch &match : word.globalMatch(text)) {
                            const QString found = match.captured().toLower();
                            QVERIFY2(
                                !englishWords.contains(found) || borrowed.contains(language + ' ' + found),
                                qPrintable(text));
                        }
                    }
                    /* the numbers are right */
                    if (imperial || isAway || maneuver.action == RoundaboutExit || !distance) continue;
                    for (const QRegularExpressionMatch &match : number.globalMatch(QString(voice).remove("Q47"))) {
                        const int value = match.captured().toInt();
                        QVERIFY2(value == distance || value * 1000 == distance, qPrintable(voice));
                    }
                }
            }
        }
    }

    void twoManeuversInOnePrompt_data() { allLanguagesArePlausible_data(); }

    /** The second sentence has the same language as the first one, otherwise there are two prompts */
    void twoManeuversInOnePrompt() {
        QFETCH(QString, language);
        QVERIFY(load(language));
        const PromptBuilder prompts;
        const RouteManeuver first{.action = Left, .streetName = "Xaver"};
        QSet<QString> texts;
        for (const RouteManeuver &second : allManeuvers({"", "Xaver", "", "", "", ""})) {
            const QString alone = prompts.spoken(first, 200, false).text();
            const QString text = prompts.spoken(first, 200, false, &second).text();
            /* nobody has to go straight on, and the distance to the place would be too much */
            const bool isMissing = prompts.source() == PromptBuilder::Source::OldSentences ||
                                   second.action == Straight || PromptBuilder::isAway(second);
            QCOMPARE(prompts.canFollow(second), !isMissing);
            QCOMPARE(text == alone, isMissing);
            if (isMissing) continue;
            QVERIFY2(text.startsWith(alone + ". "), qPrintable(text));
            const QString then = text.sliced(alone.size() + 2);
            QVERIFY2(then[0].isUpper() && !then.contains('%') && !then.contains('|'), qPrintable(then));
            QCOMPARE(then.contains("Then"), prompts.source() == PromptBuilder::Source::English);
            texts << then;
        }
        /* a sentence of its own for each of them, and for 8 exits of a roundabout. Both ways to turn around are the
         * same. */
        if (!texts.isEmpty()) QCOMPARE(texts.size(), 12 + 1 + 8 + 2);
    }

    void exitsWithANumber() {
        const PromptBuilder prompts;
        const auto spoken = [&](const Signpost &sign, RouteManeuver maneuver = {.action = ExitLeft}, int distance = 0) {
            maneuver.sign = sign;
            return prompts.spoken(maneuver, distance, true).text();
        };
        QCOMPARE(
            spoken({.exit = "32", .places = {"Cardiff", "Merthyr Tydfil"}, .country = 826}),
            "Take the exit on the left, junction 32, towards Cardiff");
        QCOMPARE(
            spoken({.exit = "33A", .roads = {{.text = "A4232"}}, .country = 826}),
            "Take the exit on the left, junction 33A, towards A4 2 3 2");
        QCOMPARE(
            spoken({.exit = "7", .country = 0}, {.action = ExitRight, .destination = "Lyon;Mâcon"}, 1609),
            "In one mile, take exit 7 on the right towards Lyon");
        QCOMPARE(
            spoken({.exit = "7"}, {.action = ExitRight, .streetNameSystematic = "A 48"}),
            "Take exit 7 on the right towards A48");
        /* nobody wants to listen to several ones, and the lower half of the sign is better than nothing */
        QCOMPARE(
            spoken({.exit = "32/33", .places = {"Cardiff"}}, {.action = ExitLeft, .destination = "Cardiff"}),
            "Take the exit on the left towards Cardiff");
        QCOMPARE(spoken({.exit = "East"}), "Take the exit on the left");
        QCOMPARE(spoken({.exit = "32"}, {.action = KeepLeft}), "Keep left");
        /* the sign is beside the text on the screen */
        const RouteManeuver exit{.action = ExitLeft, .destination = "Cardiff", .sign = {.exit = "32"}};
        QCOMPARE(prompts.shown(exit, 0, true), "Take the exit on the left towards Cardiff");
        /* it is said in the language of the user or not at all */
        QVERIFY(load("es"));
        QVERIFY(!PromptBuilder().spoken(exit, 0, false).text().contains("32"));
    }

    /** The number of a road is often in one text with the places, and a sign can be longer than there is time for */
    void textsOnSigns_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QString>("sign");
        QTest::addColumn<QString>("spoken");
        const auto add = [](const char *language, const char *sign, const char *spoken) {
            QTest::addRow("%s: %s", language, sign) << language << QString::fromUtf8(sign) << QString::fromUtf8(spoken);
        };
        add("en", "A4067 Pontardawe", "A4 oh 6 7 Pontardawe");
        add("en", "A46 Coventry East, M69 (M1) Leicester", "A46 Coventry East");
        add("en", "A4018 Bristol (W), Cribbs Causeway", "A4 oh 1 8 Bristol West");
        add("en", "Leeds (S & E)", "Leeds South and East");
        add("en", "(M4)", "M4");
        add("en", "THE SOUTH (A1)", "THE SOUTH A1");
        add("en", "Leeds (South)", "Leeds South");
        add("en", "A48(M) Cardiff", "A48 M Cardiff");
        add("en", "St Davids", "Saint Davids");
        add("en", "Cardiff;Newport", "Cardiff");
        add("en", ", Newport", "Newport");
        add("en", "Terminal 1000", "Terminal 1000");
        add("de", "A 9 München (Süd)", "A9 München Süd");
        add("fr", "A 6 Lyon", "A6 Lyon");
        add("hu", "M7 Siófok", "M7-es Siófok");
        add("hu", "M7-es Siófok", "M7-es Siófok");
    }
    void textsOnSigns() {
        QFETCH(QString, language);
        QFETCH(QString, sign);
        QFETCH(QString, spoken);
        QVERIFY(load(language));
        const PromptBuilder prompts;
        /* beside the number of an exit, and without one */
        for (const RouteManeuver &maneuver :
             {RouteManeuver{.action = ExitLeft, .sign = {.exit = "45", .places = {sign}, .country = 826}},
              RouteManeuver{.action = ExitLeft, .destination = sign, .sign = {.exit = "45"}},
              RouteManeuver{.action = ExitLeft, .destination = sign},
              RouteManeuver{.action = Right, .destination = sign}}) {
            const Prompt prompt = prompts.spoken(maneuver, 0, false);
            QVERIFY2(
                std::ranges::any_of(
                    prompt.pieces, [&](const PromptPiece &piece) { return !piece.fixed && piece.text == spoken; }),
                qPrintable(prompt.text()));
        }
        QVERIFY(prompts.shown({.action = Right, .destination = sign}, 0, false).contains(sign.section(';', 0, 0)));
    }

    /** They are in the maps, but not on the signs */
    void europeanNumbers() {
        const PromptBuilder prompts;
        const auto spoken = [&](int country) {
            return prompts
                .spoken(
                    {.action = ExitLeft, .streetNameSystematic = "E 22", .sign = {.exit = "10", .country = country}}, 0,
                    false)
                .text();
        };
        QCOMPARE(spoken(826), "Take the exit on the left, junction 10");
        QCOMPARE(spoken(56), "Take exit 10 on the left towards E22");
    }

    void namesOfLanes() {
        const PromptBuilder prompts;
        const Prompt right = prompts.spoken({.action = Right, .streetName = "Station Road"}, 400, false);
        QCOMPARE(
            prompts.withLanes(right, theLanes(4, 2, 4)).text(),
            "In 400 meters, turn right onto Station Road. Use the two right lanes");
        QCOMPARE(
            prompts.spokenLanes(theLanes(4, 1, 3), 800, false).text(), "In 800 meters, keep in the two middle lanes");
        /* all of them, or none that has a simple name */
        for (const Lanes &lanes :
             {Lanes(), theLanes(3, 0, 3), theLanes(3, 0, 0), theLanes(4, 1, 2), theLanes(5, 0, 4)}) {
            QCOMPARE(prompts.spokenLanes(lanes, 800, false), Prompt());
            QCOMPARE(prompts.withLanes(right, lanes), Prompt());
        }
        Lanes separated = theLanes(4, 0, 2);
        separated[3].advice = LaneAdvice::Recommended;
        QCOMPARE(prompts.spokenLanes(separated, 800, false), Prompt());
        QCOMPARE(prompts.withLanes({}, theLanes(3, 0, 1)), Prompt());

        for (const QString &language : allLanguages()) {
            QVERIFY(load(language));
            const PromptBuilder other;
            const bool isOld = other.source() == PromptBuilder::Source::OldSentences;
            QSet<QString> texts;
            for (const auto &[count, first, end] : laneNames) {
                const QString text = other.spokenLanes(theLanes(count, first, end), 800, false).text();
                QVERIFY2(text.isEmpty() == isOld, qPrintable(language));
                QVERIFY2(!text.contains('%'), qPrintable(text));
                texts << text;
            }
            QCOMPARE(texts.size(), isOld ? 1 : std::ssize(laneNames));
        }
    }

    void alerts() {
        const DriverAlert crossing{.kind = AlertKind::LevelCrossing, .distance = 312};
        const DriverAlert camera{.kind = AlertKind::SpeedCamera, .distance = 312};
        const DriverAlert left{.kind = AlertKind::SharpBend, .distance = 120, .isLeft = true};
        const DriverAlert right{.kind = AlertKind::SharpBend, .distance = 120};
        const std::pair<const char *, QStringList> expected[] = {
            {"C",
             {"Level crossing in 300 meters", "Speed camera in 300 meters", "Sharp bend to the left ahead",
              "Sharp bend to the right ahead"}},
            {"de",
             {"Bahnübergang in 300 Metern", "Blitzer in 300 Metern", "Scharfe Linkskurve voraus",
              "Scharfe Rechtskurve voraus"}},
            {"fr",
             {"Passage à niveau dans 300 mètres", "Radar dans 300 mètres", "Virage serré à gauche",
              "Virage serré à droite"}},
            {"hu",
             {"300 méter múlva vasúti átjáró", "300 méter múlva sebességmérő kamera", "Éles balkanyar következik",
              "Éles jobbkanyar következik"}},
        };
        for (const auto &[language, texts] : expected) {
            QVERIFY(load(language) || QByteArray(language) == "C");
            const PromptBuilder prompts;
            QStringList spoken;
            for (const DriverAlert &alert : {crossing, camera, left, right})
                spoken << prompts.spokenAlert(alert, false).text();
            QCOMPARE(spoken, texts);
            /* they would be too many */
            QCOMPARE(prompts.spokenAlert({.kind = AlertKind::School, .distance = 100}, false), Prompt());
        }
        Translations::load("C");
        QCOMPARE(PromptBuilder().spokenAlert(crossing, true).text(), "Level crossing in 1000 feet");

        /* the languages with the old sentences have the sign, but never a sentence in English */
        for (const QString &language : allLanguages()) {
            QVERIFY(load(language));
            const PromptBuilder prompts;
            /* some have everything in English, because their translations have too few of the prompts */
            const bool isTold = prompts.source() != PromptBuilder::Source::OldSentences;
            for (const DriverAlert &alert : {crossing, camera, left, right}) {
                const QString text = prompts.spokenAlert(alert, false).text();
                QVERIFY2(text.isEmpty() != isTold, qPrintable(language + ": " + text));
                QVERIFY2(!text.contains('%'), qPrintable(text));
            }
        }
    }

    void durations() {
        const auto seconds = [](const QString &text) { return PromptBuilder::duration(text).count() / 1000.; };
        /* measured with a voice of Windows */
        for (const auto &[text, measured] :
             {std::pair("Turn left", 0.8), std::pair("Turn left onto Station Road", 2.4),
              std::pair("In 400 meters, turn right towards Watford", 3.2),
              std::pair("In 500 meters, merge left onto M1", 4.0),
              std::pair("In 300 feet, at the roundabout, take the second exit onto A41", 5.8),
              std::pair("In 200 meters, turn left onto Station Road. Then immediately turn right.", 5.7)}) {
            const QString both = QStringLiteral("%1: %2").arg(QLatin1String(text)).arg(seconds(QLatin1String(text)));
            QVERIFY2(std::abs(seconds(QLatin1String(text)) - measured) <= 0.25 * measured + 0.3, qPrintable(both));
        }
        /* fewer letters, but as many syllables */
        QCOMPARE_GT(seconds(QStringLiteral("左转进入南京路")), 1.5);
    }

    void everythingIsTold_data() { allLanguagesArePlausible_data(); }

    /** The driver hears the difference between distances, sides, exits and places in each language */
    void everythingIsTold() {
        QFETCH(QString, language);
        static const QRegularExpression numbers("\\d+( ?[.,點] ?\\d)?");
        QVERIFY(load(language));
        const PromptBuilder prompts;
        const RouteManeuver left{.action = Left, .streetName = "Xaver"};
        for (const bool imperial : {false, true}) {
            QSet<QString> texts;
            const QList<int> distances{30, 100, 200, 400, 800, 1609, 2414, 3219, 5000, 8000, 12000, 20000, 80467};
            for (const int distance : distances) {
                const QString text = prompts.spoken(left, distance, imperial).text();
                texts << text;
                QString value = numbers.match(text).captured();
                if (value.isEmpty()) continue; /* like "one mile" */
                const double number = value.remove(' ').replace(',', '.').replace(QStringLiteral("點"), ".").toDouble();
                bool isRight = false;
                for (const double unit : {1., 1000., 1 / SpokenDistance::feetPerMeter, SpokenDistance::metersPerMile})
                    isRight |= std::abs(number * unit - distance) <= 0.21 * distance;
                QVERIFY2(isRight, qPrintable(text));
            }
            QCOMPARE(texts.size(), distances.size());

            const QString waypoint = prompts.spoken({.action = Waypoint}, 0, imperial).text(),
                          arrival = prompts.spoken({.action = Arrive}, 0, imperial).text(),
                          passed = prompts.spoken({.action = Waypoint, .distanceToPlace = 2000}, 0, imperial).text(),
                          away = prompts.spoken({.action = Arrive, .distanceToPlace = 2000}, 0, imperial).text(),
                          farther = prompts.spoken({.action = Arrive, .distanceToPlace = 9000}, 0, imperial).text(),
                          beginning = prompts.spokenBeginning(2000, imperial).text();
            QCOMPARE((QSet<QString>{waypoint, arrival, passed, away, farther, beginning, {}}).size(), 7);
            QVERIFY2(!beginning[0].isLower(), qPrintable(beginning));
        }

        QSet<QString> exits;
        for (int exit = 1; exit <= 11; exit++)
            exits << prompts.spoken({.action = RoundaboutExit, .exitNumber = exit}, 0, false).text();
        QCOMPARE(exits.size(), 11);

        const bool isOld = prompts.source() == PromptBuilder::Source::OldSentences;
        const QString leftWord = Translations::find("left"), rightWord = Translations::find("right");
        for (const auto &[toLeft, toRight] :
             {std::pair(SlightLeft, SlightRight), std::pair(Left, Right), std::pair(SharpLeft, SharpRight),
              std::pair(KeepLeft, KeepRight), std::pair(ExitLeft, ExitRight), std::pair(MergeLeft, MergeRight)}) {
            const QString a = prompts.spoken({.action = toLeft}, 0, false).text(),
                          b = prompts.spoken({.action = toRight}, 0, false).text();
            QVERIFY2(a != b, qPrintable(a));
            /* "maldekstren" is Esperanto for "left" */
            if (!isOld || leftWord.contains(rightWord)) continue;
            QVERIFY2(!a.contains(rightWord, Qt::CaseInsensitive), qPrintable(a));
            QVERIFY2(!b.contains(leftWord, Qt::CaseInsensitive), qPrintable(b));
        }
    }

    /** Some of the old sentences */
    void oldSentences() {
        const RouteManeuver left{.action = Left, .streetName = "Calle Mayor"};
        QVERIFY(load("es"));
        const PromptBuilder spanish;
        QCOMPARE(spanish.spoken(left, 500, false).text(), "Gire a la izquierda en 500 metros en Calle Mayor");
        QCOMPARE(spanish.spoken(left, 0, false).text(), "Gire a la izquierda ahora en Calle Mayor");
        QCOMPARE(spanish.shownAction(left, false), "Gire a la izquierda");
        QCOMPARE(spanish.spoken(left, 23900, false).text(), "Gire a la izquierda en 25 kilómetros en Calle Mayor");
        /* the screen has the exact distance */
        QCOMPARE(spanish.shown(left, 1609, false), "Gire a la izquierda en Calle Mayor (1,6 km)");
        QCOMPARE(spanish.shown(left, 1609, true), "Gire a la izquierda en Calle Mayor (1,0 mi)");
        QCOMPARE(spanish.spoken({.action = Arrive}, 0, false).text(), "Ha llegado a su destino ahora");
        QCOMPARE(spanish.spoken({.action = Waypoint}, 500, false).text(), "Punto de paso: en 500 metros");
        QCOMPARE(spanish.spoken({.action = Waypoint}, 0, false).text(), "Punto de paso");
        QCOMPARE(spanish.shown({.action = Waypoint}, 1609, false), "Punto de paso (1,6 km)");
        /* it doesn't say that the driver has arrived */
        const RouteManeuver away{.action = Arrive, .distanceToPlace = 300};
        QCOMPARE(spanish.spoken(away, 0, false).text(), "Destino: 300 metros");
        QCOMPARE(spanish.shownAction(away, false), "Destino: 300 m");
        QCOMPARE(spanish.spokenBeginning(300, false).text(), "Ruta: en 300 metros");
        QVERIFY(load("ru"));
        const PromptBuilder russian;
        QCOMPARE(
            russian.spoken({.action = SlightRight}, 1000, false).text(), "Через 1 километр сверните немного направо");
        QCOMPARE(
            russian.spoken({.action = SlightRight}, 3000, false).text(), "Через 3 километра сверните немного направо");
        /* there are no texts for miles, a distance in meters is better than none */
        QVERIFY(load("da"));
        const PromptBuilder danish;
        const RouteManeuver gade{.action = Left, .streetName = "Nygade"};
        QCOMPARE(danish.spoken(gade, 5000, true).text(), "Drej venstre om 5 kilometer ind i Nygade");
        QCOMPARE(danish.shown(gade, 5000, true), "Drej venstre ind i Nygade (3,1 mi)");
        QCOMPARE(danish.spoken({.action = UTurnLeft}, 500, false).text(), "Vend om om 500 meter");

        /* mistakes that the translations had */
        const auto now = [&](const char *language, ManeuverAction action) {
            load(language);
            return PromptBuilder().spoken({.action = action, .streetNameSystematic = "A1"}, 0, false).text();
        };
        QCOMPARE(now("pt_BR", Left), "Vire à esquerda agora na A1");
        QCOMPARE(now("pt_BR", MergeLeft), "Entre à esquerda agora na A1");
        QCOMPARE(now("nb", Left), "Sving til venstre nå inn på A1");
        QCOMPARE(now("nds", Left), "Jetzt links in die A1 abbiegen");
        QCOMPARE(now("lt", MergeLeft), "Pasukite lengvai kairėn dabar į A1");
        QCOMPARE(now("lv", Left), "Pagriezties pa kreisi tagad uz A1");
        /* the capital letter of i has a dot there */
        QVERIFY(load("tr"));
        QVERIFY(PromptBuilder().spoken({.action = RoundaboutExit, .exitNumber = 1}, 0, false).text().startsWith("İ"));
    }

    void roadsForTheVoice_data() {
        QTest::addColumn<QString>("language");
        QTest::addColumn<RouteManeuver>("maneuver");
        QTest::addColumn<QString>("road");
        const auto row = [](const char *language, const RouteManeuver &maneuver, const QString &road) {
            const QString title = QStringLiteral("%1 %2 %3")
                                      .arg(QLatin1String(language), maneuver.streetName, maneuver.streetNameSystematic);
            QTest::newRow(qPrintable(title)) << QString(language) << maneuver << road;
        };
        const auto name = [](const QString &text) { return RouteManeuver{.action = Left, .streetName = text}; };
        const auto number = [](const QString &text) {
            return RouteManeuver{.action = Left, .streetNameSystematic = text};
        };
        row("en", number("A 9"), "A9");
        row("en", number("A9;E 45"), "A9");
        row("en", number("A1(M)"), "A1 M");
        row("en", number("81"), "road 81");
        row("en", number("SS 16 bis"), "SS16 bis");
        /* the way people say it: "A four two three two" */
        row("en", number("M4"), "M4");
        row("en", number("A48"), "A48");
        row("en", number("A48(M)"), "A48 M");
        row("en", number("A470"), "A4 70");
        row("en", number("A303"), "A3 oh 3");
        row("en", number("A465"), "A4 6 5");
        row("en", number("A500"), "A500");
        row("en", number("A4232"), "A4 2 3 2");
        row("en", number("B5009"), "B5 oh oh 9");
        row("en", number("A5000"), "A5000");
        row("en", number("A627(M)"), "A6 2 7 M");
        row("en", number("I-405"), "I4 oh 5");
        row("en", number("SS 125var"), "SS125var");
        row("en", name("Cathedral Gdns"), "Cathedral Gardens");
        row("en", name("Gt Western Tce"), "Great Western Terrace");
        row("en", name("Abbey Cl"), "Abbey Close");
        row("en", name("Cl Taf"), "Cl Taf"); /* it isn't an English name */
        row("de", number("A 7"), "A7");
        row("de", number("B 96"), "B96");
        row("de", number("A 100"), "A100");
        /* a voice makes a long number of it otherwise */
        row("de", number("L 1234"), "L1 2 3 4");
        row("de", number("A4232"), "A4 2 3 2");
        row("de", number("L 3004a"), "L3004a");
        /* these are said as numbers there, also the long ones: "mille quatre-vingt-trois" */
        row("fr", number("A 7"), "A7");
        row("fr", number("D 906"), "D906");
        row("fr", number("D 1083"), "D1083");
        row("en", name("St John's Rd"), "Saint John's Road");
        row("en", name("Baker St."), "Baker Street");
        row("en", name("Dr. Martin Luther King Jr Dr"), "Doctor Martin Luther King Jr Drive");
        row("en", name("Station Road;High Street"), "Station Road");
        row("en", name("Strand"), "Strand");
        row("en", name("High St North"), "High Street North");
        row("en", name("Church St. (South)"), "Church Street (South)");
        row("en", name("E St NW"), "E Street NW");
        row("en", name("Ashley Dr S"), "Ashley Drive S");
        row("en", name("King St - Queen St"), "King Street - Queen Street");
        row("en", name("King St & St. John's Rd"), "King Street & Saint John's Road");
        row("en", name("Avenue St Nicholas"), "Avenue Saint Nicholas");
        row("en", name("Old St Albans Rd"), "Old Saint Albans Road");
        row("en", name("North St Andrew St"), "North Saint Andrew Street");
        row("en", name("Ave Maria Ln"), "Ave Maria Lane");
        /* it isn't clear, the voice may know it */
        row("en", name("High St Kensington"), "High St Kensington");
        row("de", name("Bahnhofstr."), "Bahnhofstraße");
        row("de", name("Berliner Str."), "Berliner Straße");
        row("de", name("St.-Martin-Straße"), "Sankt-Martin-Straße");
        row("de", name("Dr.-Külz-Ring"), "Doktor-Külz-Ring");
        row("fr", name("Bd St-Michel"), "Boulevard Saint-Michel");
        row("fr", name("Av. du Gal. Leclerc"), "Avenue du Gal. Leclerc");
        row("hu", name("Petőfi Sándor u."), "Petőfi Sándor utca");
        row("hu", name("Szent István krt."), "Szent István körút");
        row("hu", number("81"), "81 számú út");
        /* "M hetes" */
        for (const char *text :
             {"M0-s", "M1-es", "M2-es", "M3-as", "M4-es", "M5-ös", "M6-os", "M7-es", "M8-as", "M9-es", "M15-ös",
              "M30-as", "M44-es", "M60-as", "M70-es", "M100-as"}) {
            const QString road = QString::fromUtf8(text);
            row("hu", number(road.section('-', 0, 0)), road);
        }
        row("hu", number("E 75"), "E75");
        row("hu", name("Nyugati sgt."), "Nyugati sugárút");
        /* the sign shows the number on a motorway, and the name in a town */
        for (const ManeuverAction action : {Left, KeepLeft, ExitLeft, MergeLeft}) {
            RouteManeuver maneuver{
                .action = action,
                .streetName = "Bath Road",
                .streetNameSystematic = "A 4",
                .nextRoadType = type_street_n_lanes};
            QTest::addRow("name of a street %d", int(action)) << "en" << maneuver << "Bath Road";
            maneuver.nextRoadType = type_highway_land;
            QTest::addRow("number of a motorway %d", int(action)) << "en" << maneuver << "A4";
        }
        QTest::newRow("only one place") << "en" << RouteManeuver{.action = ExitRight, .destination = "Watford; London"}
                                        << "Watford";
    }

    void roadsForTheVoice() {
        QFETCH(QString, language);
        QFETCH(RouteManeuver, maneuver);
        QFETCH(QString, road);
        QVERIFY(load(language));
        const std::vector<PromptPiece> pieces = PromptBuilder().spoken(maneuver, 500, false).pieces;
        const auto name = std::ranges::find(pieces, false, &PromptPiece::fixed);
        QVERIFY(name != pieces.end());
        QCOMPARE(name->text, road);
    }

    /** Everything but the names of the roads can be kept as audio */
    void fixedPieces() {
        for (const Language &language : languages) {
            QVERIFY(load(language.code));
            const PromptBuilder prompts;
            const RouteManeuver maneuver{.action = RoundaboutExit, .destination = "Xaver", .exitNumber = 2};
            const Prompt prompt = prompts.spoken(maneuver, 500, false);
            QCOMPARE(prompt.text().count("Xaver"), 1);
            QSet<QString> fixed;
            for (int distance = 0; distance < 100000; distance += distance < 1000 ? 1 : 10) {
                for (const PromptPiece &piece : prompts.spoken(maneuver, distance, false).pieces) {
                    if (piece.fixed)
                        fixed << piece.text;
                    else
                        QCOMPARE(piece.text, "Xaver");
                }
            }
            /* one or two for each of the distances that are spoken */
            QCOMPARE_LE(fixed.size(), 60);
        }
    }

    /** The distances are easy to understand, and still right */
    void spokenDistances() {
        for (const bool imperial : {false, true}) {
            QList<SpokenDistance> different;
            double last = 0;
            for (int meters = 10; meters < 200000; meters++) {
                const SpokenDistance distance = SpokenDistance::from(meters, imperial);
                double unit = 1;
                if (distance.unit == SpokenDistance::Unit::Kilometers) unit = 1000;
                if (distance.unit == SpokenDistance::Unit::Feet) unit = 1 / SpokenDistance::feetPerMeter;
                if (distance.unit == SpokenDistance::Unit::Miles) unit = SpokenDistance::metersPerMile;
                const double told = distance.twelfths / 12. * unit;
                QVERIFY2(std::abs(told - meters) <= std::max(5., 0.2 * meters), qPrintable(QString::number(meters)));
                QCOMPARE_GE(told, last); /* it never gets longer on the way */
                last = told;
                if (different.isEmpty() || different.last() != distance) different << distance;
            }
            QCOMPARE_LE(different.size(), 75);
        }
        /* where maneuvers on big roads are announced, see navit.json */
        const RouteManeuver left{.action = Left};
        const PromptBuilder prompts;
        QCOMPARE(prompts.spoken(left, 2000, true).text(), "In one and a quarter miles, turn left");
        QCOMPARE(prompts.spoken(left, 1000, true).text(), "In two thirds of a mile, turn left");
        QCOMPARE(prompts.spoken(left, 567, true).text(), "In a third of a mile, turn left");
    }

    void shownDistances() {
        QCOMPARE(PromptBuilder::shownDistance(3, false), "3 m");
        QCOMPARE(PromptBuilder::shownDistance(1540, false), "1.5 km");
        QCOMPARE(PromptBuilder::shownDistance(30, true), "100 ft");
        QCOMPARE(PromptBuilder::shownDistance(2414, true), "1.5 mi");
        QCOMPARE(PromptBuilder::shownDistance(20000, true), "12 mi");
        QVERIFY(load("de"));
        QCOMPARE(PromptBuilder::shownDistance(1540, false), "1,5 km");
        QCOMPARE(PromptBuilder::shownDistance(500, false), "500 m");
    }
};

QTEST_GUILESS_MAIN(TestPrompts)
#include "testPrompts.moc"
