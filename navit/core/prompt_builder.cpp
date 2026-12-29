#include "core/prompt_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include <QLocale>
#include <QRegularExpression>

#include "core/driver_alerts.h"
#include "core/prompt_parts.h"
#include "core/shown_text.h"
#include "core/translations.h"

namespace {

/** Marks a text that is translated later, for xgettext */
constexpr const char *_n(const char *text) { return text; }

struct Plural {
    const char *one, *many;
};
/** The same for a text with a number */
constexpr Plural _n(const char *one, const char *many) { return {one, many}; }

/** The sentences for something the driver has to do, `nullptr` if the road isn't told */
struct Situation {
    ManeuverAction action;
    bool isAway; /**< From the place where the driver wants to go */
    const char *now, *nowOnto, *nowTowards;
    const char *ahead, *aheadOnto, *aheadTowards; /**< The first argument is the distance, like "500 meters|in" */
    /** A sentence behind the one for another maneuver. It is short, so it doesn't tell the road. */
    const char *then = nullptr;
};

constexpr Situation kSituations[] = {
    /* TRANSLATORS: These are complete sentences, put the words into the order that sounds natural. They should be
     * short, because they are also spoken. "In %1" gets a distance like "500 meters|in". The last argument after "onto"
     * is the name or the number of a road, and after "towards" it is a place. They can't be changed, so choose a
     * sentence that doesn't need another form of them. A language only uses these sentences if all of them are
     * translated, but the ones that begin with "Then" may be missing.
     *
     * "Then immediately turn right" follows as a second sentence when there are only a few seconds between two turns:
     * "Turn left onto High Street. Then immediately turn right." */
    {ManeuverAction::Straight, false, _n("Continue straight"), _n("Continue straight onto %1"),
     _n("Continue straight towards %1"), _n("In %1, continue straight"), _n("In %1, continue straight onto %2"),
     _n("In %1, continue straight towards %2")},
    {ManeuverAction::SlightLeft, false, _n("Turn slightly left"), _n("Turn slightly left onto %1"),
     _n("Turn slightly left towards %1"), _n("In %1, turn slightly left"), _n("In %1, turn slightly left onto %2"),
     _n("In %1, turn slightly left towards %2"), _n("Then immediately turn slightly left")},
    {ManeuverAction::Left, false, _n("Turn left"), _n("Turn left onto %1"), _n("Turn left towards %1"),
     _n("In %1, turn left"), _n("In %1, turn left onto %2"), _n("In %1, turn left towards %2"),
     _n("Then immediately turn left")},
    {ManeuverAction::SharpLeft, false, _n("Turn sharply left"), _n("Turn sharply left onto %1"),
     _n("Turn sharply left towards %1"), _n("In %1, turn sharply left"), _n("In %1, turn sharply left onto %2"),
     _n("In %1, turn sharply left towards %2"), _n("Then immediately turn sharply left")},
    {ManeuverAction::SlightRight, false, _n("Turn slightly right"), _n("Turn slightly right onto %1"),
     _n("Turn slightly right towards %1"), _n("In %1, turn slightly right"), _n("In %1, turn slightly right onto %2"),
     _n("In %1, turn slightly right towards %2"), _n("Then immediately turn slightly right")},
    {ManeuverAction::Right, false, _n("Turn right"), _n("Turn right onto %1"), _n("Turn right towards %1"),
     _n("In %1, turn right"), _n("In %1, turn right onto %2"), _n("In %1, turn right towards %2"),
     _n("Then immediately turn right")},
    {ManeuverAction::SharpRight, false, _n("Turn sharply right"), _n("Turn sharply right onto %1"),
     _n("Turn sharply right towards %1"), _n("In %1, turn sharply right"), _n("In %1, turn sharply right onto %2"),
     _n("In %1, turn sharply right towards %2"), _n("Then immediately turn sharply right")},
    {ManeuverAction::KeepLeft, false, _n("Keep left"), _n("Keep left onto %1"), _n("Keep left towards %1"),
     _n("In %1, keep left"), _n("In %1, keep left onto %2"), _n("In %1, keep left towards %2"),
     _n("Then immediately keep left")},
    {ManeuverAction::KeepRight, false, _n("Keep right"), _n("Keep right onto %1"), _n("Keep right towards %1"),
     _n("In %1, keep right"), _n("In %1, keep right onto %2"), _n("In %1, keep right towards %2"),
     _n("Then immediately keep right")},
    {ManeuverAction::ExitLeft, false, _n("Take the exit on the left"), _n("Take the exit on the left onto %1"),
     _n("Take the exit on the left towards %1"), _n("In %1, take the exit on the left"),
     _n("In %1, take the exit on the left onto %2"), _n("In %1, take the exit on the left towards %2"),
     _n("Then immediately take the exit on the left")},
    {ManeuverAction::ExitRight, false, _n("Take the exit on the right"), _n("Take the exit on the right onto %1"),
     _n("Take the exit on the right towards %1"), _n("In %1, take the exit on the right"),
     _n("In %1, take the exit on the right onto %2"), _n("In %1, take the exit on the right towards %2"),
     _n("Then immediately take the exit on the right")},
    {ManeuverAction::MergeLeft, false, _n("Merge left"), _n("Merge left onto %1"), _n("Merge left towards %1"),
     _n("In %1, merge left"), _n("In %1, merge left onto %2"), _n("In %1, merge left towards %2"),
     _n("Then immediately merge left")},
    {ManeuverAction::MergeRight, false, _n("Merge right"), _n("Merge right onto %1"), _n("Merge right towards %1"),
     _n("In %1, merge right"), _n("In %1, merge right onto %2"), _n("In %1, merge right towards %2"),
     _n("Then immediately merge right")},
    {ManeuverAction::UTurnLeft, false, _n("Make a U-turn"), nullptr, nullptr, _n("In %1, make a U-turn"), nullptr,
     nullptr, _n("Then immediately make a U-turn")},
    /* the exit is "the second exit" */
    {ManeuverAction::RoundaboutExit, false, _n("At the roundabout, take %1"), _n("At the roundabout, take %1 onto %2"),
     _n("At the roundabout, take %1 towards %2"), _n("In %1, at the roundabout, take %2"),
     _n("In %1, at the roundabout, take %2 onto %3"), _n("In %1, at the roundabout, take %2 towards %3"),
     _n("Then, at the roundabout, take %1")},
    {ManeuverAction::Waypoint, false, _n("You have reached your waypoint"), nullptr, nullptr,
     _n("In %1, you will reach your waypoint"), nullptr, nullptr, _n("Then you will reach your waypoint")},
    {ManeuverAction::Arrive, false, _n("You have reached your destination"), nullptr, nullptr,
     _n("In %1, you will reach your destination"), nullptr, nullptr, _n("Then you will reach your destination")},
    /* the street next to the place is some way from it, the last distance is the one between them */
    {ManeuverAction::Waypoint, true, _n("The route passes %1 from your waypoint"), nullptr, nullptr,
     _n("In %1, the route passes %2 from your waypoint"), nullptr, nullptr},
    {ManeuverAction::Arrive, true, _n("The route ends %1 from your destination"), nullptr, nullptr,
     _n("In %1, the route ends %2 from your destination"), nullptr, nullptr},
};

/** The sentences for an exit that has a number */
struct NumberedExit {
    ManeuverAction action;
    bool isJunction; /**< The number is the one of a junction */
    const char *now, *nowTowards, *ahead, *aheadTowards;
};

constexpr NumberedExit kNumberedExits[] = {
    /* TRANSLATORS: In the United Kingdom and Ireland the junctions of motorways have numbers, elsewhere the exits. Use
     * the same words for both if your language has no difference. "towards" is followed by a place or the number of a
     * road. The voice only uses these sentences if they are translated. */
    {ManeuverAction::ExitLeft, true, _n("Take the exit on the left, junction %1"),
     _n("Take the exit on the left, junction %1, towards %2"), _n("In %1, take the exit on the left, junction %2"),
     _n("In %1, take the exit on the left, junction %2, towards %3")},
    {ManeuverAction::ExitRight, true, _n("Take the exit on the right, junction %1"),
     _n("Take the exit on the right, junction %1, towards %2"), _n("In %1, take the exit on the right, junction %2"),
     _n("In %1, take the exit on the right, junction %2, towards %3")},
    {ManeuverAction::ExitLeft, false, _n("Take exit %1 on the left"), _n("Take exit %1 on the left towards %2"),
     _n("In %1, take exit %2 on the left"), _n("In %1, take exit %2 on the left towards %3")},
    {ManeuverAction::ExitRight, false, _n("Take exit %1 on the right"), _n("Take exit %1 on the right towards %2"),
     _n("In %1, take exit %2 on the right"), _n("In %1, take exit %2 on the right towards %3")},
};

/* TRANSLATORS: Which lanes the driver needs. The first one is the second sentence after an instruction: "In 400 meters,
 * turn right. Use the two right lanes". The other one is for a junction where the driver only goes on, but one of the
 * lanes leads away. The last argument is one of the texts below, they need the same form in both sentences. The voice
 * only uses them if all are translated. */
constexpr const char *kUseLanes = _n("Use %1");
constexpr const char *kKeepInLanes = _n("In %1, keep in %2");

constexpr const char *kLeftLanes[] = {
    /* TRANSLATORS: used in "Use %1" and "In 500 meters, keep in %2", in the form that is needed there */
    _n("the left lane"),
    _n("the two left lanes"),
    _n("the three left lanes"),
};
constexpr const char *kRightLanes[] = {
    _n("the right lane"),
    _n("the two right lanes"),
    _n("the three right lanes"),
};
constexpr const char *kMiddleLanes[] = {
    _n("the middle lane"),
    _n("the two middle lanes"),
};

/* TRANSLATORS: Something that the driver should know in time, as short as possible. "in %1" gets the same distances as
 * "In %1, turn left", like "300 meters|in". The voice only uses these sentences if all of them are translated. */
constexpr const char *kLevelCrossing = _n("Level crossing in %1");
constexpr const char *kSpeedCamera = _n("Speed camera in %1");
constexpr const char *kSharpBendLeft = _n("Sharp bend to the left ahead");
constexpr const char *kSharpBendRight = _n("Sharp bend to the right ahead");

/* TRANSLATORS: the distance is some way from here to there, but not to a maneuver */
constexpr const char *kBeginning = _n("The route begins %1 from here");

constexpr const char *kExits[] = {
    /* TRANSLATORS: used in "At the roundabout, take %1", in the form that is needed there */
    _n("the first exit"), _n("the second exit"),  _n("the third exit"),  _n("the fourth exit"), _n("the fifth exit"),
    _n("the sixth exit"), _n("the seventh exit"), _n("the eighth exit"), _n("the ninth exit"),  _n("the tenth exit"),
};
/* TRANSLATORS: the same if there are even more exits */
constexpr const char *kExitNumber = _n("exit number %1");

/* TRANSLATORS: the number of a road that has no letter, it is used after "onto" */
constexpr const char *kRoadNumber = _n("road %1");

struct Distances {
    Plural meters, feet;
    const char *kilometer, *oneAndAHalfKilometers, *twoAndAHalfKilometers;
    Plural kilometers;
    const char *quarterMile, *thirdMile, *halfMile, *twoThirdsMile, *threeQuartersMile;
    const char *mile, *oneAndAQuarterMiles, *oneAndAHalfMiles, *twoAndAHalfMiles;
    Plural miles;
};

constexpr Distances kAfterIn = {
    /* TRANSLATORS: For the voice, in the form that is needed in "In %1, turn left". Leave out what is after the "|". */
    .meters = _n("%1 meter|in", "%1 meters|in"),
    .feet = _n("%1 foot|in", "%1 feet|in"),
    .kilometer = _n("one kilometer|in"),
    .oneAndAHalfKilometers = _n("one and a half kilometers|in"),
    .twoAndAHalfKilometers = _n("two and a half kilometers|in"),
    .kilometers = _n("%1 kilometer|in", "%1 kilometers|in"),
    .quarterMile = _n("a quarter of a mile|in"),
    .thirdMile = _n("a third of a mile|in"),
    .halfMile = _n("half a mile|in"),
    .twoThirdsMile = _n("two thirds of a mile|in"),
    .threeQuartersMile = _n("three quarters of a mile|in"),
    .mile = _n("one mile|in"),
    .oneAndAQuarterMiles = _n("one and a quarter miles|in"),
    .oneAndAHalfMiles = _n("one and a half miles|in"),
    .twoAndAHalfMiles = _n("two and a half miles|in"),
    .miles = _n("%1 mile|in", "%1 miles|in"),
};

constexpr Distances kFromPlace = {
    /* TRANSLATORS: For the voice, in the form that is needed in "The route ends %1 from your destination". Leave out
     * what is after the "|". */
    .meters = _n("%1 meter|from", "%1 meters|from"),
    .feet = _n("%1 foot|from", "%1 feet|from"),
    .kilometer = _n("one kilometer|from"),
    .oneAndAHalfKilometers = _n("one and a half kilometers|from"),
    .twoAndAHalfKilometers = _n("two and a half kilometers|from"),
    .kilometers = _n("%1 kilometer|from", "%1 kilometers|from"),
    .quarterMile = _n("a quarter of a mile|from"),
    .thirdMile = _n("a third of a mile|from"),
    .halfMile = _n("half a mile|from"),
    .twoThirdsMile = _n("two thirds of a mile|from"),
    .threeQuartersMile = _n("three quarters of a mile|from"),
    .mile = _n("one mile|from"),
    .oneAndAQuarterMiles = _n("one and a quarter miles|from"),
    .oneAndAHalfMiles = _n("one and a half miles|from"),
    .twoAndAHalfMiles = _n("two and a half miles|from"),
    .miles = _n("%1 mile|from", "%1 miles|from"),
};

/** Call a function with each text without and each with a plural form, until it returns `false` */
bool forAllTexts(const auto &text, const auto &plural) {
    for (const Situation &s : kSituations) {
        for (const char *sentence : {s.now, s.nowOnto, s.nowTowards, s.ahead, s.aheadOnto, s.aheadTowards})
            if (sentence && !text(sentence)) return false;
    }
    for (const Distances *d : {&kAfterIn, &kFromPlace}) {
        if (!std::ranges::all_of(
                std::initializer_list<const char *>{
                    d->kilometer, d->oneAndAHalfKilometers, d->twoAndAHalfKilometers, d->quarterMile, d->thirdMile,
                    d->halfMile, d->twoThirdsMile, d->threeQuartersMile, d->mile, d->oneAndAQuarterMiles,
                    d->oneAndAHalfMiles, d->twoAndAHalfMiles},
                text) ||
            !std::ranges::all_of(std::initializer_list<Plural>{d->meters, d->feet, d->kilometers, d->miles}, plural))
            return false;
    }
    return std::ranges::all_of(kExits, text) && text(kExitNumber) && text(kRoadNumber) && text(kBeginning);
}

const Situation *situationOf(const RouteManeuver &maneuver) {
    const ManeuverAction action =
        maneuver.action == ManeuverAction::UTurnRight ? ManeuverAction::UTurnLeft : maneuver.action;
    const bool isAway = PromptBuilder::isAway(maneuver);
    const Situation *ret =
        std::ranges::find_if(kSituations, [&](const Situation &s) { return s.action == action && s.isAway == isAway; });
    return ret == std::end(kSituations) ? nullptr : ret;
}

/** Replace "%1" and so on by the arguments. From @p names on they are names or numbers of roads, and no fixed texts. */
Prompt fill(
    const QString &sentence, const QStringList &arguments, qsizetype names = std::numeric_limits<qsizetype>::max()) {
    static const QRegularExpression placeholder(QStringLiteral("%([1-9])"));
    Prompt ret{{{}}};
    const auto add = [&](const QString &text, bool fixed) {
        if (ret.pieces.back().fixed == fixed)
            ret.pieces.back().text += text;
        else if (!text.isEmpty())
            ret.pieces.push_back({text, fixed});
    };
    qsizetype end = 0;
    for (const QRegularExpressionMatch &match : placeholder.globalMatch(sentence)) {
        const qsizetype index = match.capturedView(1).toInt() - 1;
        add(sentence.mid(end, match.capturedStart() - end), true);
        add(arguments.value(index), index < names);
        end = match.capturedEnd();
    }
    add(sentence.mid(end), true);
    return ret;
}

/** The capital letter depends on the language, in Turkish "i" has a dot then */
void capitalize(QString &text, const QString &language) {
    if (!text.isEmpty()) text.replace(0, 1, QLocale(language).toUpper(text.first(1)));
}

/** An abbreviation that a voice may not know, in the names of roads */
struct Abbreviation {
    enum Place {
        Anywhere,
        Suffix, /**< Behind the name, like "High St (South)" */
        Title,  /**< Before a name, like "Old St Albans Road" */
        Ending,
    };

