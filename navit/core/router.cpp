#include "core/router.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <iterator>
#include <span>
#include <tuple>
#include <utility>

#include <QMetaObject>

#include "core/clock.h"
#include "core/geometry.h"
#include "core/given_way.h"
#include "core/given_way_routing.h"
#include "core/graph_routing.h"
#include "core/maneuver.h"
#include "core/package_routing.h"
#include "core/route_lanes.h"
#include "core/tracking.h"

namespace {

/** How far the vehicle has to drive in meters before another route is looked for, if there was none */
constexpr double kRetryDistance = 100.0;
/** After new routes that weren't used the distance is longer, it is doubled each time up to this in meters */
constexpr double kMaxRetryDistance = 1000.0;
/** If the vehicle drives into another direction in degrees, there may be a route that it can use */
constexpr int kOtherDirection = 45;
/** How often it is checked in meters whether going on has become the better way if the driver doesn't turn around. The
 * next instruction has to come early enough before a crossing in a town. */
constexpr double kLookAheadDistance = 50.0;
/** How much better another route has to be in percent before it replaces the one that the driver has chosen */
constexpr int kStayOnChosen = 50;
/** The same when the vehicle has left it. Coming back is good, but the driver may have changed his mind. */
constexpr int kReturnToChosen = 20;
/** How much farther a route on new maps may be from the vehicle or from a destination than the last one, in meters.
 * There is always a closest street, but it can be in the next town if the right one isn't on these maps. */
constexpr double kMaxFarther = 200;

/** How much earlier than a street is closed the vehicle has to be there, and how much later than it is opened. A new
 * route needs more than this, so that the next position doesn't change it again. */
constexpr std::chrono::seconds kFromClosed(30);

/** Farther away than this in meters a route on our own streets doesn't lead to a place. It is only used if the place is
 * in the region of somebody else, who has a better one. Like RouteSolver::max_other_distance. */
constexpr double kMaxFromPlace = 1000;
/** The same if the other one has no routes for this vehicle: a place in the mountains can be far away from a street */
constexpr double kMaxFromPlaceOfOthers = 10000;

/** How far the ends of the legs are from the destinations of a route, in meters */
std::vector<double> distances_to_destinations(const RouteResult &route) {
    std::vector<double> ret(route.waypoints.size(), 0);
    for (const RouteSegment &segment : route.segments) {
        const auto leg = static_cast<std::size_t>(segment.legIndex);
        if (leg >= ret.size() || segment.coords.empty()) continue;
        const RouteWaypoint &place = route.waypoints[leg];
        ret[leg] =
            map_distance(route.pro, segment.coords.back(), convert_projection(place.point, place.pro, route.pro));
    }
    return ret;
}

/** Whether a vehicle knows its street and its direction there */
bool is_sure(const RoutePosition &position) {
    return position.street && position.heading && position.confidence >= RouteFollower::min_confidence;
}

/** Whether a vehicle can follow a route without turning around, and without looking for its first street */
bool goes_on(const RouteResult &route) {
    return !route.startReverse &&
           map_distance(route.pro, route.startPos, route.start().position) <= RouteFollower::max_distance;
}

std::vector<GeoCoord> places_on(const RouteResult &route) {
    std::vector<GeoCoord> ret;
    for (const RouteSegment &segment : route.segments) {
        for (const Point2i &p : segment.coords) ret.push_back(to_geo(route.pro, p));
    }
    return ret;
}

/** How far before and after a stop the way may only be there because of it, in meters. In a short leg it is half of it.
 */
constexpr double kAroundStop = 5000;

/**
 * @brief The streets of a route, without the ones around some of its stops
 *
 * The way to a stop and back from it is no choice of the driver. If a route without the stop stayed on it, it would
 * still lead through the town beside the main road.
 *
 * @param stops Indices of RouteResult::waypoints
 */
std::shared_ptr<const RouteResult> without_stops(const RouteResult &route, std::span<const std::size_t> stops) {
    std::vector<double> ends(route.waypoints.size(), 0);
    for (const RouteSegment &segment : route.segments) {
        const auto leg = static_cast<std::size_t>(segment.legIndex);
        if (leg < ends.size()) ends[leg] = segment.distanceTo + segment.length;
    }
    /* a leg that is shorter than a meter can be missing */
    for (std::size_t i = 1; i < ends.size(); i++) ends[i] = std::max(ends[i], ends[i - 1]);
    const auto isThere = [&](const RouteSegment &segment) {
        return std::ranges::any_of(stops, [&](std::size_t stop) {
            const double begin = stop > 0 ? ends[stop - 1] : 0, place = ends[stop];
            const double end = stop + 1 < ends.size() ? ends[stop + 1] : place;
            return segment.distanceTo + segment.length > place - std::min(kAroundStop, (place - begin) / 2) &&
                   segment.distanceTo < place + std::min(kAroundStop, (end - place) / 2);
        });
    };
    /* only what RoutingBackend::Task::chosen is used for */
    auto ret = std::make_shared<RouteResult>();
    ret->number = route.number;
    ret->status = route.status;
    ret->pro = route.pro;
    ret->maps = route.maps;
    ret->options = route.options;
    for (std::size_t i = 0; i < route.waypoints.size(); i++) {
        if (std::ranges::find(stops, i) == stops.end()) ret->waypoints.push_back(route.waypoints[i]);
    }
    auto closure = route.closures.begin();
    for (std::size_t i = 0; i < route.segments.size(); i++) {
        const bool isLeftOut = isThere(route.segments[i]);
        for (; closure != route.closures.end() && closure->segment == i; ++closure) {
            if (!isLeftOut) ret->closures.push_back({ret->segments.size(), closure->closure});
        }
        if (!isLeftOut) ret->segments.push_back(route.segments[i]);
    }
    return ret;
}

/** Whether nobody can calculate on a map at the moment */
bool is_switched_off(const Map &map) { return !map.isActive(MapUse::Route) && !map.isActive(MapUse::Streets); }

}  // namespace

struct Router::Task {
    std::vector<std::shared_ptr<RoutingBackend>> backends; /**< See chooseBackends() */
    RoutingBackend::Task task;
    std::shared_ptr<const ChosenWay> way;
    MapCollection maps;
    std::vector<GeoCoord> places; /**< The vehicle and the waypoints */
    /** How far away from each of the places a route of `own` can be, in meters. Without a limit it isn't in the region
     * of one of the backends of setMaps(). */
    std::vector<double> limits;
    std::shared_ptr<RoutingBackend> own; /**< The one of the backends that uses the streets of all maps, or null */
    std::optional<Closing> closing;      /**< For RouteResult::closedAhead */

