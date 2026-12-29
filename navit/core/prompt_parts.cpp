#include "core/prompt_parts.h"

#include <algorithm>
#include <cmath>

#include <QRegularExpression>

#include "core/prompt_builder.h"
#include "core/shown_text.h"
#include "core/translations.h"

namespace {

const char *const exits[] = {"first exit", "second exit", "third exit", "fourth exit", "fifth exit", "sixth exit"};

int roundTo(double value, int step) { return std::max(static_cast<int>(std::lround(value / step)) * step, step); }

/** Fill in the arguments of printf(): "%s" and "%d" one after the other, "%2$s" by its number */
QString format(QString text, const QStringList &args) {
    static const QRegularExpression placeholder(QStringLiteral("%(?:(\\d)\\$)?[sd]"));
    /* some translators have kept the hint after it, like "|left" */
    if (const qsizetype hint = text.indexOf(QLatin1Char('|')); hint >= 0) text.truncate(hint);
    QString ret;
    qsizetype end = 0, next = 0;
    for (const QRegularExpressionMatch &match : placeholder.globalMatch(text)) {
        const qsizetype index = match.hasCaptured(1) ? match.capturedView(1).toInt() - 1 : next++;
        ret += QStringView(text).mid(end, match.capturedStart() - end);
        ret += args.value(index);
        end = match.capturedEnd();
    }
    ret += QStringView(text).mid(end);
    return ret;
}

/** Empty if there is no translation. Some translators have copied the English text instead. */
QString find(const char *text, int number = -1) {
    const QString ret = Translations::find(text, number);
    return ret == QLatin1String(text) || ret == QString(QLatin1String(text)).replace("one mile", "%d miles") ? QString()
                                                                                                             : ret;
}

QString filled(const char *text, const QStringList &args = {}) {
    const QString found = find(text);
    return found.isEmpty() ? found : format(found, args);
}

/** @return Empty if the translation has no place for the number, Qt doesn't know the plural forms of all languages */
QString counted(const char *text, int number) {
    const QString found = find(text, number);
    return number == 1 || found.contains(QLatin1String("%d")) ? format(found, {QString::number(number)}) : QString();
}

/** The texts for a distance, there is one for the time until the maneuver and one for the length */
struct DistanceTexts {
    const char *meters, *kilometer, *feet, *mile, *partOfMiles;
};
constexpr DistanceTexts kIn = {"in %d meters", "in one kilometer", "in %d feet", "in one mile", "in %d.%d miles"};
constexpr DistanceTexts kLength = {"%d meters", "one kilometer", "%d feet", "one mile", "%d.%d miles"};

bool hasMiles() {
    /* some have forgotten the separator between the two numbers */
    static const QRegularExpression separated(QStringLiteral("%d\\s?[^\\s%]\\s?%d"));
    return std::ranges::all_of(std::initializer_list<DistanceTexts>{kIn, kLength}, [](const DistanceTexts &texts) {
        return !find(texts.feet).isEmpty() && find(texts.partOfMiles).contains(separated) &&
               std::ranges::none_of(std::initializer_list<int>{1, 2, 3, 5, 20, 100}, [&](int number) {
                   return counted(texts.mile, number).isEmpty();
               });
    });
}

QString distanceText(SpokenDistance distance, const DistanceTexts &texts) {
    using enum SpokenDistance::Unit;
    const int number = distance.twelfths / 12;
    const bool isWhole = distance.twelfths % 12 == 0;
    switch (distance.unit) {
        case Meters:
            return filled(texts.meters, {QString::number(number)});
        case Kilometers: {
            /* not all translations have a separator between the two numbers of "%d.%d kilometers" */
            const QString ret = isWhole ? counted(texts.kilometer, number) : QString();
            return ret.isEmpty() ? filled(texts.meters, {QString::number(distance.twelfths * 1000 / 12)}) : ret;
        }
        case Feet:
            return filled(texts.feet, {QString::number(number)});
        case Miles: {
            if (isWhole) return counted(texts.mile, number);
            const int tenths = qRound(distance.twelfths / 1.2);
            return filled(texts.partOfMiles, {QString::number(tenths / 10), QString::number(tenths % 10)});
        }
    }
    return {};
}

/** "Route" and "Destination" are the same in some languages. "Waypoint %d" had a number for each. */
QString title(const char *text) { return format(Translations::find(text), {}).simplified(); }

/** The name of a place the driver wants to go to */
QString placeName(ManeuverAction action) {
    return title(action == ManeuverAction::Waypoint ? "Waypoint %d" : "Destination");
}

QString withColon(const QString &before, const QString &text) { return QStringLiteral("%1: %2").arg(before, text); }

/** Remove what is left if a part is empty */
QString tidy(QString text) {
    text = text.simplified().remove(QLatin1Char('\\'));
    text.replace(QLatin1String(" ,"), QLatin1String(","));
    while (text.endsWith(QLatin1Char(',')) || text.endsWith(QLatin1Char(':'))) text.chop(1);
    return text;
}

/** Begins with a space, as the sentences expect it */
QString roadText(const RouteManeuver &maneuver, const QString &road) {
    const QString space = QStringLiteral(" ");
    if (road.isEmpty()) return {};
    if (maneuver.streetName.isEmpty() && maneuver.streetNameSystematic.isEmpty()) {
        const QString towards = filled("towards %s", {road});
        return towards.isEmpty() ? towards : space + towards;
    }
    if (!maneuver.streetName.isEmpty()) {
        const QString into = filled("%sinto %s%s%s", {space, road, {}, {}});
        return into.isEmpty() ? filled("%1$sonto %2$s", {space, road}) : into;
    }
    const QString into = filled("%sinto the %s", {space, road});
    return into.isEmpty() ? filled("%1$sonto the %2$s%3$s%4$s", {space, road, {}, {}}) : into;
}

/** @param words When to do it, may be empty */
QString sentence(const RouteManeuver &maneuver, const QString &words, bool isAhead, const QString &road) {
    /* not all sentences have a space beside it */
    const QString time = words.isEmpty() ? QString() : QStringLiteral(" %1 ").arg(words);
    const QString target = roadText(maneuver, road);
    const auto turn = [&](const char *strength, const char *direction) {
        return filled("Turn %1$s%2$s %3$s%4$s", {filled(strength), filled(direction), time, target});
    };
    /* the older translations don't have the sentences for motorways */
    const auto orSlightly = [&](const QString &text, const char *direction) {
        return text.isEmpty() ? turn("easily ", direction) : text;
    };

    QString ret;
    using enum ManeuverAction;
    switch (maneuver.action) {
        case Straight:
            ret = filled("Continue straight %1$s%2$s%3$s", {time, {}, target});
            break;
        case SlightLeft:
            ret = turn("easily ", "left");
            break;
        case Left:
            ret = turn("", "left");
            break;
        case SharpLeft:
            ret = turn("strongly ", "left");
            break;
        case SlightRight:
            ret = turn("easily ", "right");
            break;
        case Right:
            ret = turn("", "right");
            break;
        case SharpRight:
            ret = turn("strongly ", "right");
            break;
        case KeepLeft:
            ret = orSlightly(filled("Keep left %1$s%2$s%3$s", {time, {}, target}), "left");
            break;
        case KeepRight:
            ret = orSlightly(filled("Keep right %1$s%2$s%3$s", {time, {}, target}), "right");
            break;
        case ExitLeft:
        case ExitRight: {
            const bool isLeft = maneuver.action == ExitLeft;
            const QString side = filled(isLeft ? "on your left" : "on your right");
            if (!side.isEmpty()) ret = filled("Take the exit %1$s %2$s%3$s", {side, time, target});
            ret = orSlightly(ret, isLeft ? "left" : "right");
            break;
        }
        case MergeLeft:
            ret = orSlightly(filled("Merge %1$s%2$s|left", {time, target}), "left");
            break;
        case MergeRight:
            ret = orSlightly(filled("Merge %1$s%2$s|right", {time, target}), "right");
            break;
        case UTurnLeft:
        case UTurnRight:
            ret = filled("Make a U-turn %1$s|left", {time});
            if (ret.isEmpty()) ret = filled("When possible, please turn around");
            break;
        case RoundaboutExit: {
            const std::size_t exit = std::max(maneuver.exitNumber, 1);
            QString number = exit <= std::size(exits) ? filled(exits[exit - 1]) : QString();
            if (number.isEmpty()) number = QString::number(exit);
            ret = filled("Leave the roundabout at the %1$s %2$s", {number, target});
            if (!isAhead) break;
            /* two sentences, the old one has no place for a distance */
            const QString entry = filled("Enter the roundabout %s", {time});
            ret = tidy(entry.isEmpty() ? words : entry) + QStringLiteral(". ") + ret;
            break;
        }
        case Waypoint:
            ret = isAhead ? withColon(placeName(Waypoint), words) : placeName(Waypoint);
            break;
        case Arrive:
            ret = filled("You have reached your destination %s", {time});
            break;
        case None:
            break;
    }
    return tidy(ret);
}

}  // namespace

