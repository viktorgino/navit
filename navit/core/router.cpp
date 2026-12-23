#include "core/router.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <utility>

#include <QMetaObject>

#include "core/geometry.h"
#include "core/route_alternatives.h"
#include "core/route_details.h"
#include "core/route_solver.h"
#include "core/tracking.h"

namespace {

/** How far the vehicle has to drive in meters before another route is looked for, if there was none */
constexpr double kRetryDistance = 100.0;
/** How much better another route has to be in percent before it replaces the one that the driver has chosen */
constexpr int kStayOnChosen = 50;
/** The same when the vehicle has left it. Coming back is good, but the driver may have changed his mind. */
constexpr int kReturnToChosen = 20;
/** How much farther a route on new maps may be from the vehicle or from a destination than the last one, in meters.
 * There is always a closest street, but it can be in the next town if the right one isn't on these maps. */
constexpr double kMaxFarther = 200;

}  // namespace

struct Router::Task {
    std::vector<Map> maps;
    RouteRequest request;
    std::shared_ptr<const RouteGraph> graph;   /**< `nullptr` to make a new one */
    std::shared_ptr<const RouteResult> chosen; /**< Stay on this one, if there is one */
    int stay = 0;                              /**< See RouteAlternatives::stayOn() */
    bool wantsAlternatives = false;
};

struct Router::Calculated {
    std::shared_ptr<const RouteLocator> route;
    std::shared_ptr<const RouteGraph> graph;
    std::shared_ptr<RouteAlternatives> alternatives; /**< `nullptr` if they aren't wanted */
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

void Router::setMaps(MapCollection maps) {
    m_maps = std::move(maps);
    dropGraph();
    if (m_position && m_position->street && !m_maps.contains(m_position->street->map)) {
        m_position->street.reset();
        m_position->streetDirection = 0;
        m_position->confidence = 0;
        m_position->lostStreet = true;
    }
    /* the choice stays if the new maps have all of its streets */
    if (m_chosen && !std::ranges::all_of(m_chosen->segments, [this](const RouteSegment &segment) {
            return m_maps.contains(segment.item.map);
        }))
        m_chosen.reset();
    m_wantsAlternatives = true;
    m_others.clear();
    if (updateRoutes()) emit routesChanged();
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Maps, true, true);
}

void Router::dropGraph() {
    std::shared_ptr<const RouteGraph> old;
    {
        std::lock_guard lock(m_mutex);
        m_graph.swap(old);
    }
    /* the one of a long route takes some 10 ms, that would be a jerk */
    if (old) m_pool.start([graph = std::move(old)] {});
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
    /* how far the end of a leg is from its destination */
    const auto distances = [this](const RouteResult &r) {
        std::vector<double> ret(m_waypoints.size(), 0);
        for (const RouteSegment &segment : r.segments) {
            const auto leg = static_cast<std::size_t>(segment.legIndex);
            if (leg >= ret.size() || segment.coords.empty()) continue;
            const RouteWaypoint &place = m_waypoints[leg];
            ret[leg] = map_distance(m_pro, segment.coords.back(), convert_projection(place.point, place.pro, m_pro));
        }
        return ret;
    };
    return !std::ranges::equal(distances(route), distances(*last.route), std::not_fn(isFarther));
}

void Router::setProjection(projection pro) {
    if (m_pro == pro) return;
    m_pro = pro;
    dropGraph();
    startAgain();
}

void Router::setProfile(const VehicleProfile *profile) {
    if (profile)
        m_profile = *profile;
    else
        m_profile.reset();
    dropGraph();
    startAgain();
}

void Router::startAgain() {
    m_chosen.reset();
    m_wantsAlternatives = true;
    if (!m_waypoints.empty() && m_position && m_profile) triggerUpdate(Reason::Request, true, true);
}

