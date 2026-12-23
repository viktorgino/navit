#include "core/navigation.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_map>
#include <utility>

#include "config_loader_navit.h"
#include "core/geometry.h"
#include "core/logging.h"

namespace {

constexpr double kFeetPerMeter = 3.2808399;
constexpr double kMetersPerMile = 1609.344;
/** The driver is told if the street is farther away from the place than this, in meters */
constexpr int kFarFromStreet = 100;

QString formatStreetTarget(const QString &name, const QString &sys) {
    if (!name.isEmpty() && !sys.isEmpty()) return QStringLiteral("%1 (%2)").arg(name, sys);
    return !name.isEmpty() ? name : sys;
}

}  // namespace

Navigation::Navigation(QObject *parent) : QObject(parent) {
    // Populate default thresholds matching navit.json (including upstream bike/pedestrian types)
    const auto addGroup = [&](std::initializer_list<enum item_type> types, AnnounceThreshold t) {
        for (enum item_type ty : types) m_thresholds[ty] = t;
    };
    addGroup(
        {type_street_0, type_street_1_city, type_street_parking_lane, type_living_street, type_street_service},
        {25, 100, 200});
    addGroup({type_street_2_city, type_street_3_city, type_street_4_city, type_ramp}, {50, 200, 500});
    addGroup(
        {type_highway_city, type_street_1_land, type_street_2_land, type_street_3_land, type_street_4_land},
        {100, 400, 1000});
    addGroup({type_street_n_lanes, type_highway_land}, {300, 1000, 2000});
    addGroup(
        {type_cycleway, type_track_paved, type_track_gravelled, type_street_pedestrian, type_footway}, {30, 100, 200});
    addGroup(
        {type_path, type_track_ground, type_bridleway, type_hiking, type_hiking_mountain, type_track_unpaved,
         type_track_grass},
        {20, 75, 150});
    addGroup({type_steps}, {10, 30, 50});
    addGroup({type_roundabout}, {25, 100, 200});
    addGroup({type_ferry}, {50, 200, 500});
}

void Navigation::loadConfig(const NavitNavigationConfig &config) {
    for (const NavitAnnounceConfig &announce : config.announce) {
        const AnnounceThreshold t{announce.level0, announce.level1, announce.level2};
        for (const QString &name : announce.type.split(',')) {
            const QByteArray bytes = name.trimmed().toLatin1();
            const enum item_type type = ItemType::fromName(bytes.constData());
            if (type != type_none)
                setAnnounceThreshold(type, t);
            else
                qCWarning(lcConfig) << "Invalid type for announcement:" << name;
        }
    }
}

void Navigation::setAnnounceThreshold(enum item_type type, AnnounceThreshold threshold) {
    std::lock_guard lock(m_mutex);
    m_thresholds[type] = threshold;
}

AnnounceThreshold Navigation::announceThreshold(enum item_type type) const {
    std::lock_guard lock(m_mutex);
    if (const auto it = m_thresholds.find(type); it != m_thresholds.end()) return it->second;
    return {50, 200, 500};
}

void Navigation::setImperial(bool imperial) {
    std::lock_guard lock(m_mutex);
    m_place.imperial = imperial;
}

bool Navigation::isImperial() const {
    std::lock_guard lock(m_mutex);
    return m_place.imperial;
}

void Navigation::setRouter(Router *router) {
    if (m_router == router) return;
    disconnect(m_statusConn);
    disconnect(m_routeConn);
    disconnect(m_progressConn);
    m_router = router;
    if (!m_router) {
        reset();
        return;
    }

    const RouteState state = router->state();
    setRoute(state.route);
    if (!state.route->segments.empty()) updateProgress(state.progress);
    m_statusConn = connect(router, &Router::statusChanged, this, &Navigation::showRouteStatus, Qt::DirectConnection);
    m_routeConn = connect(router, &Router::routeChanged, this, &Navigation::setRoute, Qt::DirectConnection);
    m_progressConn = connect(router, &Router::progressChanged, this, &Navigation::updateProgress, Qt::DirectConnection);
}

void Navigation::showRouteStatus(RouteStatus routeStatus) {
    switch (routeStatus) {
        case RouteStatus::NoDestination:
            reset();
            setStatus(NavigationStatus::NoDestination);
            break;
        case RouteStatus::DestinationSet:
            setStatus(NavigationStatus::PositionWait);
            break;
        case RouteStatus::NotFound:
            reset();
            setStatus(NavigationStatus::NoRoute);
            break;
        case RouteStatus::BuildingGraph:
        case RouteStatus::BuildingPath:
            setStatus(
                status() >= NavigationStatus::Recalculating ? NavigationStatus::Recalculating
                                                            : NavigationStatus::Calculating);
            break;
        case RouteStatus::Done:
            break;
    }
}

