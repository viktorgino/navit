#include "core/prompt_parts.h"

#include <algorithm>
#include <cmath>

#include <QRegularExpression>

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
    return ret + QStringView(text).mid(end);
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

QString distanceText(SpokenDistance distance) {
    using enum SpokenDistance::Unit;
    const int number = distance.twelfths / 12;
    const bool isWhole = distance.twelfths % 12 == 0;
    QString ret;
    switch (distance.unit) {
        case Meters:
            ret = filled("in %d meters", {QString::number(number)});
            break;
        case Kilometers:
            /* not all translations have a separator between the two numbers of "%d.%d kilometers" */
            if (isWhole) ret = counted("in one kilometer", number);
            if (ret.isEmpty()) ret = filled("in %d meters", {QString::number(distance.twelfths * 1000 / 12)});
            break;
        case Feet:
            ret = filled("in %d feet", {QString::number(number)});
            break;
        case Miles: {
            static const QRegularExpression separated(QStringLiteral("%d[.,]%d"));
            if (isWhole) {
                ret = counted("in one mile", number);
            }
            else if (find("in %d.%d miles").contains(separated)) {
                const int tenths = qRound(distance.twelfths / 1.2);
                ret = filled("in %d.%d miles", {QString::number(tenths / 10), QString::number(tenths % 10)});
            }
            break;
        }
    }
    return ret.isEmpty() ? filled("soon") : ret;
}

/** Remove what is left if a part is empty, and where the translations don't fit together */
QString tidy(QString text, const QString &time) {
    text = text.simplified().remove(QLatin1Char('\\'));
    /* the word before the time may already be a part of it, like "om om 500 meter" */
    if (!time.isEmpty()) {
        const QString first = time.section(QLatin1Char(' '), 0, 0) + QLatin1Char(' ');
        const qsizetype twice = text.indexOf(first + time, 0, Qt::CaseInsensitive);
        if (twice == 0 || (twice > 0 && text[twice - 1].isSpace())) text.remove(twice, first.size());
    }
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

}  // namespace

SpokenDistance SpokenDistance::from(int meters, bool imperial, bool roughly) {
    /* the nearest one of a few parts, then whole numbers, and longer distances only roughly */
    const auto large = [&](Unit unit, double number, std::initializer_list<int> parts) {
        if (number < 2.75) {
            const auto difference = [&](int twelfths) { return std::abs(12 * number - twelfths); };
            return SpokenDistance{unit, std::ranges::min(parts, {}, difference)};
        }
        return SpokenDistance{unit, 12 * roundTo(number, !roughly || number < 20 ? 1 : number < 100 ? 5 : 10)};
    };
    if (imperial) {
        const double feet = meters * feetPerMeter;
        if (feet < 1150) return {Unit::Feet, 12 * roundTo(feet, !roughly || feet < 95 ? 10 : feet < 475 ? 50 : 100)};
        /* the usual distances of the prompts are close to 2/3 and 1 1/4 of a mile */
        return large(Unit::Miles, meters / metersPerMile, {3, 4, 6, 8, 9, 12, 15, 18, 24, 30});
    }
    if (meters < 950)
        return {Unit::Meters, 12 * roundTo(meters, !roughly || meters < 95 ? 10 : meters < 275 ? 50 : 100)};
    return large(Unit::Kilometers, meters / 1000., {12, 18, 24, 30});
}

bool PromptParts::areComplete() {
    const auto has = [](const char *text) { return !find(text).isEmpty(); };
    return std::ranges::all_of(
               std::initializer_list<const char *>{
                   "Turn %1$s%2$s %3$s%4$s", "easily ", "strongly ", "left", "right", "now", "soon", "in %d meters",
                   "first exit", "second exit", "third exit", "fourth exit", "fifth exit",
                   "Leave the roundabout at the %1$s %2$s", "You have reached your destination %s"},
               has) &&
           (has("Make a U-turn %1$s|left") || has("When possible, please turn around"));
}

QString PromptParts::sentence(
    const RouteManeuver &maneuver, When when, SpokenDistance distance, const QString &road) const {
    const QString words = when == When::Ahead ? distanceText(distance) : when == When::Now ? filled("now") : QString();
    /* not all sentences have a space beside it */
    const QString time = words.isEmpty() ? words : QStringLiteral(" %1 ").arg(words);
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
            if (when != When::Ahead) break;
            /* two sentences, the old one has no place for a distance */
            const QString entry = filled("Enter the roundabout %s", {time});
            ret = tidy(entry.isEmpty() ? words : entry, words) + QStringLiteral(". ") + ret;
            break;
        }
        case Waypoint:
        case Arrive:
            ret = filled("You have reached your destination %s", {time});
            break;
        case None:
            break;
    }
    return tidy(ret, words);
}