SpokenDistance SpokenDistance::from(int meters, bool imperial) {
    /* the nearest one of a few parts, then whole numbers, and longer distances only roughly */
    const auto large = [&](Unit unit, double number, std::initializer_list<int> parts) {
        if (number < 2.75) {
            const auto difference = [&](int twelfths) { return std::abs(12 * number - twelfths); };
            return SpokenDistance{unit, std::ranges::min(parts, {}, difference)};
        }
        return SpokenDistance{unit, 12 * roundTo(number, number < 20 ? 1 : number < 100 ? 5 : 10)};
    };
    if (imperial) {
        const double feet = meters * feetPerMeter;
        if (feet < 1150) return {Unit::Feet, 12 * roundTo(feet, feet < 95 ? 10 : feet < 475 ? 50 : 100)};
        /* the usual distances of the prompts are close to 2/3 and 1 1/4 of a mile */
        return large(Unit::Miles, meters / metersPerMile, {3, 4, 6, 8, 9, 12, 15, 18, 24, 30});
    }
    if (meters < 950) return {Unit::Meters, 12 * roundTo(meters, meters < 95 ? 10 : meters < 275 ? 50 : 100)};
    return large(Unit::Kilometers, meters / 1000., {12, 18, 24, 30});
}

bool PromptParts::areComplete() {
    const auto has = [](const char *text) { return !find(text).isEmpty(); };
    return std::ranges::all_of(
               std::initializer_list<const char *>{
                   "Turn %1$s%2$s %3$s%4$s", "easily ", "strongly ", "left", "right", "now", "in %d meters",
                   "%d meters", "first exit", "second exit", "third exit", "fourth exit", "fifth exit",
                   "Leave the roundabout at the %1$s %2$s", "You have reached your destination %s"},
               has) &&
           (has("Make a U-turn %1$s|left") || has("When possible, please turn around")) &&
           !title("Destination").isEmpty() && !title("Waypoint %d").isEmpty() && !title("Route").isEmpty();
}