void Navigation::reset() {
    m_lastAnnounced = {};
    m_beginningIsKnown = false;
    {
        std::lock_guard lock(m_mutex);
        m_place.route.reset();
    }
    emit maneuversChanged();
}

void Navigation::setStatus(NavigationStatus st) {
    {
        std::lock_guard lock(m_mutex);
        if (m_status == st) return;
        m_status = st;
    }
    emit statusChanged(st);
}

NavigationStatus Navigation::status() const {
    std::lock_guard lock(m_mutex);
    return m_status;
}

QList<Maneuver> Navigation::maneuvers(std::size_t count) const {
    /* the texts are made without the lock, so that a long list doesn't stop the thread of the core */
    const Place place = [this] {
        std::lock_guard lock(m_mutex);
        return m_place;
    }();
    QList<Maneuver> ret;
    if (!place.route) return ret;
    for (const RouteManeuver *maneuver : place.route->maneuversAhead(place.progress, count))
        ret.append(present(*maneuver, place, ret.isEmpty()));
    return ret;
}

std::optional<Maneuver> Navigation::nextManeuver() const {
    const QList<Maneuver> next = maneuvers(1);
    return next.isEmpty() ? std::nullopt : std::make_optional(next.first());
}

std::vector<ManeuverPlace> Navigation::placesAhead(const RouteResult &route, const RouteProgress &progress) const {
    /* in meters, a vehicle that is shown further behind its position doesn't exist */
    constexpr int behind = 100;
    /* the next one, one that is shown together with it, and the same after the next position */
    constexpr int max_count = 4;

    const std::vector<RouteManeuver> &all = route.maneuvers;
    const int driven = route.totalDistance - progress.remainingDistance;
    auto it = std::ranges::partition_point(all, [&](const RouteManeuver &m) { return m.segment < progress.segment; });
    while (it != all.begin() && std::prev(it)->distanceTo > driven - behind) --it;

    std::vector<ManeuverPlace> ret;
    for (int count = 0; it != all.end() && count < max_count; ++it) {
        if (it->onlyTurnAround || it->firstSegment > progress.segment || it->action == ManeuverAction::None ||
            it->action == ManeuverAction::Straight || it->action == ManeuverAction::MergeLeft ||
            it->action == ManeuverAction::MergeRight)
            continue;
        /* a roundabout is only announced shortly before it, that is too late for the view on a fast road */
        const enum item_type road = route.segments[it->segment].item.type;
        ret.push_back(
            {.position =
                 route.pro == projection_mg ? it->position : convert_projection(it->position, route.pro, projection_mg),
             .remainingDistance = route.totalDistance - it->distanceTo,
             .announceDistance = std::max(announceThreshold(it->roadType).level1, announceThreshold(road).level1)});
        if (it->segment >= progress.segment) count++;
    }
    return ret;
}

QString Navigation::statusName(NavigationStatus st) {
    switch (st) {
        case NavigationStatus::Invalid:
            return QStringLiteral("Invalid");
        case NavigationStatus::NoRoute:
            return QStringLiteral("No Route");
        case NavigationStatus::NoDestination:
            return QStringLiteral("No Destination");
        case NavigationStatus::PositionWait:
            return QStringLiteral("Position Wait");
        case NavigationStatus::Calculating:
            return QStringLiteral("Calculating");
        case NavigationStatus::Recalculating:
            return QStringLiteral("Recalculating");
        case NavigationStatus::Routing:
            return QStringLiteral("Routing");
    }
    return QStringLiteral("Unknown");
}

QString Navigation::formatDistance(int meters, bool imperial) {
    if (meters < 0) meters = 0;
    if (imperial) {
        const double miles = meters / kMetersPerMile;
        if (miles >= 10.0) return tr("%1 miles").arg(qRound(miles));
        if (miles >= 0.25) return tr("%1 miles").arg(QString::number(miles, 'f', 1));
        const int feet = qRound(meters * kFeetPerMeter / 10.0) * 10;
        return tr("%1 feet").arg(std::max(feet, 10));
    }
    if (meters >= 10000) return tr("%1 km").arg(qRound(meters / 1000.0));
    if (meters >= 1000) return tr("%1 km").arg(QString::number(meters / 1000.0, 'f', 1));
    int rounded = meters;
    if (meters >= 300)
        rounded = qRound(meters / 50.0) * 50;
    else if (meters >= 50)
        rounded = qRound(meters / 10.0) * 10;
    else if (meters >= 10)
        rounded = qRound(meters / 5.0) * 5;
    return tr("%1 meters").arg(rounded);
}