void Router::setOptions(const RouteOptions &options, bool async) {
    if (m_options == options) return;
    const bool needsMoreStreets = RouteGraph::hasMoreStreets(options) && !RouteGraph::hasMoreStreets(m_options);
    m_options = options;
    m_chosen.reset();
    m_wantsAlternatives = true;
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
    position.lostStreet = !position.street && isOnOldMaps(*result());
    updatePosition(position, async);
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
            if (m_pending == Reason::LeftRoute && !wantsAlternatives()) {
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
        /* there is also a route if none was found on new maps, see setMaps() */
        if ((status == RouteStatus::Done || status == RouteStatus::NotFound) && m_follower.update(position) != Left) {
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
    m_chosen.reset();
    m_wantsAlternatives = true;
    changeDestinations(std::move(waypoints), async);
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
    if (reached == 1 && !next.empty() && isOnOldMaps(*result()))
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

/** The next route starts at the current position */
Router::Task Router::makeTask(bool rebuildGraph) {
    m_start = *m_position;
    return {
        .maps = m_maps.maps(MapUse::Route),
        .request =
            {.pro = m_pro,
             .start = m_start,
             .waypoints = m_waypoints,
             .profile = *m_profile,
             .options = m_options,
             .penalties = m_penalties},
        .graph = rebuildGraph ? nullptr : graph(),
        .chosen = m_chosen,
        .stay = m_pending == Reason::LeftRoute ? kReturnToChosen : kStayOnChosen,
        .wantsAlternatives = wantsAlternatives(),
    };
}

Router::Calculated Router::calculate(const Task &task, const std::atomic<bool> *canceled) {
    const auto isCanceled = [&] { return canceled && canceled->load(std::memory_order_relaxed); };
    Calculated ret;
    ret.graph = task.graph;
    std::shared_ptr<RouteSolver> solver;
    RouteSolver::Solution solution;
    const auto solve = [&] {
        solver = std::make_shared<RouteSolver>(ret.graph, task.request);
        std::vector<RouteSolver::ExtraCost> extra;
        if (task.chosen) extra = RouteAlternatives::stayOn(*task.chosen, *ret.graph, task.stay);
        solution = solver->solve(canceled, extra);
    };
    if (ret.graph) solve();
    /* the vehicle may be outside of the graph that was made for another start, or its street only seems to be
     * unconnected because the small ones around it are missing */
    const auto isOutside = [&] {
        return solution.route.status == RouteStatus::NotFound ||
               (solution.otherStart && !ret.graph->isDetailed(task.request.start.point));
    };
    if (!isCanceled() && (!ret.graph || isOutside())) {
        ret.graph = RouteGraph::build(task.maps, task.request, canceled);
        if (ret.graph) solve();
    }
    if (isCanceled()) return ret;
    if (task.wantsAlternatives && solution.route.status == RouteStatus::Done)
        ret.alternatives = std::make_shared<RouteAlternatives>(solver, solution, !task.chosen);
    ret.route = prepare(std::move(solution.route), ret.graph.get(), canceled);
    return ret;
}

void Router::triggerUpdate(Reason reason, bool rebuildGraph, bool async) {
    if (reason == Reason::Costs && isOnOldMaps(*result())) reason = Reason::Maps;
    m_pending = std::max(m_pending.value_or(reason), reason);
    /* the driver hasn't seen them yet, or he can still choose one */
    if (m_alternativesCanceled || (reason == Reason::Costs && !m_others.empty())) m_wantsAlternatives = true;
    if (reason == Reason::Request) {
        m_others.clear();
        if (updateRoutes()) emit routesChanged();
    }
    if (!async) {
        computeSync();
        return;
    }

    /* this may replace a calculation that would have made a new graph, the old one is for other destinations then */
    rebuildGraph |= m_graphOutdated;
    m_graphOutdated = rebuildGraph;

    cancel();
    const auto canceled = std::make_shared<std::atomic<bool>>(false);
    m_canceled = canceled;
    setStatus(rebuildGraph ? RouteStatus::BuildingGraph : RouteStatus::BuildingPath);

    m_pool.start([this, canceled, task = makeTask(rebuildGraph)] {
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

std::shared_ptr<const RouteLocator> Router::prepare(
    RouteResult route, const RouteGraph *graph, const std::atomic<bool> *canceled) {
    route.number = ++m_lastNumber;
    if (graph) add_route_details(route, *graph, canceled);
    route.maneuvers = find_maneuvers(route);
    return std::make_shared<const RouteLocator>(std::make_shared<const RouteResult>(std::move(route)));
}

void Router::applyRoute(Calculated calculated, bool async) {
    const std::shared_ptr<const RouteResult> route = calculated.route->route();
    m_graphOutdated = false;
    const bool isForMaps = std::exchange(m_pending, std::nullopt) == Reason::Maps;
    m_others.clear();
    {
        std::lock_guard lock(m_mutex);
        /* the old one is destroyed later, without the lock */
        m_graph.swap(calculated.graph);
    }
    if (isForMaps && hasPath() && (route->status == RouteStatus::NotFound || leadsElsewhere(*route))) {
        {
            std::lock_guard lock(m_mutex);
            m_outdated = true;
        }
        const bool hasOtherRoutes = updateRoutes();
        setStatus(RouteStatus::NotFound);
        if (hasOtherRoutes) emit routesChanged();
        return;
    }
    /* it shouldn't keep maps open that aren't used any more, and the new route is like it or better */
    if (m_chosen && isOnOldMaps(*m_chosen)) m_chosen = route->segments.empty() ? nullptr : route;
    RouteFollower follower(calculated.route, m_start);
    /* the vehicle has moved during the calculation */
    const bool hasLeft = !route->segments.empty() && m_position && *m_position != m_start &&
                         follower.update(*m_position) == RouteFollower::State::Left;
    if (!useRoute(std::move(calculated.route), std::move(follower)) || route->segments.empty()) return;
    /* it is shown until there is a better one, but the next maneuver may be far behind the vehicle */
    if (hasLeft && !m_pending && m_profile) {
        triggerUpdate(Reason::LeftRoute, false, true);
        return;
    }
    emit progressChanged(state().progress);
    if (calculated.alternatives && !m_pending && result() == route)
        findAlternatives(std::move(calculated.alternatives), async);
}

bool Router::useRoute(std::shared_ptr<const RouteLocator> locator, RouteFollower follower) {
    const std::shared_ptr<const RouteResult> route = locator->route();
    const bool isOld = isOnOldMaps(*route);
    m_follower = std::move(follower);
    {
        std::lock_guard lock(m_mutex);
        m_outdated &= isOld;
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
    applyRoute({.route = prepare(std::move(empty), nullptr), .graph = nullptr, .alternatives = nullptr}, false);
}

void Router::findAlternatives(std::shared_ptr<RouteAlternatives> alternatives, bool async) {
    m_wantsAlternatives = false;
    if (!async) {
        for (int i = 0; i < m_alternatives; ++i) {
            std::optional<RouteResult> route = alternatives->next();
            if (!route) break;
            addAlternative(prepare(std::move(*route), &alternatives->graph()));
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
            std::optional<RouteResult> route = alternatives->next(canceled.get());
            if (!route) break;
            post([this, locator = prepare(std::move(*route), &alternatives->graph(), canceled.get())] {
                addAlternative(locator);
            });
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

void Router::followAlternatives(const RoutePosition &position) {
    const std::size_t left = std::erase_if(m_others, [&](Alternative &alternative) {
        return alternative.follower.update(position) == RouteFollower::State::Left;
    });
    if (left && updateRoutes()) emit routesChanged();
}

bool Router::updateRoutes() {
    std::vector<std::shared_ptr<const RouteResult>> routes;
    const std::shared_ptr<const RouteResult> current = result();
    if (m_pending != Reason::Request && !current->segments.empty()) {
        routes.push_back(current);
        for (const Alternative &alternative : m_others) routes.push_back(alternative.locator->route());
        std::ranges::stable_sort(routes, {}, &RouteResult::cost);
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
        std::ranges::find_if(m_others, [&](const Alternative &a) { return a.locator->route() == *route; });
    if (*route != result() && other == m_others.end()) return false;
    m_chosen = route == all.begin() ? nullptr : *route;

    if (*route != result()) {
        Alternative next = *other;
        if (m_pending == Reason::LeftRoute) {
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
    return {m_locator->route(), m_progress, m_status, m_outdated};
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

    /* the streets of other maps can't be compared, the vehicle follows the old route until there is a new one then */
    if (m_position->street && find_map(m_locator->route()->maps, m_position->street->map) &&
        *m_position->street != legEnd.item)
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
