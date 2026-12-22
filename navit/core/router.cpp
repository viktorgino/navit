#include "core/router.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include <QMetaObject>

#include "core/geometry.h"
#include "core/route_solver.h"
#include "core/tracking.h"

namespace {

/** How far the vehicle has to drive in meters before another route is looked for, if there was none */
constexpr double kRetryDistance = 100.0;

}  // namespace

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

void Router::setMapSet(MapSet mapset) {
    m_mapset = mapset;
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setProjection(projection pro) {
    if (m_pro == pro) return;
    m_pro = pro;
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setProfile(const VehicleProfile *profile) {
    if (profile)
        m_profile = *profile;
    else
        m_profile.reset();
    {
        std::lock_guard lock(m_mutex);
        m_graph.reset();
    }
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setOptions(const RouteOptions &options, bool async) {
    if (m_options == options) return;
    const bool needsMoreStreets = RouteGraph::hasMoreStreets(options) && !RouteGraph::hasMoreStreets(m_options);
    m_options = options;
    if (!m_waypoints.empty() && m_position && m_profile)
        triggerUpdate(Reason::Costs, needsMoreStreets || !hasGraph(), async);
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
        .confidence = update.confidence};
    if (update.matchedItem && update.streetDirection)
        position.heading = std::lround(update.matchedDirection) + (update.streetDirection < 0 ? 180 : 0);
    else if (update.speed > 0)
        position.heading = std::lround(update.direction);
    updatePosition(position, async);
}

void Router::updatePosition(const RoutePosition &position, bool async) {
    using enum RouteFollower::State;
    const std::optional<RoutePosition> last = std::exchange(m_position, position);
    if (m_waypoints.empty() || !m_profile) return;

    if (isRunning() && async) {
        /* it is allowed to finish, otherwise there would never be a route if it takes longer than the time between two
         * positions */
        if (m_pending != Reason::Request && m_follower.update(position) == OnRoute) {
            if (m_pending == Reason::LeftRoute) {
                cancel();
                m_pending.reset();
                setStatus(RouteStatus::Done);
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
        if (status == RouteStatus::Done && m_follower.update(position) != Left) {
            setProgress(m_follower.progress());
            return;
        }
        if (status == RouteStatus::NotFound && !position.certain &&
            map_distance(m_pro, m_start.point, position.point) < kRetryDistance)
            return;
    }
    triggerUpdate(Reason::LeftRoute, !hasGraph(), async);
}

void Router::setProgress(const RouteProgress &progress) {
    {
        std::lock_guard lock(m_mutex);
        m_progress = progress;
    }
    emit progressChanged(progress);
}

void Router::setStatus(RouteStatus status) {
    {
        std::lock_guard lock(m_mutex);
        m_status = status;
    }
    emit statusChanged(status);
}

void Router::setDestinations(std::vector<RouteWaypoint> waypoints, bool async) {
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
    setDestinations(std::move(next), async);
}

void Router::removeNthWaypoint(int index, bool async) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_waypoints.size()) return;
    std::vector<RouteWaypoint> next = m_waypoints;
    next.erase(next.begin() + index);
    setDestinations(std::move(next), async);
}

void Router::cancel() {
    if (m_canceled) m_canceled->store(true, std::memory_order_relaxed);
    m_canceled.reset();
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

    const RouteRequest request = makeRequest();
    const std::shared_ptr<const RouteGraph> g = RouteGraph::build(m_mapset.maps(MapUse::Route), request);
    if (!g) {
        applyEmptyRoute(RouteStatus::NotFound);
        return;
    }
    applyRoute(prepare(RouteSolver(g, request).solve().route, g.get()), g);
}

RouteRequest Router::makeRequest() {
    m_start = *m_position;
    return {
        .pro = m_pro,
        .start = m_start,
        .waypoints = m_waypoints,
        .profile = *m_profile,
        .options = m_options,
        .penalties = m_penalties};
}

void Router::triggerUpdate(Reason reason, bool rebuildGraph, bool async) {
    m_pending = std::max(m_pending.value_or(reason), reason);
    if (!async) {
        computeSync();
        return;
    }

    /* this may replace a calculation that would have made a new graph, the old one is for other destinations then */
    rebuildGraph |= m_graphOutdated;
    m_graphOutdated = rebuildGraph;

    cancel();
    auto canceled = std::make_shared<std::atomic<bool>>(false);
    m_canceled = canceled;

    std::shared_ptr<const RouteGraph> existingGraph = rebuildGraph ? nullptr : graph();

    setStatus(rebuildGraph ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath);

    m_pool.start([this, canceled, existingGraph, maps = m_mapset.maps(MapUse::Route), request = makeRequest()] {
        if (canceled->load(std::memory_order_relaxed)) return;

        std::shared_ptr<const RouteGraph> g = existingGraph;
        if (!g) {
            g = RouteGraph::build(maps, request, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
        }

        RouteResult res = RouteSolver(g, request).solve(canceled.get()).route;
        if (canceled->load(std::memory_order_relaxed)) return;

        // If solving against a reused graph failed because vehicle moved outside graph bounds, rebuild once
        if (res.status == RouteStatus::NotFound && existingGraph) {
            g = RouteGraph::build(maps, request, canceled.get());
            if (!g || canceled->load(std::memory_order_relaxed)) return;
            res = RouteSolver(g, request).solve(canceled.get()).route;
            if (canceled->load(std::memory_order_relaxed)) return;
        }

        std::shared_ptr<const RouteLocator> route = prepare(std::move(res), g.get(), canceled.get());
        if (canceled->load(std::memory_order_relaxed)) return;
        QMetaObject::invokeMethod(
            this,
            [this, canceled, route = std::move(route), g = std::move(g)]() mutable {
                if (canceled->load(std::memory_order_relaxed)) return;
                if (m_canceled == canceled) m_canceled.reset();
                applyRoute(std::move(route), std::move(g));
            },
            Qt::QueuedConnection);
    });
}

std::shared_ptr<const RouteLocator> Router::prepare(
    RouteResult route, const RouteGraph *graph, const std::atomic<bool> *canceled) {
    route.number = ++m_lastNumber;
    route.maneuvers = find_maneuvers(route, graph, canceled);
    return std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(route)));
}

void Router::applyRoute(std::shared_ptr<const RouteLocator> locator, std::shared_ptr<const RouteGraph> newGraph) {
    const std::shared_ptr<const RouteResult> route = locator->route();
    m_graphOutdated = false;
    m_pending.reset();
    m_follower = RouteFollower(locator, m_start);
    /* the vehicle has moved during the calculation */
    const bool hasLeft = !route->segments.empty() && m_position && *m_position != m_start &&
                         m_follower.update(*m_position) == RouteFollower::State::Left;
    {
        std::lock_guard lock(m_mutex);
        /* the old ones are destroyed later, without the lock */
        m_graph.swap(newGraph);
        m_locator.swap(locator);
        m_progress = m_follower.progress();
        m_status = route->status;
    }
    emit statusChanged(route->status);
    /* Who gets a signal may set another destination or position right away. That was already told to everybody then,
     * and nobody may get the older one after it. */
    if (result() == route) emit routeChanged(route);
    const RouteState current = state();
    if (current.route != route || route->segments.empty()) return;
    /* it is shown until there is a better one, but the next maneuver may be far behind the vehicle */
    if (hasLeft && !m_pending && m_profile)
        triggerUpdate(Reason::LeftRoute, false, true);
    else
        emit progressChanged(current.progress);
}

void Router::applyEmptyRoute(RouteStatus status) {
    RouteResult empty;
    empty.pro = m_pro;
    empty.status = status;
    empty.waypoints = m_waypoints;
    applyRoute(prepare(std::move(empty), nullptr), nullptr);
}

std::shared_ptr<const RouteResult> Router::result() const {
    std::lock_guard lock(m_mutex);
    return m_locator->route();
}

RouteState Router::state() const {
    std::lock_guard lock(m_mutex);
    return {m_locator->route(), m_progress, m_status};
}

std::shared_ptr<const RouteGraph> Router::graph() const {
    std::lock_guard lock(m_mutex);
    return m_graph;
}

bool Router::contains(const ItemRef &item) const {
    std::lock_guard lock(m_mutex);
    return m_locator->isAhead(item, m_progress);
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

    if (m_position->street && legEnd.item.map && *m_position->street != legEnd.item) return 0;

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