QString Navigation::iconIdFor(ManeuverAction action, int roundaboutTurn, bool roundaboutLeft) {
    switch (action) {
        case ManeuverAction::Straight:
            return QStringLiteral("nav_straight");
        case ManeuverAction::SlightLeft:
            return QStringLiteral("nav_left_1");
        case ManeuverAction::Left:
            return QStringLiteral("nav_left_2");
        case ManeuverAction::SharpLeft:
            return QStringLiteral("nav_left_3");
        case ManeuverAction::SlightRight:
            return QStringLiteral("nav_right_1");
        case ManeuverAction::Right:
            return QStringLiteral("nav_right_2");
        case ManeuverAction::SharpRight:
            return QStringLiteral("nav_right_3");
        case ManeuverAction::KeepLeft:
            return QStringLiteral("nav_keep_left");
        case ManeuverAction::KeepRight:
            return QStringLiteral("nav_keep_right");
        case ManeuverAction::ExitLeft:
            return QStringLiteral("nav_exit_left");
        case ManeuverAction::ExitRight:
            return QStringLiteral("nav_exit_right");
        case ManeuverAction::MergeLeft:
            return QStringLiteral("nav_merge_left");
        case ManeuverAction::MergeRight:
            return QStringLiteral("nav_merge_right");
        case ManeuverAction::UTurnLeft:
            return QStringLiteral("nav_turnaround_left");
        case ManeuverAction::UTurnRight:
            return QStringLiteral("nav_turnaround_right");
        case ManeuverAction::RoundaboutExit: {
            /* From sharply back at the first exit (1) over straight on (4) to once around it (8), in steps of 45
             * degrees. The ones for right-hand traffic are the mirror image. */
            const int n = std::clamp(qRound((roundaboutLeft ? roundaboutTurn : -roundaboutTurn) / 45.0) + 4, 1, 8);
            return QStringLiteral("nav_roundabout_%1%2").arg(roundaboutLeft ? 'l' : 'r').arg(n);
        }
        case ManeuverAction::Waypoint:
        case ManeuverAction::Arrive:
            return QStringLiteral("nav_destination");
        case ManeuverAction::None:
            return {};
    }
    return {};
}

QString Navigation::ordinalText(int n) const {
    switch (n) {
        case 1:
            return tr("first");
        case 2:
            return tr("second");
        case 3:
            return tr("third");
        case 4:
            return tr("fourth");
        case 5:
            return tr("fifth");
        case 6:
            return tr("sixth");
        case 7:
            return tr("seventh");
        case 8:
            return tr("eighth");
        default:
            return tr("%1th").arg(n);
    }
}

QString Navigation::actionPhrase(const Maneuver &m, bool imperial) const {
    /* otherwise he would look for it beside the street */
    const bool isAway = m.distanceToPlace > kFarFromStreet;
    switch (m.action) {
        case ManeuverAction::Straight:
            return tr("Continue straight");
        case ManeuverAction::SlightLeft:
            return tr("Turn slightly left");
        case ManeuverAction::Left:
            return tr("Turn left");
        case ManeuverAction::SharpLeft:
            return tr("Turn sharply left");
        case ManeuverAction::SlightRight:
            return tr("Turn slightly right");
        case ManeuverAction::Right:
            return tr("Turn right");
        case ManeuverAction::SharpRight:
            return tr("Turn sharply right");
        case ManeuverAction::KeepLeft:
            return tr("Keep left");
        case ManeuverAction::KeepRight:
            return tr("Keep right");
        case ManeuverAction::ExitLeft:
            return tr("Take the exit on the left");
        case ManeuverAction::ExitRight:
            return tr("Take the exit on the right");
        case ManeuverAction::MergeLeft:
            return tr("Merge left");
        case ManeuverAction::MergeRight:
            return tr("Merge right");
        case ManeuverAction::UTurnLeft:
        case ManeuverAction::UTurnRight:
            return tr("Make a U-turn");
        case ManeuverAction::RoundaboutExit:
            return tr("Enter the roundabout and take the %1 exit").arg(ordinalText(std::max(m.exitNumber, 1)));
        case ManeuverAction::Waypoint:
            if (isAway)
                return tr("The route passes %1 from your waypoint").arg(formatDistance(m.distanceToPlace, imperial));
            return tr("You have reached your waypoint");
        case ManeuverAction::Arrive:
            if (isAway)
                return tr("The route ends %1 from your destination").arg(formatDistance(m.distanceToPlace, imperial));
            return tr("You have reached your destination");
        case ManeuverAction::None:
            return {};
    }
    return {};
}