    bool hasLimit(std::size_t place) const { return std::isfinite(limits[place]); }
    /** Whether somebody else has all places of the trip, `own` only comes after him then */
    bool isInRegion() const { return own && backends.front() != own; }
    /** Whether somebody else knows all of a route and still has none: it isn't allowed, or there is something wrong */
    bool wasRefused(const RouteResult &route) const {
        return isInRegion() && std::ranges::any_of(backends, [&, places = places_on(route)](const auto &backend) {
                   return backend != own && backend->covers(places);
               });
    }
};

struct Router::MoreRoutes {
    std::shared_ptr<RoutingBackend> backend; /**< Has to exist longer than its routes */
    std::shared_ptr<RoutingBackend::MoreRoutes> routes;
};

struct Router::Calculated {
    std::shared_ptr<const RouteLocator> route;
    std::shared_ptr<const RoutingBackend::Kept> kept;
    std::optional<MoreRoutes> alternatives; /**< Only if they are wanted. The backend may not have any. */
};

Router::Router(int destinationDistance, QObject *parent)
    : QObject(parent),
      m_destinationDistance(destinationDistance),
      m_locator(std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>())),
      m_follower(m_locator, {}) {
    m_pool.setMaxThreadCount(1);
}

Router::~Router() {
    cancel();
    m_pool.waitForDone();
}

void Router::setMaps(MapCollection maps, std::vector<std::shared_ptr<RoutingBackend>> backends) {
    m_maps = std::move(maps);
    m_backends.swap(backends);
    /* closing the data and the engine of one can take some ms, like the graph in dropKept() */
    if (!backends.empty()) m_pool.start([backends = std::move(backends)] {});
    dropKept();
    forgetRemembered();
    if (m_position && m_position->street && !m_maps.contains(m_position->street->map)) {
        m_position->street.reset();
        m_position->streetDirection = 0;
        m_position->confidence = 0;
        m_position->routeProbability.reset();
        m_position->lostStreet = true;
    }
    /* the choice stays if the new maps have all of its streets */
    if (m_chosen && !std::ranges::all_of(m_chosen->segments, [this](const RouteSegment &segment) {
            return m_maps.contains(segment.item.map);
        }))
        m_chosen.reset();
    if (!m_chosen || (m_onChosen && isOnOldMaps(*m_onChosen))) m_onChosen.reset();
    if (m_last && isOnOldMaps(*m_last)) m_last.reset();
    m_wantsAlternatives = true;
    m_others.clear();
    if (updateRoutes()) emit routesChanged();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Maps, true, true);
}

void Router::forgetRemembered() {
    for (const std::weak_ptr<RememberedRoute> &route : m_remembered) {
        if (const std::shared_ptr<RememberedRoute> remembered = route.lock()) remembered->route.reset();
    }
    m_remembered.clear();
    m_previous.reset();
}

void Router::dropKept() {
    /* the graph of a long route takes some 10 ms, that would be a jerk */
    if (m_kept) m_pool.start([kept = std::exchange(m_kept, nullptr)] {});
}

bool Router::isOnOldMaps(const RouteResult &route) const {
    return !std::ranges::all_of(route.maps, [this](const Map &map) { return m_maps.contains(map.id()); });
}

bool Router::leadsElsewhere(const RouteResult &route) const {
    const RouteState last = state();
    if (route.segments.empty() || last.route->segments.empty() || route.pro != last.route->pro) return false;
    const auto isFarther = [&](double distance, double lastDistance) { return distance > lastDistance + kMaxFarther; };
    if (m_position && isFarther(
                          map_distance(m_pro, m_start.point, route.start().position),
                          map_distance(m_pro, m_position->point, last.progress.position)))
        return true;
    return !std::ranges::equal(
        distances_to_destinations(route), distances_to_destinations(*last.route), std::not_fn(isFarther));
}

void Router::setProjection(projection pro) {
    if (m_pro == pro) return;
    m_pro = pro;
    dropKept();
    startAgain();
}

void Router::setProfile(const VehicleProfile *profile) {
    if (profile)
        m_profile = *profile;
    else
        m_profile.reset();
    dropKept();
    forgetRemembered();
    startAgain();
}

void Router::forgetRoute() {
    m_chosen.reset();
    m_onChosen.reset();
    m_way.reset();
    m_last.reset();
    m_wantsAlternatives = true;
}

void Router::startAgain() {
    forgetRoute();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setOptions(const RouteOptions &options, bool async) {
    if (m_options == options) return;
    const bool startOver = !m_kept || !m_kept->fits(m_options, options);
    m_options = options;
    forgetRoute();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Costs, startOver, async);
}

void Router::mapSwitched() {
    if (m_waypoints.empty() || !m_position || !m_profile) return;
    if (isRunning()) {
        /* it has the maps from before */
        triggerUpdate(m_pending.value_or(Reason::LeftRoute), true, true);
        return;
    }
    const RouteState last = state();
    if (last.status != RouteStatus::NotFound) return;
    /* the vehicle may still follow the last route, a worse one or none mustn't take it away */
    const bool isFollowed = !last.route->segments.empty() && !last.lost;
    triggerUpdate(isFollowed ? Reason::Maps : Reason::LeftRoute, true, true);
}

void Router::setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async) {
    if (penalties == m_penalties) return;
    m_penalties = std::move(penalties);
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Costs, false, async);
}

void Router::clearTrafficPenalties(bool async) {
    if (m_penalties.empty()) return;
    m_penalties.clear();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Costs, false, async);
}

void Router::setPosition(Point2i pos, projection pro, bool async) {
    updatePosition({.point = pro == m_pro ? pos : convert_projection(pos, pro, m_pro), .certain = true}, async);
}