PromptParts::PromptParts() : m_hasMiles(hasMiles()) {}

QString PromptParts::timeText(int distance, bool imperial) const {
    return distance > 0 ? distanceText(SpokenDistance::from(distance, imperial && m_hasMiles), kIn) : filled("now");
}

QString PromptParts::spoken(const RouteManeuver &maneuver, int distance, bool imperial, const QString &road) const {
    if (PromptBuilder::isAway(maneuver)) {
        /* "destination: 300 meters" would be misunderstood before the end of the way */
        if (distance > 0) return {};
        const SpokenDistance away = SpokenDistance::from(maneuver.distanceToPlace, imperial && m_hasMiles);
        return withColon(placeName(maneuver.action), distanceText(away, kLength));
    }
    return sentence(maneuver, timeText(distance, imperial), distance > 0, road);
}

QString PromptParts::spokenBeginning(int distance, bool imperial) const {
    return withColon(title("Route"), timeText(distance, imperial));
}

QString PromptParts::shown(const RouteManeuver &maneuver, int distance, bool imperial, const QString &road) const {
    QString ret;
    if (PromptBuilder::isAway(maneuver))
        ret = withColon(
            placeName(maneuver.action),
            ShownText::isolated(PromptBuilder::shownDistance(maneuver.distanceToPlace, imperial)));
    else if (maneuver.action == ManeuverAction::Arrive && distance > 0)
        ret = placeName(maneuver.action); /* not reached yet */
    else
        ret = sentence(maneuver, {}, false, road);
    if (distance <= 0 || ret.isEmpty()) return ret;
    return QStringLiteral("%1 (%2)").arg(ret, ShownText::isolated(PromptBuilder::shownDistance(distance, imperial)));
}