void Navigation::formatTexts(Maneuver &m, int announceBand, bool imperial) const {
    const QString base = actionPhrase(m, imperial);
    const QString target = formatStreetTarget(m.streetName, m.streetNameSystematic);
    m.shortText = base;

    QString withTarget = base;
    if (m.action != ManeuverAction::Arrive && m.action != ManeuverAction::Waypoint) {
        if (!target.isEmpty())
            withTarget = tr("%1 onto %2").arg(base, target);
        else if (!m.destination.isEmpty())
            withTarget = tr("%1 towards %2").arg(base, m.destination);
    }

    if (m.distance <= 0 || announceBand == 0) {
        m.longText = withTarget;
        m.spokenText = withTarget;
    }
    else {
        const QString distStr = formatDistance(m.distance, imperial);
        m.longText = tr("In %1, %2").arg(distStr, withTarget.left(1).toLower() + withTarget.mid(1));
        m.spokenText = m.longText;
    }
}

Maneuver Navigation::present(const RouteManeuver &maneuver, const Place &place, bool isNext) const {
    Maneuver ret{maneuver};
    ret.distance = maneuver.distanceTo - (place.route->totalDistance - place.progress.remainingDistance);
    ret.duration = maneuver.durationTo - (place.route->totalTime - place.progress.remainingTime);
    ret.iconId = iconIdFor(ret.action, ret.roundaboutTurn, ret.roundaboutLeft);
    ret.announceAt = announceThreshold(ret.roadType);

    int band = 3;
    if (ret.distance <= ret.announceAt.level0)
        band = 0;
    else if (ret.distance <= ret.announceAt.level1)
        band = 1;
    else if (ret.distance <= ret.announceAt.level2)
        band = 2;
    if (isNext && band <= 2) ret.announceLevel = band;
    /* "now" is only for the next one, but nobody has to wait for the arrival then */
    formatTexts(ret, isNext || ret.action == ManeuverAction::Arrive ? band : 1, place.imperial);
    return ret;
}

void Navigation::setRoute(const std::shared_ptr<const RouteResult> &route) {
    bool changed, isElsewhere;
    {
        std::lock_guard lock(m_mutex);
        isElsewhere = !m_place.route || m_place.route->waypoints != route->waypoints;
        const auto isEmpty = [](const auto &r) { return !r || r->maneuvers.empty(); };
        changed = !isEmpty(m_place.route) || !isEmpty(route);
        m_place.route = route;
        m_place.progress = route->start();
    }
    /* as long as the vehicle hasn't got to the route, the next one often has the same maneuvers */
    if (isElsewhere || m_wasOnRoute) {
        m_lastAnnounced = {};
        m_beginningIsKnown = false;
    }
    m_routeIsNew = true;
    m_wasOnRoute = false;
    if (changed) emit maneuversChanged();
}

void Navigation::updateProgress(const RouteProgress &progress) {
    {
        std::lock_guard lock(m_mutex);
        if (!m_place.route || m_place.route->number != progress.route) return;
        m_place.progress = progress;
    }
    const std::optional<Maneuver> next = nextManeuver();
    m_wasOnRoute |= progress.onRoute;
    if (next && (m_wasOnRoute || !announceBeginning())) announce(*next, std::exchange(m_routeIsNew, false));
    setStatus(NavigationStatus::Routing);
    if (next) emit nextManeuverChanged(*next);
}

/**
 * @brief Tell the driver how far the vehicle is from the route, but not again for each new one
 * @return `false` if it begins close to the vehicle
 */
bool Navigation::announceBeginning() {
    const auto [route, imperial] = [this] {
        std::lock_guard lock(m_mutex);
        return std::pair(m_place.route, m_place.imperial);
    }();
    const int distance = static_cast<int>(map_distance(route->pro, route->startPos, route->start().position));
    if (distance <= kFarFromStreet) return false;
    /* its first maneuver is announced when the vehicle is there, also if that was already done from a closer place */
    m_lastAnnounced = {};
    if (!std::exchange(m_beginningIsKnown, true))
        emit announceRequested(tr("The route begins %1 from here").arg(formatDistance(distance, imperial)));
    return true;
}

void Navigation::announce(const Maneuver &next, bool isNewRoute) {
    const bool isNear = next.announceLevel >= 0;
    const bool sameManeuver =
        m_lastAnnounced.valid && m_lastAnnounced.position == next.position && m_lastAnnounced.action == next.action;

    bool shouldAnnounce = false;
    if (isNear) {
        if (!sameManeuver || next.announceLevel < m_lastAnnounced.level) shouldAnnounce = true;
    }
    else if (isNewRoute && !sameManeuver) {
        // Initial far-away route start announcement once
        shouldAnnounce = true;
    }

    if (shouldAnnounce) {
        m_lastAnnounced = {true, next.position, next.action, isNear ? next.announceLevel : 3};
        if (!next.spokenText.isEmpty()) emit announceRequested(next.spokenText);
    }
}