    const char *language;
    const char *text; /**< Without the dot. An Ending is only a part of the word. */
    const char *full;
    Place place = Anywhere;
};

/* What the names of the streets of a country need, a voice for another language can't read them anyway */
constexpr Abbreviation kAbbreviations[] = {
    {"en", "St", "Street", Abbreviation::Suffix},
    {"en", "St", "Saint", Abbreviation::Title},
    {"en", "Rd", "Road"},
    {"en", "Ave", "Avenue", Abbreviation::Suffix},
    {"en", "Ln", "Lane"},
    {"en", "Dr", "Drive", Abbreviation::Suffix},
    {"en", "Dr", "Doctor", Abbreviation::Title},
    {"en", "Blvd", "Boulevard"},
    {"en", "Sq", "Square"},
    {"en", "Pl", "Place"},
    {"en", "Ct", "Court"},
    {"en", "Cres", "Crescent"},
    {"en", "Hwy", "Highway"},
    {"en", "Gdns", "Gardens"},
    {"en", "Tce", "Terrace"},
    {"en", "Pde", "Parade"},
    {"en", "Cl", "Close", Abbreviation::Suffix},
    {"en", "Gt", "Great", Abbreviation::Title},
    {"de", "Str", "Straße"},
    {"de", "str", "straße", Abbreviation::Ending},
    {"de", "St", "Sankt"},
    {"de", "Dr", "Doktor"},
    {"de", "Prof", "Professor"},
    {"de", "Pl", "Platz"},
    {"fr", "Av", "Avenue"},
    {"fr", "Bd", "Boulevard"},
    {"fr", "Bvd", "Boulevard"},
    {"fr", "Pl", "Place"},
    {"fr", "Fg", "Faubourg"},
    {"fr", "Rte", "Route"},
    {"fr", "Imp", "Impasse"},
    {"fr", "St", "Saint"},
    {"fr", "Ste", "Sainte"},
    {"fr", "Dr", "Docteur"},
    {"hu", "u", "utca", Abbreviation::Suffix},
    {"hu", "krt", "körút"},
    {"hu", "rkp", "rakpart"},
    {"hu", "sgt", "sugárút"},
    {"hu", "Szt", "Szent"},
    {"hu", "Dr", "Doktor"},
    {"hu", "dr", "doktor"},
};

/** Whether the name of a road ends before this text, there may still be a direction, a remark or a second name */
bool isBehindName(const QString &rest) {
    static const QRegularExpression regex(
        QStringLiteral("^(\\s+([NS][EW]?|[EW]|(North|South)(east|west)?|East|West)\\b\\.?)*"
                       "\\s*($|[(,/;&]|\\s([-–]|and)\\s)"));
    return regex.match(rest).hasMatch();
}

/** Whether the name of a person can begin after this text */
bool isBeforeName(const QString &begin) {
    static const QRegularExpression regex(
        QStringLiteral("(^|[(,/;&]|\\s[-–]|\\b(and|of|the|to|Old|New|Great|Little|Upper|Lower|North|South|East|West"
                       "|Avenue|Ave|Mount))\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    return regex.match(begin).hasMatch();
}

/** Write out the abbreviations in the name of a road, for the voice. The ones that aren't clear stay. */
QString withoutAbbreviations(const QString &name, const QString &language) {
    static const QRegularExpression word(QStringLiteral("([^\\s.-]+)\\.?"));
    QString ret;
    qsizetype end = 0;
    for (const QRegularExpressionMatch &match : word.globalMatch(name)) {
        const QString text = match.captured(1);
        const QString begin = name.first(match.capturedStart()), rest = name.sliced(match.capturedEnd());
        QString full = match.captured();
        for (const Abbreviation &a : kAbbreviations) {
            if (language != QLatin1String(a.language)) continue;
            const QLatin1String abbreviated(a.text);
            if (a.place == Abbreviation::Ending ? !text.endsWith(abbreviated) : text != abbreviated) continue;
            if (a.place == Abbreviation::Suffix && !isBehindName(rest)) continue;
            if (a.place == Abbreviation::Title && !isBeforeName(begin)) continue;
            full = text.chopped(abbreviated.size()) + QString::fromUtf8(a.full);
            break;
        }
        ret += QStringView(name).mid(end, match.capturedStart() - end);
        ret += full;
        end = match.capturedEnd();
    }
    ret += QStringView(name).mid(end);
    return ret;
}

/**
 * @brief The number of a road the way people say it in English
 *
 * Up to two digits are one number. With three it is "A four seventy", "A three oh three" and "A five hundred", longer
 * ones are read digit by digit: "A four one four two". The first digit stays in one word with the letter, a voice
 * reads "A 4" with the article otherwise.
 */
QString digitsInEnglish(const QString &number) {
    static const QRegularExpression regex(QStringLiteral("^(\\p{L}{1,3}\\d)(\\d{2,})(?= |$)"));
    const QRegularExpressionMatch match = regex.match(number);
    const QString digits = match.captured(2);
    if (!match.hasMatch() || digits.count(QLatin1Char('0')) == digits.size()) return number;
    QString ret = match.captured(1);
    if (digits.size() == 2 && !digits.startsWith(QLatin1Char('0')) && digits.endsWith(QLatin1Char('0'))) {
        ret += QLatin1Char(' ') + digits;
    }
    else {
        for (const QChar digit : digits) {
            ret += QLatin1Char(' ');
            ret += digit == QLatin1Char('0') ? QStringLiteral("oh") : QString(digit);
        }
    }
    return ret + QStringView(number).mid(match.capturedEnd()).toString();
}

/** @brief The number of a road for a German voice: "A7" and "B96" are numbers, but a voice makes
 * "eintausendzweihundert- vierunddreißig" of "L1234", which is hard to remember. Digit by digit it is short. */
QString digitsInGerman(const QString &number) {
    static const QRegularExpression regex(QStringLiteral("^\\p{L}{1,3}\\d{4,}(?= |$)"));
    const QRegularExpressionMatch match = regex.match(number);
    if (!match.hasMatch()) return number;
    static const QRegularExpression between(QStringLiteral("(?<=\\d)(?=\\d)"));
    return match.captured().replace(between, QStringLiteral(" ")) + number.sliced(match.capturedEnd());
}

/** The number of a motorway in Hungarian is an adjective: "M7-es" is read as "M hetes" */
QString motorwayInHungarian(const QString &number) {
    static const QRegularExpression regex(QStringLiteral("^M(\\d{1,3})$"));
    static constexpr const char *ones[] = {"", "es", "es", "as", "es", "ös", "os", "es", "as", "es"};
    static constexpr const char *tens[] = {"as", "es", "as", "as", "es", "es", "as", "es", "as", "es"};
    const QRegularExpressionMatch match = regex.match(number);
    if (!match.hasMatch()) return number;
    const int value = match.capturedView(1).toInt();
    const char *ending = value == 0 ? "s" : value % 10 ? ones[value % 10] : tens[value / 10 % 10];
    return number + QLatin1Char('-') + QString::fromUtf8(ending);
}

/** The maps have several numbers or places as "A 9;E 45", the driver has no time to listen to all of them */
QString firstOf(const QString &list) { return list.section(QLatin1Char(';'), 0, 0).trimmed(); }

/** Add another sentence */
void append(Prompt &prompt, const Prompt &second) {
    const QString end = QLatin1String(prompt.text().endsWith(QLatin1Char('.')) ? " " : ". ");
    if (!prompt.pieces.back().fixed) prompt.pieces.push_back({});
    prompt.pieces.back().text += end + second.pieces.front().text;
}

/** The number of an exit if there is only one, like "32" or "33A" */
QString exitNumber(const RouteManeuver &maneuver) {
    static const QRegularExpression regex(QStringLiteral("^\\d{1,3} ?[A-Za-z]?$"));
    const QString &ret = maneuver.sign.exit;
    return regex.match(ret).hasMatch() ? ret : QString();
}

/** @return How the recommended lanes are called, `nullptr` if they aren't side by side or have no simple name */
const char *nameOf(const Lanes &lanes) {
    const auto isRight = [](const Lane &lane) { return lane.advice == LaneAdvice::Recommended; };
    const auto first = std::ranges::find_if(lanes, isRight), end = std::find_if_not(first, lanes.end(), isRight);
    const std::ptrdiff_t left = first - lanes.begin(), right = lanes.end() - end, count = end - first;
    if (count == 0 || std::any_of(end, lanes.end(), isRight) || (left == 0 && right == 0)) return nullptr;
    if (left == 0) return count <= std::ssize(kLeftLanes) ? kLeftLanes[count - 1] : nullptr;
    if (right == 0) return count <= std::ssize(kRightLanes) ? kRightLanes[count - 1] : nullptr;
    return left == right && count <= std::ssize(kMiddleLanes) ? kMiddleLanes[count - 1] : nullptr;
}

QString shownRoad(const RouteManeuver &maneuver) {
    static const QRegularExpression separator(QStringLiteral("\\s*;\\s*"));
    const QString &name = maneuver.streetName, &number = maneuver.streetNameSystematic;
    QString ret = maneuver.destination;
    if (!name.isEmpty() && !number.isEmpty())
        ret = QStringLiteral("%1 (%2)").arg(name, number);
    else if (!name.isEmpty() || !number.isEmpty())
        ret = name + number;
    return ret.replace(separator, QStringLiteral(", "));
}

}  // namespace

QString Prompt::text() const {
    QString ret;
    for (const PromptPiece &piece : pieces) ret += piece.text;
    return ret;
}

bool PromptBuilder::isAway(const RouteManeuver &maneuver) {
    const bool isPlace = maneuver.action == ManeuverAction::Waypoint || maneuver.action == ManeuverAction::Arrive;
    return isPlace && maneuver.distanceToPlace > farFromStreet;
}

PromptBuilder::PromptBuilder() {
    const QString loaded = Translations::language();
    m_language = loaded.section(QLatin1Char('_'), 0, 0);
    const auto has = [](const char *text) { return !Translations::find(text).isEmpty(); };
    const auto hasPlural = [](const Plural &text) {
        return std::ranges::all_of(std::initializer_list<int>{2, 5, 10, 20, 100}, [&](int number) {
            return Translations::find(text.one, number).contains(QLatin1String("%1"));
        });
    };
    if (m_language.isEmpty() || m_language == QLatin1String("en")) {
        m_language = QStringLiteral("en");
    }
    else if (forAllTexts(has, hasPlural)) {
        m_source = Source::Sentences;
    }
    else if (PromptParts::areComplete()) {
        m_source = Source::OldSentences;
        m_parts = std::make_unique<const PromptParts>();
    }
    else {
        m_language = QStringLiteral("en");
    }
}

PromptBuilder::~PromptBuilder() = default;

/** @brief Whether the language has one of the texts that may be missing. The old ones don't have any. */
bool PromptBuilder::hasText(const char *text) const {
    return !m_parts && (m_source != Source::Sentences || !Translations::find(text).isEmpty());
}

QString PromptBuilder::translate(const char *text) const {
    /* a few of the texts may have a translation, but they would be mixed with English ones then */
    const QString ret = m_source == Source::Sentences ? Translations::find(text) : QString::fromUtf8(text);
    return ret.section(QLatin1Char('|'), 0, 0);
}

QString PromptBuilder::translate(const char *singular, const char *plural, int number) const {
    const QString ret = m_source == Source::Sentences ? Translations::find(singular, number)
                                                      : QString::fromUtf8(number == 1 ? singular : plural);
    return ret.section(QLatin1Char('|'), 0, 0).arg(number);
}

QString PromptBuilder::spokenDistance(int meters, bool imperial, bool afterIn) const {
    const Distances &texts = afterIn ? kAfterIn : kFromPlace;
    const SpokenDistance distance = SpokenDistance::from(meters, imperial);
    const int number = distance.twelfths / 12;
    const auto counted = [&](const Plural &text) { return translate(text.one, text.many, number); };
    using enum SpokenDistance::Unit;
    const bool isMiles = distance.unit == Miles;
    if (distance.unit == Meters) return counted(texts.meters);
    if (distance.unit == Feet) return counted(texts.feet);
    switch (distance.twelfths) {
        case 3:
            return translate(texts.quarterMile);
        case 4:
            return translate(texts.thirdMile);
        case 6:
            return translate(texts.halfMile);
        case 8:
            return translate(texts.twoThirdsMile);
        case 9:
            return translate(texts.threeQuartersMile);
        case 12:
            return translate(isMiles ? texts.mile : texts.kilometer);
        case 15:
            return translate(texts.oneAndAQuarterMiles);
        case 18:
            return translate(isMiles ? texts.oneAndAHalfMiles : texts.oneAndAHalfKilometers);
        case 30:
            return translate(isMiles ? texts.twoAndAHalfMiles : texts.twoAndAHalfKilometers);
        default:
            return counted(isMiles ? texts.miles : texts.kilometers);
    }
}

QString PromptBuilder::shownDistance(int meters, bool imperial) {
    meters = std::max(meters, 0);
    const auto withDecimal = [](double number) {
        const QString ret = QString::number(number, 'f', 1);
        const bool hasComma = QLocale(Translations::language()).decimalPoint() == QLatin1String(",");
        return hasComma ? QString(ret).replace(QLatin1Char('.'), QLatin1Char(',')) : ret;
    };
    if (imperial) {
        const double miles = meters / SpokenDistance::metersPerMile;
        if (miles >= 10.0) return QStringLiteral("%1 mi").arg(qRound(miles));
        if (miles >= 0.25) return QStringLiteral("%1 mi").arg(withDecimal(miles));
        return QStringLiteral("%1 ft").arg(std::max(qRound(meters * SpokenDistance::feetPerMeter / 10.0) * 10, 10));
    }
    if (meters >= 10000) return QStringLiteral("%1 km").arg(qRound(meters / 1000.0));
    if (meters >= 1000) return QStringLiteral("%1 km").arg(withDecimal(meters / 1000.0));
    const int step = meters >= 300 ? 50 : meters >= 50 ? 10 : meters >= 10 ? 5 : 1;
    return QStringLiteral("%1 m").arg(qRound(meters / double(step)) * step);
}

QString PromptBuilder::exitText(int number) const {
    number = std::max(number, 1);
    if (number <= static_cast<int>(std::size(kExits))) return translate(kExits[number - 1]);
    return translate(kExitNumber).arg(number);
}

QString PromptBuilder::spokenNumber(const QString &road) const {
    static const QRegularExpression letters(QStringLiteral("^(\\p{L}{1,3})[ -]?(?=\\d)"));
    static const QRegularExpression onlyDigits(QStringLiteral("^\\d+$"));

    QString ret = road;
    ret.replace(letters, QStringLiteral("\\1"));
    /* "A1(M)" */
    ret.replace(QLatin1Char('('), QLatin1Char(' ')).remove(QLatin1Char(')'));
    if (!m_parts && onlyDigits.match(ret).hasMatch()) return translate(kRoadNumber).arg(ret);
    if (m_language == QLatin1String("en")) return digitsInEnglish(ret);
    if (m_language == QLatin1String("de")) return digitsInGerman(ret);
    if (m_language == QLatin1String("hu")) return motorwayInHungarian(ret);
    return ret;
}

/** @brief A name for the voice, with the numbers of roads that are in it */
QString PromptBuilder::spokenName(const QString &name) const {
    /* "A4067", "A 9" and "A48(M)", but not "M7-es", which is already the way it is said */
    static const QRegularExpression road(
        QStringLiteral("(?<![\\p{L}\\p{N}-])(\\p{Lu}{1,3} ?\\d{1,4}(?:\\(M\\))?)(?![\\p{L}\\p{N}]|-\\p{L})"));
    const QString text = withoutAbbreviations(name, m_language);
    QString ret;
    qsizetype end = 0;
    for (const QRegularExpressionMatch &match : road.globalMatch(text)) {
        ret += QStringView(text).mid(end, match.capturedStart() - end);
        ret += spokenNumber(match.captured());
        end = match.capturedEnd();
    }
    ret += QStringView(text).mid(end);
    return ret;
}

/**
 * @brief What is on a sign for the voice, only the first of several places
 *
 * British signs often have the roads and the places in one text: "A46 Coventry East, M69 (M1) Leicester".
 */
QString PromptBuilder::spokenSign(const QString &places) const {
    static const QRegularExpression brackets(QStringLiteral("\\(([^()]*)\\)"));
    const QString all = firstOf(places);
    const QString first = all.section(QLatin1Char(','), 0, 0, QString::SectionSkipEmpty).trimmed();
    QString text;
    qsizetype end = 0;
    /* "Swansea (W)" is the exit for its west */
    for (const QRegularExpressionMatch &match : brackets.globalMatch(first)) {
        QString inside = match.captured(1);
        if (m_language == QLatin1String("en")) {
            inside.replace(QLatin1Char('&'), QStringLiteral("and"));
            for (const char *name : {"North", "East", "South", "West"}) {
                const QRegularExpression letter(QStringLiteral("\\b%1\\b").arg(QLatin1Char(name[0])));
                inside.replace(letter, QLatin1String(name));
            }
        }
        const bool isMotorway = inside == QLatin1String("M"); /* "A48(M)" */
        text += QStringView(first).mid(end, match.capturedStart() - end);
        text += isMotorway ? match.captured() : QLatin1Char(' ') + inside + QLatin1Char(' ');
        end = match.capturedEnd();
    }
    text += QStringView(first).mid(end);
    return spokenName(text.simplified());
}

QString PromptBuilder::spokenRoad(const RouteManeuver &maneuver) const {
    const QString name = spokenName(firstOf(maneuver.streetName));
    const QString number = spokenNumber(firstOf(maneuver.streetNameSystematic));

    /* The signs of motorways show the number, the ones of streets the name. Also a big road can be a street with a
     * name in a town, so only the type of the road counts. */
    const bool isMotorway = maneuver.nextRoadType == type_highway_land || maneuver.nextRoadType == type_highway_city;
    if (!number.isEmpty() && (isMotorway || name.isEmpty())) return number;
    return name.isEmpty() ? spokenSign(maneuver.destination) : name;
}

/** @return Nothing if the exit has no number, or if there is no sentence for it */
std::optional<Prompt> PromptBuilder::spokenExit(const RouteManeuver &maneuver, int distance, bool imperial) const {
    constexpr int unitedKingdom = 826, ireland = 372;
    const Signpost &sign = maneuver.sign;
    const QString number = exitNumber(maneuver);
    const bool isJunction = sign.country == unitedKingdom || sign.country == ireland;
    const auto exit = std::ranges::find_if(kNumberedExits, [&](const NumberedExit &e) {
        return e.action == maneuver.action && e.isJunction == isJunction;
    });
    if (number.isEmpty() || exit == std::end(kNumberedExits) || !hasText(exit->aheadTowards)) return std::nullopt;

    /* where it leads to is on the same sign, the name of the slip road isn't */
    QString target = maneuver.destination.isEmpty() ? spokenRoad(maneuver) : spokenSign(maneuver.destination);
    if (!sign.places.isEmpty())
        target = spokenSign(sign.places.first());
    else if (!sign.roads.isEmpty())
        target = spokenNumber(sign.roads.first().text);
    /* the maps have the numbers of the European roads, but the signs there don't */
    static const QRegularExpression european(QStringLiteral("^E ?\\d+$"));
    if (isJunction && european.match(target).hasMatch()) target.clear();
    QStringList arguments;
    if (distance > 0) arguments << spokenDistance(distance, imperial, true);
    const qsizetype names = arguments.size();
    arguments << number;
    if (!target.isEmpty()) arguments << target;
    const char *sentence = distance > 0 ? (target.isEmpty() ? exit->ahead : exit->aheadTowards)
                                        : (target.isEmpty() ? exit->now : exit->nowTowards);
    return fill(translate(sentence), arguments, names);
}

Prompt PromptBuilder::sentence(
    const RouteManeuver &maneuver, int distance, bool imperial, bool isSpoken, bool withRoad) const {
    const Situation *situation = situationOf(maneuver);
    if (!situation) return {};
    if (isSpoken && withRoad) {
        if (std::optional<Prompt> exit = spokenExit(maneuver, distance, imperial)) {
            capitalize(exit->pieces.front().text, m_language);
            return *exit;
        }
    }
    const bool isAhead = distance > 0;
    const bool isPlace = !maneuver.streetName.isEmpty() || !maneuver.streetNameSystematic.isEmpty();
    const auto distanceText = [&](int meters, bool afterIn) {
        return isSpoken ? spokenDistance(meters, imperial, afterIn)
                        : ShownText::isolated(shownDistance(meters, imperial));
    };

    const char *sentence = isAhead ? situation->ahead : situation->now;
    QStringList arguments;
    if (isAhead) arguments << distanceText(distance, true);
    if (maneuver.action == ManeuverAction::RoundaboutExit) arguments << exitText(maneuver.exitNumber);
    if (situation->isAway) arguments << distanceText(maneuver.distanceToPlace, false);
    qsizetype names = std::numeric_limits<qsizetype>::max();
    if (const QString road = isSpoken ? spokenRoad(maneuver) : ShownText::isolated(shownRoad(maneuver));
        withRoad && situation->nowOnto && !road.isEmpty()) {
        if (isPlace)
            sentence = isAhead ? situation->aheadOnto : situation->nowOnto;
        else
            sentence = isAhead ? situation->aheadTowards : situation->nowTowards;
        names = arguments.size();
        arguments << road;
    }
    Prompt ret = fill(translate(sentence), arguments, names);
    capitalize(ret.pieces.front().text, m_language);
    return ret;
}

bool PromptBuilder::canFollow(const RouteManeuver &maneuver) const {
    const Situation *situation = situationOf(maneuver);
    return situation && situation->then && hasText(situation->then);
}

Prompt PromptBuilder::spokenLanes(const Lanes &lanes, int distance, bool imperial) const {
    const char *name = nameOf(lanes);
    const auto has = [this](const char *text) { return hasText(text); };
    if (!name || !has(kUseLanes) || !has(kKeepInLanes) || !std::ranges::all_of(kLeftLanes, has) ||
        !std::ranges::all_of(kRightLanes, has) || !std::ranges::all_of(kMiddleLanes, has))
        return {};
    Prompt ret = distance > 0
                     ? fill(translate(kKeepInLanes), {spokenDistance(distance, imperial, true), translate(name)})
                     : fill(translate(kUseLanes), {translate(name)});
    capitalize(ret.pieces.front().text, m_language);
    return ret;
}

Prompt PromptBuilder::spokenAlert(const DriverAlert &alert, bool imperial) const {
    const auto has = [this](const char *text) { return hasText(text); };
    if (!std::ranges::all_of(std::array{kLevelCrossing, kSpeedCamera, kSharpBendLeft, kSharpBendRight}, has)) return {};
    Prompt ret;
    switch (alert.kind) {
        case AlertKind::LevelCrossing:
            ret = fill(translate(kLevelCrossing), {spokenDistance(alert.distance, imperial, true)});
            break;
        case AlertKind::SpeedCamera:
            ret = fill(translate(kSpeedCamera), {spokenDistance(alert.distance, imperial, true)});
            break;
        case AlertKind::SharpBend:
            ret = fill(translate(alert.isLeft ? kSharpBendLeft : kSharpBendRight), {});
            break;
        case AlertKind::School:
            return {};
    }
    capitalize(ret.pieces.front().text, m_language);
    return ret;
}

Prompt PromptBuilder::withLanes(Prompt prompt, const Lanes &lanes) const {
    const Prompt second = prompt.pieces.empty() ? Prompt() : spokenLanes(lanes, 0, false);
    if (second.pieces.empty()) return {};
    append(prompt, second);
    return prompt;
}

Prompt PromptBuilder::spoken(
    const RouteManeuver &maneuver, int distance, bool imperial, const RouteManeuver *second) const {
    if (second && canFollow(*second)) {
        Prompt ret = spoken(maneuver, distance, imperial);
        Prompt then = fill(translate(situationOf(*second)->then), {exitText(second->exitNumber)});
        capitalize(then.pieces.front().text, m_language);
        append(ret, then);
        return ret;
    }
    if (!m_parts) return sentence(maneuver, distance, imperial, true, true);
    const QString road = spokenRoad(maneuver);
    QString text = m_parts->spoken(maneuver, distance, imperial, road);
    if (text.isEmpty()) return {};
    capitalize(text, m_language);
    return {{{text, road.isEmpty()}}};
}

Prompt PromptBuilder::spokenBeginning(int distance, bool imperial) const {
    Prompt ret;
    if (m_parts)
        ret.pieces.push_back({m_parts->spokenBeginning(distance, imperial)});
    else
        ret = fill(translate(kBeginning), {spokenDistance(distance, imperial, false)});
    capitalize(ret.pieces.front().text, m_language);
    return ret;
}

std::chrono::milliseconds PromptBuilder::duration(const QString &text) {
    /* measured with the voices of Windows for English, which need a bit less in most cases */
    int ret = 400;
    for (const QChar c : text) {
        if (c.isDigit())
            ret += 300;
        else if (c == QLatin1Char(',') || c == QLatin1Char('.'))
            ret += 500;
        else if (c.isLetter()) {
            switch (c.script()) {
                case QChar::Script_Latin:
                case QChar::Script_Cyrillic:
                case QChar::Script_Greek:
                    ret += 70;
                    break;
                case QChar::Script_Han:
                case QChar::Script_Hiragana:
                case QChar::Script_Katakana:
                case QChar::Script_Hangul:
                    ret += 200; /* one is a whole syllable */
                    break;
                default:
                    ret += 100; /* the vowels often aren't letters of their own */
            }
        }
    }
    return std::chrono::milliseconds(ret);
}

QString PromptBuilder::shown(const RouteManeuver &maneuver, int distance, bool imperial) const {
    if (!m_parts) return sentence(maneuver, distance, imperial, false, true).text();
    QString ret = m_parts->shown(maneuver, distance, imperial, ShownText::isolated(shownRoad(maneuver)));
    capitalize(ret, m_language);
    return ret;
}

QString PromptBuilder::shownAction(const RouteManeuver &maneuver, bool imperial) const {
    if (!m_parts) return sentence(maneuver, 0, imperial, false, false).text();
    QString ret = m_parts->shown(maneuver, 0, imperial, {});
    capitalize(ret, m_language);
    return ret;
}