void Router::setPositionFromTracking(const TrackingUpdate &update, bool async) {
    RoutePosition position{
        .point = update.pro == m_pro ? update.snappedMapCoord
                                     : convert_projection(update.snappedMapCoord, update.pro, m_pro),
        .street = update.matchedItem,
        .streetDirection = update.streetDirection,
        .confidence = update.confidence,
        .routeProbability = update.routeProbability,
        .estimated = update.estimated};
    if (update.matchedItem && update.streetDirection)
        position.heading = std::lround(update.matchedDirection) + (update.streetDirection < 0 ? 180 : 0);
    else if (update.speed > 0 && update.rawFix.hasDirection)
        position.heading = std::lround(update.direction);
    position.lostStreet = !position.street && isOnOldMaps(*result());
    updatePosition(position, async);
}

void Router::setStanding(bool async) {
    if (m_position && m_profile && !m_waypoints.empty() && !m_pending && state().status == RouteStatus::Done)
        avoidClosed(async);
}

void Router::updatePosition(const RoutePosition &position, bool async) {
    using enum RouteFollower::State;
    const std::optional<RoutePosition> last = std::exchange(m_position, position);
    if (m_waypoints.empty() || !m_profile) return;
    followAlternatives(position);
    /* who was told that there are other routes() may have changed something */
    if (m_position != position || m_waypoints.empty() || !m_profile) return;

    if (isRunning() && async) {
        /* it is allowed to finish, otherwise there would never be a route if it takes longer than the time between two
         * positions */
        const RouteFollower::State follows = m_pending != Reason::Request ? m_follower.update(position) : Left;
        if (follows == OnRoute || (follows == Beside && m_pending == Reason::Maps)) {
            if (isPendingBecauseItLeft() && !wantsAlternatives()) {
                cancel();
                if (std::exchange(m_pending, std::nullopt) == Reason::LeftRoute) returnToRoute();
            }
            setProgress(m_follower.progress());
            return;
        }
        const bool isElsewhere =
            position.certain ? position.point != m_start.point
                             : last && map_distance(m_pro, last->point, position.point) > RouteFollower::jump_distance;
        if (!isElsewhere) return;
    }
    else {
        const RouteStatus status = state().status;
        /* there can also be a route if no new one was found */
        if (status == RouteStatus::Done || status == RouteStatus::NotFound) {
            const RouteFollower::State follows = m_follower.update(position);
            if (m_lost && follows == OnRoute) {
                returnToRoute();
                if (m_isOnOldCosts) triggerUpdate(Reason::Costs, !m_kept, async);
            }
            if (follows == OnRoute || (follows == Beside && !m_lost)) {
                setProgress(m_follower.progress());
                /* who was told about the position may have changed something */
                if (m_position == position && !m_waypoints.empty() && !m_pending) avoidClosed(async);
                return;
            }
        }
        /* the driver has to know at once that he has left the last one */
        if (status == RouteStatus::NotFound && (m_lost || !hasPath()) && !position.certain &&
            map_distance(m_pro, m_start.point, position.point) < kRetryDistance)
            return;
        if (status == RouteStatus::Done) {
            if (m_follower.hasJoined())
                m_unused = 0;
            else if (result()->startReverse)
                m_unused = std::max(m_unused, 1); /* the driver knows that he should turn around */
            if (!position.certain && waitsForNextRoute(position, last)) {
                if (shouldLookAhead(position)) triggerUpdate(Reason::GoesOn, !m_kept, async);
                if (hasPath()) setProgress(m_follower.progress());
                return;
            }
            ++m_unused;
        }
    }
    triggerUpdate(Reason::LeftRoute, !m_kept, async);
}

/**
 * The same route to turn around, or to a street beside the one that isn't in the map, doesn't help the driver a second
 * time. What is ahead is checked more often if the street is known, see shouldLookAhead().
 */
bool Router::waitsForNextRoute(const RoutePosition &position, const std::optional<RoutePosition> &last) {
    if (m_unused == 0) return false;
    if (last && map_distance(m_pro, last->point, position.point) > RouteFollower::jump_distance) return false;
    /* it has come to a street, or it has turned */
    if (is_sure(position) &&
        (!is_sure(m_routeStart) ||
         std::abs(std::remainder(*position.heading - *m_routeStart.heading, 360)) > kOtherDirection))
        return false;
    const double distance = std::min(kRetryDistance * std::pow(2, m_unused), kMaxRetryDistance);
    return map_distance(m_pro, m_routeStart.point, position.point) < distance;
}

bool Router::shouldLookAhead(const RoutePosition &position) const {
    /* the other routes of the last calculation would have to start again */
    if (!is_sure(position) || m_alternativesCanceled) return false;
    return map_distance(m_pro, m_start.point, position.point) >= kLookAheadDistance;
}

void Router::avoidClosed(bool async) {
    const RouteState last = state();
    const RouteResult &route = *last.route;
    if (route.closures.empty() || m_closingRoute == route.number) return;
    const QDateTime now = Clock::now();
    const int done = route.totalTime - last.progress.remainingTime;
    for (const RouteClosure &next : route.closures) {
        if (next.closure.active || next.segment <= last.progress.segment) continue;
        const std::chrono::milliseconds left(std::max(route.segments[next.segment].durationTo - done, 0) * 100LL);
        const QDateTime arrival = now.addDuration(left);
        StreetClosure closure = next.closure;
        /* the vehicle is faster than expected */
        const bool isEarly = closure.opened.isValid() && arrival < closure.opened.addDuration(kFromClosed);
        /* after a long break it can be open again */
        const bool isLate = closure.from.isValid() && arrival.addDuration(kFromClosed) >= closure.from &&
                            !(closure.to.isValid() && arrival >= closure.to);
        if (!isEarly && !isLate) continue;
        if (!isEarly) closure.opened = {}, closure.local_opened = {};
        m_closingRoute = route.number;
        m_closing = {route.segments[next.segment].item, closure};
        /* some drivers may still use the street */
        m_wantsAlternatives = true;
        triggerUpdate(Reason::Costs, !m_kept, async);
        return;
    }
}

void Router::returnToRoute() {
    const bool isOutdated = [this] {
        std::lock_guard lock(m_mutex);
        m_lost = false;
        if (!m_outdated) m_error.clear();
        return m_outdated;
    }();
    setStatus(isOutdated ? RouteStatus::NotFound : RouteStatus::Done);
}

void Router::setProgress(const RouteProgress &progress) {
    {
        std::lock_guard lock(m_mutex);
        m_progress = progress;
    }
    rememberGivenWay(progress);
    emit progressChanged(progress);
}

