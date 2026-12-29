#include "navigationstate.h"

#include <algorithm>
#include <array>
#include <tuple>

#include <QColor>
#include <QDateTime>

#include "core/clock.h"
#include "core/geometry.h"
#include "core/logging.h"
#include "core/opening_texts.h"
#include "core/road_signs.h"
#include "core/router.h"
#include "core/shown_text.h"
#include "core/tracking.h"
#include "core/translations.h"
#include "graphics.h"

/** Like "First Street (A 1)". The name isn't isolated: it is the only text here that has a direction, so the number is
 * always behind it, for the Hebrew ones on their left. */
static QString street_label(const QString &name, const QString &number) {
    return name.isEmpty() || number.isEmpty() ? name + number
                                              : QString("%1 (%2)").arg(name, ShownText::isolated(number));
}

static bool turns_left(const RouteManeuver &maneuver) {
    using enum ManeuverAction;
    switch (maneuver.action) {
        case SlightLeft:
        case Left:
        case SharpLeft:
        case KeepLeft:
        case ExitLeft:
        case MergeLeft:
            return true;
        case RoundaboutExit:
            return maneuver.roundaboutTurn < 0;
        default:
            return false;
    }
}

QString NavigationReader::describe(const Maneuver &maneuver, bool hasSign) {
    const Signpost &sign = maneuver.sign;
    const auto isOnSign = [&](const QString &number) {
        return std::ranges::find(sign.roads, number, &RoadNumber::text) != sign.roads.end();
    };
    QStringList numbers = maneuver.streetNameSystematic.split(';', Qt::SkipEmptyParts);
    if (maneuver.nextRoadType == type_ramp && !sign.roads.isEmpty()) {
        /* the number of a slip road is often that of the road that the driver leaves */
        numbers = hasSign ? QStringList() : QStringList{sign.roads.first().text};
    }
    else if (hasSign) {
        if (maneuver.nextRoadType == type_ramp && !sign.exit.isEmpty() && !sign.places.isEmpty()) numbers.clear();
        numbers.removeIf(isOnSign);
    }
    const QString ret = street_label(maneuver.streetName, numbers.join(';'));
    if (!ret.isEmpty()) return ret;
    /* These sentences are for the end of the way, before that the driver only needs to know what is there */
    if (maneuver.distance > maneuver.announceAt.level0) {
        if (maneuver.shortText == Translations::translate("You have reached your destination"))
            return Translations::translate("Destination");
        if (maneuver.shortText == Translations::translate("You have reached your waypoint"))
            return Translations::translate("Waypoint %d").remove("%d").simplified();
    }
    return maneuver.shortText;
}

NavigationReader::NavigationReader(NavitInterface &navit) : m_navit(navit) {
    const NavitSignals *signal = &navit.getSignals();
    connect(signal, &NavitSignals::trackingChanged, this, &NavigationReader::read);
    connect(signal, &NavitSignals::vehicleMoved, this, &NavigationReader::read);
    connect(signal, &NavitSignals::destinationChanged, this, &NavigationReader::read);
    connect(signal, &NavitSignals::routeChanged, this, &NavigationReader::read);
    if (const Navigation *navigation = navit.get_navigation()) {
        connect(navigation, &Navigation::maneuversChanged, this, &NavigationReader::read);
        connect(navigation, &Navigation::nextManeuverChanged, this, &NavigationReader::read);
        connect(navigation, &Navigation::statusChanged, this, &NavigationReader::read);
    }
}

/** See NavigationState::lineHint */
static QString line_hint(const RouteState &state, const NavitVehicleState &vehicle, bool on_street, bool imperial) {
    const RouteResult &route = *state.route;
    std::size_t current = state.progress.segment;
    /* where the way leaves a street there can be a piece of it without a length */
    while (current + 1 < route.segments.size() && route.segments[current].length == 0) current++;
    if (current >= route.segments.size()) return {};
    /* a vehicle that needs no streets always has a line */
    const auto is_line = [](const RouteSegment &segment) { return segment.item.map == MapId::None; };
    if (std::ranges::none_of(route.waypoints, [](const auto &stop) { return stop.way != nullptr; })) return {};
    if (!is_line(route.segments[current])) {
        /* most of the time there is no turn that could be told, the road bends and the line goes straight on */
        const double done = route.totalDistance - state.progress.remainingDistance;
        for (std::size_t i = current + 1; i < route.segments.size(); i++) {
            const double ahead = route.segments[i].distanceTo - done;
            if (ahead > 300) break;
            if (is_line(route.segments[i]) && ahead > 0)
                return Translations::translate("The way leaves the road in %1. Follow the line then.")
                    .arg(ShownText::isolated(Navigation::formatDistance(static_cast<int>(ahead), imperial)));
        }
        return {};
    }
    const std::optional<GeoCoord> position = vehicle.knownPosition();
    const std::optional<Point2i> point = position ? from_geo(route.pro, *position) : std::nullopt;
    const double distance = point ? map_distance(route.pro, *point, state.progress.position) : 0;
    constexpr double on_line = 20; /* the error of the position */
    /* the way can begin or end beside a road */
    if (distance < on_line)
        return on_street ? QString() : Translations::translate("There is no road here. Follow the line.");
    return Translations::translate("There is no road here. The line is %1 away.")
        .arg(ShownText::isolated(Navigation::formatDistance(static_cast<int>(distance), imperial)));
}

