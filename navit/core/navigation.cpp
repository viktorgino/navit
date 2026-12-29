#include "core/navigation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <unordered_map>
#include <utility>

#include "config_loader_navit.h"
#include "core/driver_alerts.h"
#include "core/geometry.h"
#include "core/logging.h"
#include "core/route_lanes.h"

namespace {

using Seconds = std::chrono::duration<double>;

/** Between the end of the prompt with this level and the next one, or what the driver has to do. An early prompt just
 * before the one that is near would only say the same. */
constexpr std::array<double, 4> kPause{1, 1, 5, 5};
/** The positions arrive once per second, so a prompt may begin this much too late */
constexpr double kPositionDelay = 1;
/** Of a vehicle that has to be somewhere, in m/s² */
constexpr double kAcceleration = 1;
/** What a distance adds to a prompt, "In 500 meters," */
constexpr double kDistanceDuration = 2;

double duration(const QString &text) { return Seconds(PromptBuilder::duration(text)).count(); }

bool isPlace(const RouteManeuver &maneuver) {
    return maneuver.action == ManeuverAction::Waypoint || maneuver.action == ManeuverAction::Arrive;
}

/** In meters. Who is so much further away from a place than before has made a detour, and comes back to it. */
constexpr int kDetour = 50;

/** In meters. A lane that is at least so long isn't only there for an exit. */
constexpr int kLongLane = 400;

/** Whether a road has lanes that nobody can change in the last moment */
bool isBigRoad(ItemType type) {
    return type == type_highway_land || type == type_highway_city || type == type_street_n_lanes;
}

/** In meters. If a turn follows within this distance after a junction, the lanes there could be taken for the ones of
 * the turn. It is more if the driver is told about the turn even earlier. */
constexpr int kSameGlance = 1000;

/** Whether something is at the same place on another version of a map */
bool isSamePlace(projection pro, Point2i a, Point2i b) { return map_distance(pro, a, b) < 50; }

/** @return Where the route leaves the roundabout that has a segment, nothing if it isn't in one or ends there */
std::optional<Point2i> find_exit(const RouteResult &route, std::size_t segment) {
    if (segment >= route.segments.size() || !route.segments[segment].isRoundabout()) return std::nullopt;
    const auto exit = std::ranges::find_if_not(
        route.segments.begin() + static_cast<std::ptrdiff_t>(segment), route.segments.end(),
        &RouteSegment::isRoundabout);
    if (exit == route.segments.end() || exit->coords.empty()) return std::nullopt;
    return exit->coords.front();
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
    /* also a wide street in a town, the speed decides whether it is much earlier */
    addGroup({type_street_n_lanes}, {100, 500, 1000});
    addGroup({type_highway_land}, {300, 1000, 2000});
    addGroup({type_cycleway, type_track_paved, type_track_gravelled}, {30, 100, 200});
    addGroup({type_street_pedestrian, type_footway}, {15, 50, 100});
    addGroup(
        {type_path, type_track_ground, type_bridleway, type_hiking, type_hiking_mountain, type_track_unpaved,
         type_track_grass},
        {20, 75, 150});
    addGroup({type_steps}, {10, 30, 50});
    addGroup({type_roundabout}, {25, 100, 200});
    addGroup({type_ferry}, {50, 200, 500});
}

void Navigation::loadConfig(const NavitNavigationConfig &config) {
    setAnnounceTimes(config.getAnnounceTimes());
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

/** The distances for streets are meant for cars. Who is slower would be told much too early there. */
AnnounceThreshold Navigation::distancesOf(ItemType road, ItemType slowWays) const {
    const AnnounceThreshold ret = announceThreshold(road);
    if (slowWays == type_none) return ret;
    const AnnounceThreshold slow = announceThreshold(slowWays);
    return {std::min(ret.level0, slow.level0), std::min(ret.level1, slow.level1), std::min(ret.level2, slow.level2)};
}

/**
 * The vehicle brakes before most maneuvers, so the speed falls slowly here. It would be too late if it did the same
 * when the vehicle gets faster. The speed in the middle of the last three is used, a single wrong one doesn't matter
 * then.
 */
void Navigation::setSpeed(double speed, Time now) {
    constexpr Time maxPause{5000};
    constexpr double fallTime = 4; /* in seconds */

    speed = speed > 0 && speed < 1000 ? speed / 3.6 : 0;
    const Time elapsed = now - std::exchange(m_now, now);
    if (elapsed < Time(0) || elapsed > maxPause)
        m_speeds.fill(speed);
    else
        m_speeds = {m_speeds[1], m_speeds[2], speed};
    std::array sorted = m_speeds;
    std::ranges::sort(sorted);
    m_speed = std::max(sorted[1], m_speed * std::exp(-std::max(Seconds(elapsed).count(), 0.) / fallTime));
    if (m_speed < 0.1) m_speed = 0;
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
            /* the last one is still used if there is none on new maps */
            if (!m_router || !m_router->hasPath()) reset();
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
    m_told.reset();
    m_toldSecond.reset();
    m_beginningIsKnown = false;
    m_expected.reset();
    m_knownExit.reset();
    m_lanesAt.reset();
    m_next = {};
    m_ahead.reset();
    {
        std::lock_guard lock(m_mutex);
        m_notice.clear();
        m_place.route.reset();
        m_place.announceAt.reset();
        m_place.lanes = nullptr;
    }
    discardPrompts(false);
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

std::optional<Maneuver> Navigation::secondManeuver() const {
    if (!m_next.second) return std::nullopt;
    const QList<Maneuver> next = maneuvers(2);
    /* there may be another route already */
    if (next.size() < 2 || next.last().segment != m_next.second->segment ||
        next.last().position != m_next.second->position)
        return std::nullopt;
    return next.last();
}

std::optional<Maneuver> Navigation::nextManeuver() const {
    const QList<Maneuver> next = maneuvers(1);
    return next.isEmpty() ? std::nullopt : std::make_optional(next.first());
}

QString Navigation::routeNotice() const {
    std::lock_guard lock(m_mutex);
    return m_notice;
}

Lanes Navigation::lanes() const {
    std::lock_guard lock(m_mutex);
    return m_place.lanes ? m_place.lanes->lanes : Lanes();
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

Maneuver Navigation::present(const RouteManeuver &maneuver, const Place &place, bool isNext) const {
    Maneuver ret{maneuver};
    ret.distance = maneuver.distanceTo - (place.route->totalDistance - place.progress.remainingDistance);
    ret.duration = maneuver.durationTo - (place.route->totalTime - place.progress.remainingTime);
    ret.iconId = iconIdFor(ret.action, ret.roundaboutTurn, ret.roundaboutLeft);
    ret.announceAt = isNext && place.announceAt ? *place.announceAt : distancesOf(ret.roadType, place.slowWays);

    int band = 3;
    if (ret.distance <= ret.announceAt.level0)
        band = 0;
    else if (ret.distance <= ret.announceAt.level1)
        band = 1;
    else if (ret.distance <= ret.announceAt.level2)
        band = 2;
    if (isNext && band <= 2) ret.announceLevel = band;
    /* "now" is only for the next one, but nobody has to wait for the arrival then */
    const bool isNow = band == 0 && (isNext || ret.action == ManeuverAction::Arrive);
    const int distance = isNow ? 0 : ret.distance;
    ret.shortText = m_prompts.shownAction(ret, place.imperial);
    ret.longText = m_prompts.shown(ret, distance, place.imperial);
    ret.spokenText = m_prompts.spoken(ret, distance, place.imperial).text();
    return ret;
}

void Navigation::setRoute(const std::shared_ptr<const RouteResult> &route) {
    /* a ferry isn't driven by the vehicle */
    int fastest = 0;
    if (const VehicleProfile *profile = m_router ? m_router->profile() : nullptr) {
        for (const auto &[type, road] : profile->roads) {
            if (type != type_ferry) fastest = std::max(fastest, road.speed);
        }
    }
    m_fastest = fastest / 3.6;

    QString notice;
    bool changed, isElsewhere;
    const Place last = [this] {
        std::lock_guard lock(m_mutex);
        return m_place;
    }();
    {
        std::lock_guard lock(m_mutex);
        isElsewhere = !m_place.route || m_place.route->waypoints != route->waypoints;
        const auto isEmpty = [](const auto &r) { return !r || r->maneuvers.empty(); };
        changed = !isEmpty(m_place.route) || !isEmpty(route);
        if (route->closedAhead && m_noticeRoute != route->number) {
            m_noticeRoute = route->number;
            notice = route->closedAhead->changeText(!route->activeClosure());
        }
        m_notice = notice;
        m_place.route = route;
        m_place.progress = route->start();
        m_place.announceAt.reset();
        m_place.lanes = nullptr;
        m_place.slowWays = fastest <= 0 || fastest > 25 ? type_none : fastest > 10 ? type_cycleway : type_footway;
    }
    /* Another route to the same place often has the same next maneuver, for example if there is a traffic jam. The
     * driver knows it already. */
    if (isElsewhere) {
        m_told.reset();
        m_toldSecond.reset();
        m_lanesAt.reset();
    }
    if (!isElsewhere && last.route->maps != route->maps) {
        keepPrompts(*last.route, last.progress, *route);
    }
    else {
        m_expected.reset();
        m_knownExit.reset();
    }
    if (isElsewhere || m_wasOnRoute) m_beginningIsKnown = false;
    m_tellAnyway = true;
    m_wasOnRoute = false;
    m_next = {};
    keepPlaceAhead(*route, isElsewhere);
    discardPrompts(!isElsewhere);
    if (changed) emit maneuversChanged();
    if (!notice.isEmpty()) say(notice);
}

/**
 * @brief Remember what the driver knows although there are other maps
 *
 * The user interface or a download has changed them, so there is no reason to say anything if the way is the same. On
 * another version of a map the places can be slightly different.
 */
void Navigation::keepPrompts(const RouteResult &last, const RouteProgress &progress, const RouteResult &route) {
    const auto findAgain = [&route](Point2i position, ManeuverAction action) -> const RouteManeuver * {
        const RouteManeuver *ret = nullptr;
        double best = 0;
        for (const RouteManeuver &maneuver : route.maneuvers) {
            if (maneuver.action != action || !isSamePlace(route.pro, position, maneuver.position)) continue;
            const double distance = map_distance(route.pro, position, maneuver.position);
            if (ret && distance >= best) continue;
            ret = &maneuver;
            best = distance;
        }
        return ret;
    };
    if (last.pro != route.pro) return;

    /* otherwise there was no position since the last time */
    if (m_next.maneuver) {
        m_knownExit = isLeavingRoundabout(m_next, progress) ? find_exit(last, progress.segment) : std::nullopt;
        m_expected.reset();
        const RouteManeuver *next =
            m_tellAnyway ? nullptr : findAgain(m_next.maneuver->position, m_next.maneuver->action);
        if (next) m_expected = {.position = next->position, .action = next->action};
    }
    for (std::optional<Told> *told : {&m_told, &m_toldSecond, &m_ahead}) {
        if (!*told) continue;
        if (const RouteManeuver *maneuver = findAgain((*told)->position, (*told)->action))
            (*told)->position = maneuver->position;
    }
}

void Navigation::updateProgress(const RouteProgress &progress) {
    Place place;
    {
        std::lock_guard lock(m_mutex);
        if (!m_place.route || m_place.route->number != progress.route) return;
        m_place.progress = progress;
        place = m_place;
    }
    std::optional<Maneuver> maneuver;
    const int driven = place.route->totalDistance - progress.remainingDistance;
    bool isEnd = false;
    if (const Next next = findNext(place); next.maneuver) {
        const int distance = next.maneuver->distanceTo - driven;
        /* The program ends the route or the leg as soon as the vehicle is near enough to its place, and there is no
         * other position then. A place behind it isn't reached yet. */
        isEnd = isPlace(*next.maneuver) && place.route->segments[next.maneuver->segment].legIndex == 0 && m_router &&
                m_router->destinationReached();
        /* the driver wants to know that he is right after a turn if nothing happens for a long time */
        if (next.route == m_next.route && next.maneuver != m_next.maneuver) m_tellAnyway = distance >= longWay;
        if (m_expected && m_expected->isAbout(*next.maneuver)) m_tellAnyway = false;
        m_expected.reset();
        m_next = next;
        place.announceAt = announceAt(next, place);
        if (isEnd) place.announceAt->level0 = std::max(place.announceAt->level0, distance);
        {
            std::lock_guard lock(m_mutex);
            m_place.announceAt = place.announceAt;
        }
        maneuver = present(*next.maneuver, place, true);
    }
    place.lanes = findLanes(place);
    {
        std::lock_guard lock(m_mutex);
        m_place.lanes = place.lanes;
    }
    if (maneuver) tellPlaceAhead(*maneuver);
    m_wasOnRoute |= progress.onRoute;
    if (maneuver && !isLeavingRoundabout(m_next, progress) && (isEnd || !isTurning(m_next, driven)) &&
        (m_wasOnRoute || !announceBeginning()))
        announce(*maneuver, place, isEnd);
    if (maneuver && !isEnd) announceLanes(*maneuver, place);
    expectPrompts(maneuver && !isEnd ? expectedPrompts(*maneuver, place) : QStringList());
    setStatus(NavigationStatus::Routing);
    if (maneuver) emit nextManeuverChanged(*maneuver);
}

/** @brief Find the next maneuver, and whether another one has to be told together with it */
Navigation::Next Navigation::findNext(const Place &place) const {
    const std::vector<const RouteManeuver *> ahead = place.route->maneuversAhead(place.progress, 2);
    if (ahead.empty()) return {};
    const RouteManeuver &first = *ahead.front();
    const RouteManeuver *second = ahead.size() > 1 ? ahead[1] : nullptr;
    if (m_next.route == place.route && m_next.maneuver == &first) return m_next;

    Next ret{.route = place.route, .maneuver = &first};
    ret.now = ret.withSecond = duration(m_prompts.spoken(first, 0, place.imperial).text());
    if (!second || isPlace(first) || !m_prompts.canFollow(*second) || PromptBuilder::isAway(*second)) return ret;

    /* The profiles have low speeds for small streets and ramps, so that they are avoided. Cars are faster there. */
    const int meters = second->distanceTo - first.distanceTo - first.lengthInside;
    const double usual = (first.nextRoadType == type_ramp ? 60 : 30) / 3.6;
    const double slowest = m_fastest > 0 ? std::min(m_fastest, usual) : usual;
    const double seconds =
        std::min((second->durationTo - first.durationTo - first.durationInside) / 10., meters / slowest);
    if (meters <= maxCombined && seconds <= m_times.combine && m_times.combine > 0) {
        ret.second = second;
        ret.withSecond = duration(m_prompts.spoken(first, 0, place.imperial, second).text());
    }
    return ret;
}

/** @brief Get the distance of the last prompt, the ones before it have to be finished there */
int Navigation::lastPromptAt(const RouteManeuver &maneuver, const AnnounceThreshold &distances) const {
    /* the route ends there, see updateProgress() */
    return isPlace(maneuver) && m_router ? std::max(distances.level0, m_router->destinationDistance())
                                         : distances.level0;
}

/** @brief Get the distances at which the next maneuver is announced at the current speed */
AnnounceThreshold Navigation::announceAt(const Next &next, const Place &place) const {
    AnnounceThreshold ret = distancesOf(next.maneuver->roadType, place.slowWays);
    const auto way = [this](double seconds) { return qRound(m_speed * seconds); };
    /* Each one is finished before the next one begins, and the last one before the driver has to do something. That is
     * also so if the distances of the settings are close together. */
    const double now = next.now + kPositionDelay + kPause[0];
    const double near = kDistanceDuration + next.withSecond + kPositionDelay + kPause[1];
    const double early = kDistanceDuration + next.now + kPositionDelay + kPause[2];
    if (m_times.level0 > 0) ret.level0 = std::max(ret.level0, way(std::max(m_times.level0, now)));
    const int last = lastPromptAt(*next.maneuver, ret);
    if (m_times.level1 > 0) ret.level1 = std::max({ret.level1, way(m_times.level1), last + way(near)});
    if (m_times.level2 > 0)
        ret.level2 = std::max({ret.level2, way(m_times.level2), std::max(last, ret.level1) + way(early)});
    return ret;
}

/** @return The lanes that the driver should see now, `nullptr` if there are none */
const RouteLanes *Navigation::findLanes(const Place &place) {
    if (!place.progress.onRoute) return nullptr;
    const RouteResult &route = *place.route;
    const auto next = std::ranges::lower_bound(route.lanes, place.progress.segment, {}, &RouteLanes::segment);
    if (next == route.lanes.end()) return nullptr;
    /* Below the instruction for a turn everybody would take them for its lanes. They come when it is done. */
    if (m_next.maneuver && m_next.maneuver->segment < next->segment) return nullptr;
    const RouteSegment &last = route.segments[next->segment];
    if (last.coords.empty()) return nullptr;
    const Point2i junction = last.coords.back();
    const int end = last.distanceTo + last.length;
    if (next->isPassed && m_next.maneuver && place.announceAt &&
        m_next.maneuver->distanceTo - end <= std::max(kSameGlance, place.announceAt->level2) &&
        is_side_wrong(next->lanes, side_of(*m_next.maneuver)))
        return nullptr;
    const int distance = end - (route.totalDistance - place.progress.remainingDistance);
    if (m_lanesAt && distance <= m_lanesAt->distance + kDetour &&
        isSamePlace(route.pro, m_lanesAt->junction, junction)) {
        m_lanesAt->distance = std::min(m_lanesAt->distance, distance);
    }
    else {
        int near = std::max(distancesOf(last.item.type, place.slowWays).level1, qRound(m_speed * m_times.level1));
        /* they come together with the prompt for the same place */
        if (m_next.maneuver && m_next.maneuver->segment == next->segment && place.announceAt)
            near = std::max(near, place.announceAt->level1);
        if (distance > near) return nullptr;
        m_lanesAt = {.junction = junction, .distance = distance};
    }
    return &*next;
}

/**
 * @brief Whether the vehicle is in a roundabout, and the driver knows which exit to take
 *
 * It isn't a turn of its own then. What comes after the exit isn't told yet, because it would be taken for the exit.
 */
bool Navigation::isLeavingRoundabout(const Next &next, const RouteProgress &progress) const {
    const RouteSegment &segment = next.route->segments[progress.segment];
    if (!segment.isRoundabout()) return false;
    if (m_knownExit) {
        const std::optional<Point2i> exit = find_exit(*next.route, progress.segment);
        if (exit && isSamePlace(next.route->pro, *exit, *m_knownExit)) return true;
    }
    if (!m_told || next.maneuver == next.route->maneuvers.data()) return false;
    /* the way ends inside of it, there is no exit */
    if (isPlace(*next.maneuver) && next.route->segments[next.maneuver->segment].isRoundabout()) return false;
    const RouteManeuver &entry = *std::prev(next.maneuver);
    return entry.action == ManeuverAction::RoundaboutExit && m_told->isAbout(entry);
}

/**
 * @brief Whether the vehicle is on the link between two carriageways, and the driver knows how to turn there
 *
 * The next bend belongs to the same turn then, and what comes after it would be taken for this bend.
 */
bool Navigation::isTurning(const Next &next, int driven) const {
    if (!m_told) return false;
    const RouteManeuver *turn = next.maneuver, *const begin = next.route->maneuvers.data();
    do {
        if (turn == begin) return false;
        turn--;
    } while (turn->firstSegment > 0);
    if (turn->action == ManeuverAction::RoundaboutExit || !m_told->isAbout(*turn)) return false;
    /* the last bend is also a part of the turn where the link ends, and there the position often waits for the next
     * street */
    return next.maneuver->firstSegment > 0 || driven < turn->distanceTo + turn->lengthInside;
}

void Navigation::say(const QString &text, const PromptInfo &info) {
    if (text.isEmpty()) return;
    /* the most urgent ones don't wait for the end of the last one */
    const Time begin = info.urgency == PromptUrgency::Now ? m_now : std::max(m_speakingUntil, m_now);
    m_speakingUntil = begin + PromptBuilder::duration(text);
    m_lastInfo = info;
    emit announceRequested(text, info);
}

/** @brief If another route has the same next maneuver, nobody would tell the driver about it again */
void Navigation::keepPlaceAhead(const RouteResult &route, bool isElsewhere) {
    if (!m_ahead) return;
    const std::vector<const RouteManeuver *> ahead = route.maneuversAhead(route.start(), 1);
    if (isElsewhere || ahead.empty() || !m_ahead->isAbout(*ahead.front())) m_ahead.reset();
}

/** @brief The prompts until now belong to the last route, except the ones for #m_ahead */
void Navigation::discardPrompts(bool isSameTrip) {
    const bool goesOn = m_lastInfo.isArrival || (isSameTrip && m_lastInfo.isAboutTrip);
    if (!m_ahead && !goesOn) m_speakingUntil = m_now;
    /* The voice is cut off, and the lanes can be other ones now. They are told again if they are still of interest. */
    if (m_lanesAt && m_now < m_lanesAt->toldUntil) m_lanesAt->isTold = false;
    expectPrompts({});
    emit promptsOutdated(m_ahead ? m_ahead->number : 0, isSameTrip);
}

/** @brief Tell who speaks which prompts are still of use */
void Navigation::tellPlaceAhead(const Maneuver &next) {
    if (!m_ahead || !m_ahead->isAbout(next))
        m_ahead = {.position = next.position, .action = next.action, .number = ++m_places};
    emit placeAhead(m_ahead->number, timeTo(next.distance));
}

PromptInfo::Time Navigation::timeTo(int distance) const {
    return m_speed > 0 ? PromptInfo::Time(std::llround(1000 * std::max(distance, 0) / m_speed)) : PromptInfo::unlimited;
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
    if (distance <= PromptBuilder::farFromStreet) return false;
    /* its first maneuver is announced when the vehicle is there, also if that was already done from a closer place */
    m_told.reset();
    m_toldSecond.reset();
    if (!std::exchange(m_beginningIsKnown, true))
        say(m_prompts.spokenBeginning(distance, imperial).text(), {.isAboutTrip = true});
    return true;
}

/**
 * @brief Tell the driver about the next maneuver if it is time for it
 * @param isEnd The route ends now, so there is no other chance to say it
 */
void Navigation::announce(const Maneuver &next, const Place &place, bool isEnd) {
    const bool imperial = place.imperial;
    if (m_toldSecond && m_toldSecond->isAbout(next)) {
        m_told = {.position = next.position, .action = next.action, .level = 1, .distance = next.distance};
        m_toldSecond.reset();
    }
    /* somebody who comes back to it after a detour wants to hear it again */
    const bool isTold = m_told && m_told->isAbout(next) && next.distance <= m_told->distance + kDetour;
    if (isTold) m_tellAnyway = false;
    int level = next.announceLevel >= 0 ? next.announceLevel : 3;
    if ((level == 3 && !m_tellAnyway) || (isTold && level >= m_told->level)) return;

    const std::array distances{lastPromptAt(next, next.announceAt), next.announceAt.level1, next.announceAt.level2};
    /* without the time for a level, it is told at its distance in any case */
    const std::array times{m_times.level0, m_times.level1, m_times.level2, m_times.level2};
    const double silence = Seconds(m_now - m_speakingUntil).count();
    const RouteManeuver *second = nullptr;
    QString text = next.spokenText;
    if (level > 0) {
        /* if the next level comes at once and would say the same, this one replaces it */
        while (level > 1 && isSoon(next, distances[level - 1], times[level] > 0, imperial)) level--;
        /* the driver has heard exactly this, for example before he drove off */
        if (isTold && m_told->text == text) {
            m_told->level = level;
            m_told->distance = next.distance;
            return;
        }
        if (times[level] > 0 && m_speed > 0) {
            /* a vehicle that has got faster since the last one */
            if (isTold && silence < kPause[m_told->level]) return;
            /* the next one begins before the end of this one, and says the same */
            if (!isInTime(text, next.distance - distances[level - 1], m_speed, kPause[level])) return;
        }
        const QString both = level != 1      ? QString()
                             : m_next.second ? m_prompts.spoken(next, next.distance, imperial, m_next.second).text()
                                             : withLanes(next, place);
        if (!both.isEmpty()) {
            /* the vehicle often gets faster after the last maneuver */
            const double speed = std::max(m_speed, std::min(m_speed + kAcceleration * duration(both), startSpeed()));
            if (isInTime(both, next.distance - distances[0], speed, kPause[1])) {
                second = m_next.second;
                text = both;
            }
        }
        /* wait for the end of the last one, the distance is the right one then */
        if (m_speed > 0 && silence < 0) return;
    }
    else {
        /* it was just told, and twice the same would take too long */
        const bool isKnown =
            isTold && m_next.second && m_toldSecond && m_toldSecond->isAbout(*m_next.second) && silence < kPause[1];
        if (m_next.second && !isKnown) {
            second = m_next.second;
            text = m_prompts.spoken(next, 0, imperial, second).text();
        }
        if (m_speed > 0 && silence < 0 && !isEnd) {
            const double left = next.distance / m_speed;
            if (duration(text) - silence < left) return;
            /* the driver was told together with the last one, and would hear it behind the place now */
            if (isTold && -silence >= left) return;
        }
        if (isKnown) second = m_next.second;
    }

    m_told = {
        .position = next.position,
        .action = next.action,
        .level = level,
        .distance = next.distance,
        .text = next.spokenText};
    m_toldSecond.reset();
    if (second) m_toldSecond = {.position = second->position, .action = second->action};
    m_tellAnyway = false;
    constexpr std::array urgencies{PromptUrgency::Now, PromptUrgency::Near, PromptUrgency::Early, PromptUrgency::Early};
    const bool isArrival = level == 0 && isPlace(next);
    say(text, {
                  .urgency = urgencies[level],
                  .place = m_ahead ? m_ahead->number : 0,
                  .timeLeft = isArrival ? PromptInfo::unlimited : timeTo(next.distance),
                  .isArrival = isArrival,
              });
}

void Navigation::expectPrompts(const QStringList &texts) {
    if (m_expectedPrompts == texts) return;
    m_expectedPrompts = texts;
    emit promptsExpected(texts);
}

/** @brief Guess what the voice will say in the next seconds, see announce() */
QStringList Navigation::expectedPrompts(const Maneuver &next, Place place) const {
    constexpr double ahead = 10; /* in seconds */
    /* the next position can be anywhere within this way behind the place where a prompt is due */
    const double step = m_speed * kPositionDelay;
    if (step <= 0) return {};
    QStringList ret;
    const auto add = [&](const QString &text) {
        if (!text.isEmpty() && !ret.contains(text)) ret << text;
    };
    const auto text = [&](const RouteManeuver &maneuver, int distance, const RouteManeuver *second = nullptr) {
        return m_prompts.spoken(maneuver, distance, place.imperial, second).text();
    };
    const auto isSoonAt = [&](int distance) { return next.distance - distance <= m_speed * ahead; };

    /* findLanes() only shows them later */
    const std::vector<RouteLanes> &lanes = place.route->lanes;
    const auto known = std::ranges::find_if(
        std::ranges::lower_bound(lanes, place.progress.segment, {}, &RouteLanes::segment), lanes.end(),
        [](const RouteLanes &l) { return !l.isPassed; });
    place.lanes = known != lanes.end() && known->segment <= next.segment ? &*known : nullptr;

    const std::array distances{lastPromptAt(next, next.announceAt), next.announceAt.level1, next.announceAt.level2};
    for (int level = m_told && m_told->isAbout(next) ? std::min(m_told->level, 3) - 1 : 2; level > 0; level--) {
        const int due = distances[level];
        if (next.distance <= due || !isSoonAt(due)) continue;
        for (const double late : {0.5, 0., 1.}) {
            Maneuver then = next;
            then.distance = static_cast<int>(due - late * step);
            if (level == 1) add(m_next.second ? text(next, then.distance, m_next.second) : withLanes(then, place));
            add(text(next, then.distance));
        }
    }
    if (!isSoonAt(distances[0])) return ret;
    if (m_next.second) add(text(next, 0, m_next.second));
    add(text(next, 0));
    /* what comes right behind the maneuver */
    const std::vector<const RouteManeuver *> both = place.route->maneuversAhead(place.progress, 2);
    if (both.size() < 2 || m_next.second || !isSoonAt(0)) return ret;
    const int way = both[1]->distanceTo - next.distanceTo - next.lengthInside;
    if (way < longWay && way > distancesOf(both[1]->roadType, place.slowWays).level2) return ret;
    for (const double late : {0.5, 1.5}) add(text(*both[1], std::max(static_cast<int>(way - late * step), 1)));
    return ret;
}

/**
 * @brief Add the right lanes to the prompt for the next maneuver
 * @return Empty if they aren't known, or if everybody would take them anyway
 */
QString Navigation::withLanes(const Maneuver &next, const Place &place) const {
    if (!place.lanes || place.lanes->isPassed) return {};
    const Lanes &lanes = place.lanes->lanes;
    if (lanes.size() < 3 && !isBigRoad(place.route->segments[place.lanes->segment].item.type)) return {};
    const auto count = std::ranges::count(lanes, LaneAdvice::Recommended, &Lane::advice);
    const NextLanes::Side side = side_of(next);
    if (count == 1 && ((side == NextLanes::Side::Left && lanes.front().advice == LaneAdvice::Recommended) ||
                       (side == NextLanes::Side::Right && lanes.back().advice == LaneAdvice::Recommended)))
        return {};
    return m_prompts.withLanes(m_prompts.spoken(next, next.distance, place.imperial), lanes).text();
}

/**
 * @brief Tell the driver that a lane of his road leads away, where he has nothing to do otherwise
 *
 * Only on a big road, where he may have been on this lane for a while. A lane that has just begun is only for those who
 * want to leave the road. The prompts for the next maneuver are more important, none of them has to wait for this one.
 */
void Navigation::announceLanes(const Maneuver &next, const Place &place) {
    if (!place.lanes || !place.lanes->isPassed || !m_lanesAt || m_lanesAt->isTold || m_speed <= 0) return;
    const RouteResult &route = *place.route;
    const RouteSegment &last = route.segments[place.lanes->segment];
    if (!isBigRoad(last.item.type) || place.lanes->length < kLongLane || m_now < m_speakingUntil) return;
    const int distance = last.distanceTo + last.length - (route.totalDistance - place.progress.remainingDistance);
    if (distance > place.lanes->length) return;
    const QString text = m_prompts.spokenLanes(place.lanes->lanes, distance, place.imperial).text();
    if (text.isEmpty() || !isInTime(text, distance, m_speed, kPause[2])) return;
    for (const int due : {lastPromptAt(next, next.announceAt), next.announceAt.level1, next.announceAt.level2}) {
        if (next.distance > due && !isInTime(text, next.distance - due, m_speed, kPause[1])) return;
    }
    m_lanesAt->isTold = true;
    say(text, {.urgency = PromptUrgency::Early, .timeLeft = timeTo(distance)});
    m_lanesAt->toldUntil = m_speakingUntil;
}

bool Navigation::announceAlert(const DriverAlert &alert) {
    if (m_speed <= 0) return false;
    const QString text = m_prompts.spokenAlert(alert, isImperial()).text();
    /* the driver needs some time after it, otherwise he sees the sign and the place anyway */
    if (text.isEmpty() || !isInTime(text, alert.distance, m_speed, kPause[1])) return true;
    if (m_now < m_speakingUntil) return false;
    if (const std::optional<Maneuver> next = nextManeuver()) {
        for (const int due :
             {lastPromptAt(*next, next->announceAt), next->announceAt.level1, next->announceAt.level2}) {
            if (next->distance > due && !isInTime(text, next->distance - due, m_speed, kPause[1])) return false;
        }
    }
    /* it is on the way of the vehicle, whatever happens to the route */
    say(text, {.timeLeft = timeTo(alert.distance), .isAboutTrip = true});
    return true;
}

/** @brief How fast a vehicle is after it has driven off, in m/s */
double Navigation::startSpeed() const {
    constexpr double town = 30 / 3.6;
    return m_fastest > 0 ? std::min(m_fastest, town) : town;
}

/** @brief Whether there is a pause in seconds after a prompt before the vehicle is so many meters further */
bool Navigation::isInTime(const QString &text, int meters, double speed, double pause) const {
    return duration(text) + pause <= meters / speed;
}

/**
 * @brief Whether the next level would only repeat a prompt that is spoken now
 *
 * @param distance The one of the next level
 * @param isTimed Otherwise it is told in any case if its text is another one
 */
bool Navigation::isSoon(const Maneuver &next, int distance, bool isTimed, bool imperial) const {
    if (m_prompts.spoken(next, distance, imperial).text() == next.spokenText) return true;
    /* the vehicle stands and may drive off at any time, or its speed isn't known */
    return isTimed && m_speed <= 0 && !isInTime(next.spokenText, next.distance - distance, startSpeed(), 0);
}