/** Who comes back to a given way later doesn't start it again, also after a pause or a new calculation */
void Router::rememberGivenWay(const RouteProgress &progress) const {
    const std::shared_ptr<const RouteResult> route = result();
    if (!progress.onRoute || progress.segment >= route->segments.size()) return;
    const RouteSegment &segment = route->segments[progress.segment];
    const auto leg = static_cast<std::size_t>(segment.legIndex);
    if (segment.givenTo < 0 || leg >= route->waypoints.size() || !route->waypoints[leg].way) return;
    const int end = route->totalDistance - segment.distanceTo - segment.length;
    route->waypoints[leg].way->setDone(segment.givenTo - (progress.remainingDistance - end));
}

void Router::setStatus(RouteStatus status) {
    {
        std::lock_guard lock(m_mutex);
        m_status = status;
    }
    emit statusChanged(status);
}

std::shared_ptr<RememberedRoute> Router::remember() {
    const RouteState current = state();
    /* the vehicle has left it, or there is none on the new maps */
    if (isPendingBecauseItLeft() || current.lost || current.outdated || current.status == RouteStatus::NotFound)
        return nullptr;
    if (m_pending == Reason::Request || current.route->segments.empty() || current.route->waypoints != m_waypoints ||
        !m_position)
        return nullptr;
    auto ret = std::make_shared<RememberedRoute>();
    ret->route = {
        .destinations = m_waypoints,
        .locator = m_locator,
        .follower = m_follower,
        .others = m_others,
        .isComplete = !m_alternativesCanceled && !m_pending,
        .chosen = m_chosen,
        .onChosen = m_onChosen,
        .position = *m_position,
        .penalties = m_penalties};
    std::erase_if(m_remembered, [](const std::weak_ptr<RememberedRoute> &route) { return route.expired(); });
    m_remembered.push_back(ret);
    return ret;
}

void Router::setDestinations(std::vector<RouteWaypoint> waypoints, bool async, std::shared_ptr<RememberedRoute> known) {
    std::shared_ptr<RememberedRoute> previous;
    /* the same ones once more are a new start, with all routes to choose from */
    if (waypoints != m_waypoints) previous = std::exchange(m_previous, remember());
    /* the user has nothing to go back to if he ends the trip */
    if (waypoints.empty()) m_previous.reset();
    for (const std::shared_ptr<RememberedRoute> &route : {known, previous}) {
        if (route && route->route && useRemembered(*route->route, waypoints, route == known, async)) return;
    }
    std::shared_ptr<const RouteResult> chosen, onChosen, last;
    std::shared_ptr<const ChosenWay> way;
    if (known && known->route) {
        /* he may have changed the options since then, and then he can choose again as always */
        if (known->route->locator->route()->options == m_options) {
            chosen = known->route->chosen;
            onChosen = known->route->onChosen;
        }
    }
    else if (waypoints != m_waypoints) {
        chosen = useful(m_chosen, waypoints);
        last = useful(m_last, waypoints);
        const RouteState current = state();
        if (chosen && !current.route->segments.empty() && !current.route->isUsual && current.route->pro == m_pro)
            way = std::make_shared<const ChosenWay>(current.route, current.progress, waypoints);
        /* the way to a stop that was removed is only in the later one */
        if (way && way->hasOnlyNewStops()) onChosen = m_onChosen;
    }
    forgetRoute();
    m_chosen = std::move(chosen);
    m_onChosen = std::move(onChosen);
    m_way = std::move(way);
    m_last = std::move(last);
    changeDestinations(std::move(waypoints), async);
}

std::shared_ptr<const RouteResult> Router::useful(
    const std::shared_ptr<const RouteResult> &route, const std::vector<RouteWaypoint> &next) const {
    const auto isIn = [](const std::vector<RouteWaypoint> &places) {
        return [&places](const RouteWaypoint &place) { return std::ranges::find(places, place) != places.end(); };
    };
    if (!route || std::ranges::none_of(next, isIn(m_waypoints))) return nullptr;
    /* a stop that was added after the driver has chosen it isn't in it */
    std::vector<std::size_t> removed;
    for (std::size_t i = 0; i < route->waypoints.size(); i++) {
        if (isIn(m_waypoints)(route->waypoints[i]) && !isIn(next)(route->waypoints[i])) removed.push_back(i);
    }
    return removed.empty() ? route : without_stops(*route, removed);
}

bool Router::useRemembered(
    const RememberedRoute::Route &remembered, const std::vector<RouteWaypoint> &waypoints, bool hasPassed, bool async) {
    /* a signal can change it */
    const RememberedRoute::Route known = remembered;
    const std::shared_ptr<const RouteResult> route = known.locator->route();
    if (waypoints.empty() || !m_position || !m_profile || route->pro != m_pro || route->options != m_options ||
        isOnOldMaps(*route))
        return false;
    if (known.destinations.size() < waypoints.size() ||
        !std::equal(waypoints.rbegin(), waypoints.rend(), known.destinations.rbegin()))
        return false;
    const std::size_t passed = known.destinations.size() - waypoints.size();
    if (passed > 0 && !hasPassed) return false;

    std::shared_ptr<const RouteLocator> locator = known.locator;
    RouteFollower follower = known.follower;
    if (passed > 0) {
        RouteResult rest = *route;
        for (std::size_t i = 0; i < passed; i++) rest = skip_waypoint(rest);
        rest.number = ++m_lastNumber;
        locator = std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(rest)));
        follower.replaceRoute(locator);
    }
    const auto hasLeft = [&](RouteFollower &it) {
        return *m_position != known.position && it.update(*m_position) == RouteFollower::State::Left;
    };
    if (hasLeft(follower)) return false;

    cancel();
    dropKept();
    m_waypoints = waypoints;
    m_pending.reset();
    m_closing.reset();
    m_keptOutdated = false;
    m_isOnOldCosts = false;
    m_unused = 0;
    m_start = m_routeStart = *m_position;
    m_chosen = known.chosen;
    m_onChosen = known.onChosen;
    m_way.reset();
    m_others.clear();
    if (passed == 0) {
        for (AlternativeRoute other : known.others) {
            if (!hasLeft(other.follower)) m_others.push_back(std::move(other));
        }
    }
    m_wantsAlternatives = false;
    if (!useRoute(std::move(locator), std::move(follower))) return true;
    emit progressChanged(state().progress);
    /* The traffic is another one now, or the other routes weren't there yet. Behind a stop that the vehicle has reached
     * there can be other ones. */
    if (m_waypoints == waypoints && !m_pending && (known.penalties != m_penalties || !known.isComplete || passed > 0)) {
        m_wantsAlternatives = true;
        triggerUpdate(Reason::Costs, true, async);
    }
    return true;
}