void NavigationReader::read() {
    NavigationSnapshot ret;
    const NavitVehicleState vehicle = m_navit.getVehicleState();
    ret.estimated = vehicle.estimated;
    ret.hasPosition = vehicle.valid;
    /* the tracking keeps its last street if it isn't used or if there is no position any more */
    bool on_street = false;
    if (const Tracking *tracking = m_navit.get_tracking(); tracking && m_navit.isTracking() && vehicle.valid) {
        const TrackingUpdate &update = tracking->current();
        ret.street = street_label(update.streetName, update.streetNameSystematic);
        on_street = update.matchedItem.has_value();
    }
    if (const Navigation *navigation = m_navit.get_navigation()) {
        ret.status = navigation->status();
        ret.imperial = navigation->isImperial();
        ret.routeNotice = navigation->routeNotice();
        ret.lanes = navigation->lanes();
        if (const std::optional<Maneuver> next = navigation->nextManeuver()) {
            if (!next->iconId.isEmpty()) ret.nextTurnIcon = Graphics::icon_path(next->iconId);
            ret.nextTurnDistance = Navigation::formatDistance(next->distance, ret.imperial);
            ret.sign = next->sign;
            ret.isSignLeft = turns_left(*next);
            ret.nextTurn = describe(*next, false);
            ret.nextTurnBesideSign = describe(*next, true);
            if (const std::optional<Maneuver> then = navigation->secondManeuver(); then && !then->iconId.isEmpty())
                ret.thenIcon = Graphics::icon_path(then->iconId);
        }
    }
    if (const Router *router = m_navit.get_route()) {
        const RouteState state = router->state();
        const bool isEmpty = state.route->segments.empty();
        /* also while another one is calculated, the last one is still of no use then */
        ret.routeLost = state.lost || (state.status == RouteStatus::NotFound && isEmpty);
        if (!isEmpty && !ret.routeLost) {
            ret.distance = state.progress.remainingDistance;
            ret.seconds = state.progress.remainingTime / 10;
            ret.routeOutdated = state.outdated;
            ret.routeHasLanes = !state.route->lanes.empty();
        }
        ret.routeError = state.error;
        if (!ret.routeLost) ret.lineHint = line_hint(state, vehicle, on_street, ret.imperial);
    }
    emit snapshotRead(ret);
}

void NavigationState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    m_reader.reset();
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        connect(&navit->getNavit().getSignals(), &NavitSignals::noticed, this, &NavigationState::noticed);
        m_reader.reset(new NavigationReader(navit->getNavit()));
        connect(m_reader.get(), &NavigationReader::snapshotRead, this, &NavigationState::show);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    else {
        show({});
    }
    emit navitChanged();
}

void NavigationState::setDark(bool dark) {
    if (m_dark == dark) return;
    m_dark = dark;
    emit darkChanged();
    emit nextTurnChanged();
}

void NavigationState::show(const NavigationSnapshot &snapshot) {
    const NavigationSnapshot old = std::exchange(m_state, snapshot);
    /* a short calculation while driving isn't shown */
    if (m_state.status == NavigationStatus::Recalculating) m_state.status = NavigationStatus::Routing;

    const auto turn = [](const NavigationSnapshot &s) {
        return std::tie(s.nextTurn, s.nextTurnBesideSign, s.nextTurnDistance, s.nextTurnIcon, s.thenIcon);
    };
    const auto progress = [](const NavigationSnapshot &s) { return std::tie(s.distance, s.seconds, s.imperial); };
    if (turn(old) != turn(m_state)) emit nextTurnChanged();
    if (old.sign != m_state.sign || old.isSignLeft != m_state.isSignLeft) emit signChanged();
    if (old.lanes != m_state.lanes) {
        m_visibleLanes = visible_lanes(m_state.lanes, maxLanes);
        emit lanesChanged();
    }
    if (old.routeHasLanes != m_state.routeHasLanes) emit routeHasLanesChanged();
    /* the time of arrival also changes while the vehicle stands still */
    if (progress(old) != progress(m_state) || m_state.seconds >= 0) emit progressChanged();
    if (old.routeOutdated != m_state.routeOutdated) emit routeOutdatedChanged();
    if (old.routeLost != m_state.routeLost) emit routeLostChanged();
    if (old.routeError != m_state.routeError) emit routeErrorChanged();
    if (old.routeNotice != m_state.routeNotice) emit routeNoticeChanged();
    if (old.lineHint != m_state.lineHint) emit lineHintChanged();
    if (old.street != m_state.street) emit currentStreetChanged();
    if (old.estimated != m_state.estimated) emit positionEstimatedChanged();
    if (old.hasPosition != m_state.hasPosition) emit positionKnownChanged();
    if (old.status != m_state.status) {
        qCDebug(lcGui) << "Navigation status" << Navigation::statusName(m_state.status);
        emit statusChanged();
    }
}