void Router::changeDestinations(std::vector<RouteWaypoint> waypoints, bool async) {
    m_waypoints = std::move(waypoints);
    cancel();
    if (m_waypoints.empty()) {
        applyEmptyRoute(RouteStatus::NoDestination);
        return;
    }
    if (!m_position || !m_profile) {
        applyEmptyRoute(RouteStatus::DestinationSet);
        return;
    }
    triggerUpdate(Reason::Request, true, async);
}

void Router::setDestination(const RouteWaypoint &waypoint, bool async) { setDestinations({waypoint}, async); }

void Router::appendDestination(const RouteWaypoint &waypoint, bool async) {
    std::vector<RouteWaypoint> next = m_waypoints;
    next.push_back(waypoint);
    setDestinations(std::move(next), async);
}

void Router::removeWaypoint(bool async) {
    if (m_waypoints.empty()) return;
    std::vector<RouteWaypoint> next = m_waypoints;
    next.erase(next.begin());
    /* the driver goes on with the same route when he has reached one, he doesn't have to choose again */
    const int reached = destinationReached();
    const std::shared_ptr<const RouteResult> route = result();
    if (reached == 1 && !next.empty() && (isOnOldMaps(*route) || std::ranges::any_of(route->maps, is_switched_off)))
        passWaypoint(std::move(next), async);
    else if (reached)
        changeDestinations(std::move(next), async);
    else
        setDestinations(std::move(next), async);
}

void Router::passWaypoint(std::vector<RouteWaypoint> next, bool async) {
    cancel();
    m_waypoints = std::move(next);
    RouteResult route = skip_waypoint(*result());
    route.number = ++m_lastNumber;
    auto locator = std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(route)));
    RouteFollower follower = m_follower;
    follower.replaceRoute(locator);
    if (!useRoute(std::move(locator), std::move(follower))) return;
    emit progressChanged(state().progress);
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Maps, true, async);
}

void Router::removeNthWaypoint(int index, bool async) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_waypoints.size()) return;
    std::vector<RouteWaypoint> next = m_waypoints;
    next.erase(next.begin() + index);
    setDestinations(std::move(next), async);
}

void Router::cancel() {
    for (std::shared_ptr<std::atomic<bool>> *canceled : {&m_canceled, &m_alternativesCanceled}) {
        if (*canceled) (*canceled)->store(true, std::memory_order_relaxed);
        canceled->reset();
    }
}

void Router::waitForIdle() { m_pool.waitForDone(); }

void Router::computeSync() {
    cancel();
    if (m_waypoints.empty()) {
        applyEmptyRoute(RouteStatus::NoDestination);
        return;
    }
    if (!m_position || !m_profile) {
        applyEmptyRoute(RouteStatus::DestinationSet);
        return;
    }

    applyRoute(calculate(makeTask(true), nullptr), false);
}

std::vector<std::shared_ptr<RoutingBackend>> Router::chooseBackends(
    const RouteRequest &request, std::span<const GeoCoord> places) const {
    std::vector<std::shared_ptr<RoutingBackend>> ret;
    std::ranges::copy_if(m_backends, std::back_inserter(ret), [&](const std::shared_ptr<RoutingBackend> &backend) {
        return backend->hasProfile(request.profile) && backend->covers(places);
    });
    std::vector<Map> maps = m_maps.maps(MapUse::Route);
    if (!ret.empty()) {
        /* The only way between two places can lead out of the region, the other maps may have all of it. They aren't
         * used for a way in the region, see Task::wasRefused(). */
        if (!maps.empty()) ret.push_back(std::make_shared<GraphRouting>(std::move(maps)));
        return ret;
    }
    /* it is made each time, because the user can switch maps off. The other maps aren't kept open then. */
    if (!maps.empty() || !std::ranges::any_of(m_maps.all(), &Map::package) ||
        request.profile.mode == route_mode_offroad)
        ret.push_back(std::make_shared<GraphRouting>(std::move(maps)));
    /* the vehicle has left the region, but it is still on one of its streets */
    if (request.start.street) {
        const auto found = std::ranges::find_if(m_backends, [&](const std::shared_ptr<RoutingBackend> &backend) {
            return backend->hasProfile(request.profile) && backend->hasStreet(*request.start.street) &&
                   backend->covers(places.subspan(1));
        });
        if (found != m_backends.end()) ret.push_back(*found);
    }
    return ret;
}

/** The next route starts at the current position */
Router::Task Router::makeTask(bool startOver) {
    m_start = *m_position;
    RoutingBackend::Task task{
        .request =
            {.pro = m_pro,
             .start = m_start,
             .waypoints = m_waypoints,
             .profile = *m_profile,
             .options = m_options,
             .penalties = m_penalties,
             .departure = Clock::now()},
        .kept = startOver ? nullptr : m_kept,
        .chosen = chosenWay(),
        .stay = isPendingBecauseItLeft() ? kReturnToChosen : kStayOnChosen,
        .last = lastWay(),
        .wantsMore = wantsAlternatives(),
    };
    Task ret{
        .backends = {},
        .task = std::move(task),
        .way = m_way,
        .maps = m_maps,
        .places = {},
        .limits = {},
        .own = {},
        .closing = m_closing};
    for (const Point2i &point : ret.task.request.points()) ret.places.push_back(to_geo(m_pro, point));
    ret.backends = chooseBackends(ret.task.request, ret.places);
    for (const GeoCoord &place : ret.places) {
        double limit = std::numeric_limits<double>::infinity();
        for (const std::shared_ptr<RoutingBackend> &backend : m_backends) {
            if (backend->covers(std::span(&place, 1)))
                limit = std::min(limit, backend->hasProfile(*m_profile) ? kMaxFromPlace : kMaxFromPlaceOfOthers);
        }
        ret.limits.push_back(limit);
    }
    const auto isOwn = [&](const auto &backend) { return std::ranges::count(m_backends, backend) == 0; };
    if (const auto own = std::ranges::find_if(ret.backends, isOwn); own != ret.backends.end()) ret.own = *own;
    return ret;
}

Router::Calculated Router::calculate(const Task &task, const std::atomic<bool> *canceled) {
    const RouteRequest &request = task.task.request;
    Calculated ret;
    QString error;
    const auto whyNot = [&](const std::vector<bool> &others) {
        return PackageRouting::whyNoRoute(task.maps, request.profile, task.places, others);
    };
    const bool isGiven = has_given_way(request.waypoints);
    std::vector<std::shared_ptr<RoutingBackend>> backends = task.backends;
    /* one can follow a line also without any map */
    if (isGiven && backends.empty()) backends.push_back(nullptr);
    for (const std::shared_ptr<RoutingBackend> &backend : backends) {
        WayAnswer found = isGiven ? WayAnswer{.answer = calculate_with_given_ways(backend, task.task, canceled)}
                                  : calculate_on_way(backend, task.task, task.way.get(), canceled);
        RoutingBackend::Answer &answer = found.answer;
        if (canceled && canceled->load(std::memory_order_relaxed)) return {};
        /* Also without a route, the next calculation may only need it for another start. A new graph of our own takes
         * much longer than what the others keep. */
        if (!ret.kept || (backend == task.own && answer.kept)) ret.kept = std::move(answer.kept);
        answer.route.isUsual = !task.task.chosen || found.hasLeft;
        answer.route.hasLeftChosenWay = found.hasLeft;
        /* it isn't told if the driver may use the street, because he has a destination there */
        if (task.closing && (answer.route.activeClosure() ||
                             std::ranges::count(answer.route.segments, task.closing->street, &RouteSegment::item) == 0))
            answer.route.closedAhead = task.closing->closure;
        const RouteResult &route = answer.route;
        QString reason = route.error;
        if (route.status == RouteStatus::Done) {
            std::vector<double> distances = distances_to_destinations(route);
            distances.insert(distances.begin(), map_distance(route.pro, route.startPos, route.start().position));
            std::vector<bool> isThere;
            for (std::size_t i = 0; i < distances.size(); i++)
                isThere.push_back(distances[i] <= std::min(task.limits[i], kMaxFromPlaceOfOthers));
            const bool isElsewhere = !std::ranges::equal(distances, task.limits, std::less_equal());
            /* everybody else only covers what he has */
            if (backend != task.own || (!isElsewhere && !task.wasRefused(route))) {
                ret.route = prepare(std::move(answer.route));
                /* the other routes could be in the region */
                if (task.task.wantsMore && (backend != task.own || !task.isInRegion()))
                    ret.alternatives = {.backend = backend, .routes = std::move(answer.more)};
                return ret;
            }
            reason = whyNot(isThere);
        }
        else if (reason.isEmpty()) {
            /* nobody knows whether the other places are in our own maps */
            std::vector<bool> others;
            for (std::size_t i = 0; i < task.places.size(); i++) others.push_back(!task.hasLimit(i));
            reason = whyNot(others);
        }
        if (error.isEmpty()) error = reason;
    }
    if (backends.empty()) error = whyNot({});
    RouteResult none;
    none.status = RouteStatus::NotFound;
    none.error = error;
    none.pro = request.pro;
    none.startPos = request.start.point;
    none.waypoints = request.waypoints;
    none.options = request.options;
    ret.route = prepare(std::move(none));
    return ret;
}

void Router::triggerUpdate(Reason reason, bool startOver, bool async) {
    if (reason == Reason::Costs && isOnOldMaps(*result())) reason = Reason::Maps;
    m_pending = std::max(m_pending.value_or(reason), reason);
    if (reason > Reason::LeftRoute) m_unused = 0;
    /* the driver hasn't seen them yet, or he can still choose one */
    if (m_alternativesCanceled || (reason == Reason::Costs && !m_others.empty())) m_wantsAlternatives = true;
    if (reason == Reason::Request) {
        m_closing.reset();
        m_others.clear();
        if (updateRoutes()) emit routesChanged();
    }
    if (!async) {
        computeSync();
        return;
    }

    /* this may replace a calculation that has started over, what was kept before is for other destinations then */
    startOver |= m_keptOutdated;
    m_keptOutdated = startOver;

    cancel();
    Task task = makeTask(startOver);
    if (task.backends.empty()) {
        applyRoute(calculate(task, nullptr), true);
        return;
    }
    const auto canceled = std::make_shared<std::atomic<bool>>(false);
    m_canceled = canceled;
    /* it is tried again and again, the driver doesn't need to know about that */
    if (m_pending != Reason::GoesOn && (m_pending != Reason::LeftRoute || state().status != RouteStatus::NotFound))
        setStatus(startOver ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath);

    m_pool.start([this, canceled, task = std::move(task)] {
        if (canceled->load(std::memory_order_relaxed)) return;
        Calculated calculated = calculate(task, canceled.get());
        if (canceled->load(std::memory_order_relaxed)) return;
        QMetaObject::invokeMethod(
            this,
            [this, canceled, calculated = std::move(calculated)]() mutable {
                if (canceled->load(std::memory_order_relaxed)) return;
                if (m_canceled == canceled) m_canceled.reset();
                applyRoute(std::move(calculated), true);
            },
            Qt::QueuedConnection);
    });
}

std::shared_ptr<const RouteLocator> Router::prepare(RouteResult route) {
    route.number = ++m_lastNumber;
    route.maneuvers = find_maneuvers(route);
    route.lanes = find_route_lanes(route);
    return std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(route)));
}