QStringList NavigationState::directions() const {
    QStringList ret;
    if (const Navigation *navigation = m_navit ? m_navit->getNavit().get_navigation() : nullptr) {
        for (const Maneuver &maneuver : navigation->maneuvers()) {
            if (!maneuver.longText.isEmpty()) ret << maneuver.longText;
        }
    }
    return ret;
}

QUrl NavigationState::iconFile(const QString &icon) const {
    if (icon.isEmpty()) return {};
    return QUrl::fromLocalFile(icon + (m_dark ? "_wh.svg" : "_bk.svg"));
}

QVariantMap NavigationState::describe(const Signpost &sign, bool isLeft) {
    if (sign.isEmpty()) return {};
    const auto addColors = [](QVariantMap &map, const SignColors &colors) {
        map["background"] = QColor(colors.background);
        map["foreground"] = QColor(colors.text);
    };
    QVariantList roads;
    for (const RoadNumber &number : sign.roads) {
        QVariantMap road{{"text", number.text}};
        if (const auto colors = shield_colors(sign.country, number.road)) addColors(road, *colors);
        roads << road;
    }
    QVariantMap ret{{"exit", sign.exit}, {"left", isLeft}, {"roads", roads}, {"places", sign.places}};
    addColors(ret, sign_colors(sign.country, sign.road));
    return ret;
}

QVariantList NavigationState::describe(const Lanes &lanes, const LaneRange &visible) {
    /* in the order of LaneArrow::Bit, which is from left to right */
    static constexpr std::array<const char *, LaneArrow::count> names{
        "sharp-left", "turn-left",   "slight-left", "through",    "slight-right",
        "turn-right", "sharp-right", "reverse",     "merge-left", "merge-right"};
    QVariantList ret;
    for (std::size_t i = visible.first; i < visible.first + visible.count; i++) {
        const Lane &lane = lanes[i];
        const auto nameOf = [&](std::size_t arrow) {
            QString name = QString::fromLatin1(names[arrow]);
            /* one turns around over the other half of the road, which is beside the nearest edge */
            if ((1 << arrow) == LaneArrow::Reverse) name += i < lanes.size() / 2 ? "-left" : "-right";
            return name;
        };
        QStringList arrows;
        QString used;
        for (std::size_t arrow = 0; arrow < names.size(); arrow++) {
            if (lane.arrows & (1 << arrow)) arrows << nameOf(arrow);
            if (lane.used & (1 << arrow)) used = nameOf(arrow);
        }
        const char *advice = lane.advice == LaneAdvice::Recommended ? "recommended"
                             : lane.advice == LaneAdvice::Possible  ? "possible"
                                                                    : "wrong";
        ret << QVariantMap{{"arrows", arrows}, {"used", used}, {"advice", advice}};
    }
    return ret;
}

int NavigationState::lanesRight() const {
    return static_cast<int>(m_state.lanes.size() - m_visibleLanes.first - m_visibleLanes.count);
}

QString NavigationState::distance() const {
    return m_state.distance < 0 ? QString() : Navigation::formatDistance(m_state.distance, m_state.imperial);
}

QString NavigationState::arrivalTime() const {
    if (m_state.seconds < 0) return {};
    return HoursFormat::ofUser().time(Clock::now().toLocalTime().addSecs(m_state.seconds).time());
}

QString NavigationState::formatDuration(int seconds) {
    const int minutes = seconds / 60, hours = minutes / 60, days = hours / 24;
    if (days) return tr("%1 day %2 h %3 min").arg(days).arg(hours % 24).arg(minutes % 60);
    if (hours) return tr("%1 h %2 min").arg(hours).arg(minutes % 60);
    if (minutes) return tr("%1 min").arg(minutes);
    return tr("%1 seconds").arg(seconds);
}