void Router::applyRoute(Calculated calculated, bool async) {
    const std::shared_ptr<const RouteResult> route = calculated.route->route();
    m_keptOutdated = false;
    const std::optional<Reason> reason = std::exchange(m_pending, std::nullopt);
    m_closing.reset();
    m_kept.swap(calculated.kept);
    const bool isNothing = route->status == RouteStatus::NotFound;
    RouteFollower follower(calculated.route, m_start);
    /* the vehicle has moved during the calculation */
    const bool hasLeft = !route->segments.empty() && m_position && *m_position != m_start &&
                         follower.update(*m_position) == RouteFollower::State::Left;
    /* the driver knows already that he should turn around */
    if (reason == Reason::GoesOn && !isNothing && (hasLeft || !goes_on(*route))) return;
    m_others.clear();
    const bool isOnlyBetter = reason && reason != Reason::Request; /* the current one leads to the same places */
    if (hasPath() && isOnlyBetter && (isNothing || (reason == Reason::Maps && leadsElsewhere(*route)))) {
        keepRoute(*reason, route->error);
        return;
    }
    /* nothing has changed after another try */
    if (const RouteState last = state(); reason == Reason::LeftRoute && isNothing && last.status == route->status &&
                                         last.error == route->error && last.route->waypoints == route->waypoints)
        return;
    /* it shouldn't keep maps open that aren't used any more, and the new route is like it or better */
    if (m_chosen && isOnOldMaps(*m_chosen)) m_chosen = route->segments.empty() ? nullptr : route;
    m_way.reset();
    if (route->hasLeftChosenWay) m_chosen.reset();
    if (!m_chosen || (m_onChosen && isOnOldMaps(*m_onChosen)))
        m_onChosen.reset();
    else if (reason == Reason::Request && !route->segments.empty())
        m_onChosen = route;
    m_routeStart = m_start;
    m_isOnOldCosts = false;
    if (!useRoute(std::move(calculated.route), std::move(follower)) || route->segments.empty()) return;
    /* it is shown until there is a better one, but the next maneuver may be far behind the vehicle */
    if (hasLeft && !m_pending && m_profile) {
        triggerUpdate(Reason::LeftRoute, false, true);
        return;
    }
    emit progressChanged(state().progress);
    if (calculated.alternatives && !m_pending && result() == route)
        findAlternatives(std::move(*calculated.alternatives), async);
}

void Router::keepRoute(Reason reason, const QString &error) {
    m_isOnOldCosts |= reason == Reason::Costs;
    const bool hasChanged = [&] {
        std::lock_guard lock(m_mutex);
        const bool isLost = m_lost || reason <= Reason::LeftRoute;
        /* there can only be none for other costs if the map was switched off, or if the vehicle has left it */
        const bool isOutdated = m_outdated || reason == Reason::Maps || (reason == Reason::Costs && !isLost);
        const bool ret =
            m_status != RouteStatus::NotFound || m_lost != isLost || m_outdated != isOutdated || m_error != error;
        m_lost = isLost;
        m_outdated = isOutdated;
        m_error = error;
        return ret;
    }();
    const bool hasOtherRoutes = updateRoutes();
    if (hasChanged) setStatus(RouteStatus::NotFound);
    if (hasOtherRoutes) emit routesChanged();
}

bool Router::useRoute(std::shared_ptr<const RouteLocator> locator, RouteFollower follower) {
    const std::shared_ptr<const RouteResult> route = locator->route();
    const bool isOld = isOnOldMaps(*route);
    if (!route->segments.empty()) m_last = route;
    m_follower = std::move(follower);
    {
        std::lock_guard lock(m_mutex);
        m_outdated &= isOld;
        m_lost = false;
        m_error = route->error;
        m_locator.swap(locator);
        m_progress = m_follower.progress();
        m_status = route->status;
    }
    const bool hasOtherRoutes = updateRoutes();
    emit statusChanged(route->status);
    /* Who gets a signal may set another destination or position right away. That was already told to everybody then,
     * and nobody may get the older one after it. */
    if (result() == route) emit routeChanged(route);
    if (hasOtherRoutes) emit routesChanged();
    return result() == route;
}

void Router::applyEmptyRoute(RouteStatus status) {
    RouteResult empty;
    empty.pro = m_pro;
    empty.status = status;
    empty.waypoints = m_waypoints;
    applyRoute({.route = prepare(std::move(empty)), .kept = nullptr, .alternatives = {}}, false);
}

void Router::findAlternatives(MoreRoutes alternatives, bool async) {
    /* also if the backend can't look for them, it isn't asked again before the driver has changed something */
    m_wantsAlternatives = false;
    if (!alternatives.routes) return;
    if (!async) {
        for (int i = 0; i < m_alternatives; ++i) {
            std::optional<RouteResult> route = alternatives.routes->next(nullptr);
            if (!route) break;
            addAlternative(prepare(std::move(*route)));
        }
        return;
    }
    const auto canceled = std::make_shared<std::atomic<bool>>(false);
    m_alternativesCanceled = canceled;
    m_pool.start([this, canceled, alternatives = std::move(alternatives), count = m_alternatives] {
        const auto post = [&](auto function) {
            QMetaObject::invokeMethod(
                this,
                [canceled, function = std::move(function)] {
                    if (!canceled->load(std::memory_order_relaxed)) function();
                },
                Qt::QueuedConnection);
        };
        for (int i = 0; i < count; ++i) {
            std::optional<RouteResult> route = alternatives.routes->next(canceled.get());
            if (!route) break;
            post([this, locator = prepare(std::move(*route))] { addAlternative(locator); });
        }
        post([this] { m_alternativesCanceled.reset(); });
    });
}

void Router::addAlternative(std::shared_ptr<const RouteLocator> locator) {
    RouteFollower follower(locator, m_start);
    if (*m_position != m_start && follower.update(*m_position) == RouteFollower::State::Left) return;
    m_others.push_back({std::move(locator), std::move(follower)});
    if (updateRoutes()) emit routesChanged();
}

std::shared_ptr<const RouteResult> Router::lastWay() const {
    /* the driver can go on with a route while the one for his new options is calculated */
    return !m_chosen && m_last && m_last->options == m_options ? m_last : nullptr;
}

bool Router::hasPlan() const {
    const RouteState current = state();
    return m_pending != Reason::Request && !current.route->segments.empty() &&
           current.route->waypoints == m_waypoints && m_position && m_profile && !current.outdated &&
           !has_given_way(m_waypoints);
}

std::optional<RoutePlan> Router::plan() const {
    if (!hasPlan()) return std::nullopt;
    const RouteState current = state();
    RoutePlan ret{
        .route = current.route,
        .progress = current.progress,
        .request =
            {.pro = m_pro,
             .start = *m_position,
             .waypoints = m_waypoints,
             .profile = *m_profile,
             .options = m_options,
             .penalties = m_penalties,
             .departure = Clock::now()},
        .backend = nullptr,
        .chosen = chosenWay(),
        .last = lastWay(),
        .stay = kStayOnChosen};
    const auto street = std::ranges::find_if(
        ret.route->segments, [](const RouteSegment &segment) { return segment.item.map != MapId::None; });
    if (street == ret.route->segments.end()) return std::nullopt;
    const auto maker = std::ranges::find_if(m_backends, [&](const std::shared_ptr<RoutingBackend> &backend) {
        return backend->hasProfile(*m_profile) && backend->hasStreet(street->item);
    });
    if (maker != m_backends.end())
        ret.backend = *maker;
    else
        ret.backend = std::make_shared<GraphRouting>(ret.route->maps);
    return ret;
}

void Router::followAlternatives(const RoutePosition &position) {
    const std::size_t left = std::erase_if(m_others, [&](AlternativeRoute &alternative) {
        return alternative.follower.update(position) == RouteFollower::State::Left;
    });
    if (left && updateRoutes()) emit routesChanged();
}

bool Router::updateRoutes() {
    std::vector<std::shared_ptr<const RouteResult>> routes;
    const std::shared_ptr<const RouteResult> current = result();
    if (m_pending != Reason::Request && !current->segments.empty()) {
        routes.push_back(current);
        for (const AlternativeRoute &alternative : m_others) routes.push_back(alternative.locator->route());
        /* a backend can have a reason to prefer one that doesn't have the lowest cost, see PackageRouting */
        std::ranges::stable_sort(routes, {}, [](const std::shared_ptr<const RouteResult> &route) {
            return std::tuple(route->activeClosure().has_value(), !route->isUsual, route->cost);
        });
    }
    std::lock_guard lock(m_mutex);
    if (m_routes == routes) return false;
    m_routes.swap(routes);
    return true;
}

std::vector<std::shared_ptr<const RouteResult>> Router::routes() const {
    std::lock_guard lock(m_mutex);
    return m_routes;
}

bool Router::chooseRoute(uint64_t number, bool async) {
    const std::vector<std::shared_ptr<const RouteResult>> all = routes();
    const auto route = std::ranges::find(all, number, &RouteResult::number);
    if (route == all.end()) return false;
    const auto other =
        std::ranges::find_if(m_others, [&](const AlternativeRoute &a) { return a.locator->route() == *route; });
    if (*route != result() && other == m_others.end()) return false;
    m_chosen = (*route)->isUsual ? nullptr : *route;
    m_onChosen.reset();
    /* there he had another choice */
    m_previous.reset();

    if (*route != result()) {
        AlternativeRoute next = *other;
        if (isPendingBecauseItLeft()) {
            /* the vehicle isn't on the current one any more */
            cancel();
            m_pending.reset();
            m_others.erase(other);
        }
        else {
            const std::shared_ptr<const RouteLocator> current = [this] {
                std::lock_guard lock(m_mutex);
                return m_locator;
            }();
            *other = {current, m_follower};
        }
        if (!useRoute(std::move(next.locator), std::move(next.follower))) return true;
        emit progressChanged(state().progress);
    }
    /* the calculation that is running doesn't know what was chosen */
    if (m_pending == Reason::Costs || m_pending == Reason::Maps) triggerUpdate(*m_pending, false, async);
    return true;
}

std::shared_ptr<const RouteResult> Router::result() const {
    std::lock_guard lock(m_mutex);
    return m_locator->route();
}

RouteState Router::state() const {
    std::lock_guard lock(m_mutex);
    return {m_locator->route(), m_progress, m_status, m_outdated, m_lost, m_error};
}

bool Router::contains(const ItemRef &item) const {
    std::lock_guard lock(m_mutex);
    return m_locator->isAhead(item, m_progress);
}

bool Router::leadsAlong(const ItemRef &item, int direction) const {
    std::lock_guard lock(m_mutex);
    return m_locator->leadsAlong(item, direction, m_progress);
}

int Router::destinationReached() const {
    /* the current route may still end at the last destination that was reached */
    if (m_pending == Reason::Request) return 0;
    std::lock_guard lock(m_mutex);
    const std::vector<RouteSegment> &segments = m_locator->route()->segments;
    if (!m_position || m_waypoints.empty() || segments.empty()) return 0;

    // Find the last segment of leg 0 (next waypoint)
    const auto current = segments.begin() + static_cast<std::ptrdiff_t>(m_progress.segment);
    const auto nextLeg =
        std::partition_point(current, segments.end(), [](const RouteSegment &seg) { return seg.legIndex == 0; });
    /* the vehicle has passed it, but there was no position that was near enough */
    if (nextLeg == current) return 1;
    const RouteSegment &legEnd = *std::prev(nextLeg);
    if (legEnd.coords.empty()) return 0;

    /* a tour often ends where it has begun, or where it has passed already */
    const int left =
        legEnd.distanceTo + legEnd.length - (m_locator->route()->totalDistance - m_progress.remainingDistance);
    if (m_waypoints.front().way && left > 2 * m_destinationDistance) return 0;

    /* The last street can be a very short one, some maps have a new one at each junction. So it is also reached from
     * the streets before it if there is nothing to do between them. */
    const auto isOnLastWay = [&] {
        if (!m_progress.onRoute) return false;
        const RouteResult &route = *m_locator->route();
        const int driven = route.totalDistance - m_progress.remainingDistance;
        if (legEnd.distanceTo + legEnd.length - driven > m_destinationDistance) return false;
        const std::vector<const RouteManeuver *> next = route.maneuversAhead(m_progress, 1);
        return !next.empty() &&
               (next[0]->action == ManeuverAction::Waypoint || next[0]->action == ManeuverAction::Arrive);
    };
    /* the streets of other maps can't be compared, the vehicle follows the old route until there is a new one then */
    if (m_position->street && find_map(m_locator->route()->maps, m_position->street->map) &&
        *m_position->street != legEnd.item && !isOnLastWay())
        return 0;

    const Point2i dstProjected = legEnd.coords.back();
    if (map_distance(m_pro, m_position->point, dstProjected) > m_destinationDistance) return 0;

    return m_waypoints.size() > 1 ? 1 : 2;
}

int Router::destinationCount() const { return static_cast<int>(m_waypoints.size()); }

std::vector<RouteWaypoint> Router::destinations() const { return m_waypoints; }

QString Router::destinationDescription(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_waypoints.size()) return {};
    return m_waypoints[index].description;
}

bool Router::hasPath() const {
    std::lock_guard lock(m_mutex);
    return !m_locator->route()->segments.empty();
}
