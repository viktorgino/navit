#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <QObject>
#include <QString>
#include <QThreadPool>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "core/route_graph.h"
#include "core/route_options.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

struct TrackingUpdate;

/**
 * @brief The current route together with the position on it, see Router::state()
 */
struct RouteState {
    std::shared_ptr<const RouteResult> route; /**< Is never `nullptr`, but it may have no segments */
    RouteProgress progress;                   /**< Of this route */
    /** The one of the route, or `BuildingGraph` or `BuildingPath` while a new one is being calculated */
    RouteStatus status = RouteStatus::NoDestination;
};

/**
 * @brief Async cancellable C++20 shortest-path router replacing legacy route.c + fib-1.1
 *
 * Graph building and A* pathfinding run on a dedicated background worker thread (QThreadPool max=1)
 * with immediate atomic cancellation when destinations, profile or traffic change. New positions don't cancel it: when
 * the route is ready it is followed from where the vehicle is then.
 * Synchronous computeSync() is also provided for deterministic tests.
 *
 * A route is shared by all readers and never changes. As long as the vehicle follows it, a new position only changes
 * the RouteProgress, which costs the same for short and long routes. RouteFollower decides when it has left the route.
 */
class NAVIT_CORE_EXPORT Router : public QObject {
    Q_OBJECT

   public:
    explicit Router(int destinationDistance = 50, QObject *parent = nullptr);
    ~Router() override;

    void setMapSet(MapSet mapset);
    void setProjection(projection pro);
    void setProfile(const VehicleProfile *profile);
    const VehicleProfile *profile() const { return m_profile ? &*m_profile : nullptr; }

    /** Use streets that the driver wants to avoid only if it is necessary, also for the current destinations */
    void setOptions(const RouteOptions &options, bool async = true);
    const RouteOptions &options() const { return m_options; }

    void setDestinationDistance(int meters) { m_destinationDistance = meters; }
    int destinationDistance() const { return m_destinationDistance; }
    projection routeProjection() const { return m_pro; }

    /** Set or replace traffic penalties (triggers async reroute if they changed and a destination is active) */
    void setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async = true);
    void clearTrafficPenalties(bool async = true);

    /** Put the vehicle somewhere else. If that isn't on the route, a new one is calculated at once. */
    void setPosition(Point2i pos, projection pro, bool async = true);

    /** Set the position that the vehicle has reported, usually matched to a street by Tracking. A new route is only
     * calculated if the vehicle has certainly left the current one, see RouteFollower. */
    void setPositionFromTracking(const TrackingUpdate &update, bool async = true);

    /** Set destinations (empty clears the route) */
    void setDestinations(std::vector<RouteWaypoint> waypoints, bool async = true);
    void setDestination(const RouteWaypoint &waypoint, bool async = true);
    void appendDestination(const RouteWaypoint &waypoint, bool async = true);
    void removeWaypoint(bool async = true);
    void removeNthWaypoint(int index, bool async = true);

    /** Cancel any in-flight background route computation */
    void cancel();

    /** Wait for any in-flight background calculation to finish (mainly for tests/shutdown) */
    void waitForIdle();

    /** Compute the current route synchronously and update result() immediately */
    void computeSync();

    /** The latest route, can be called from any thread. Is never `nullptr`, but it may have no segments. */
    std::shared_ptr<const RouteResult> result() const;

    /** The latest route and the position on it, can be called from any thread */
    RouteState state() const;

    /** Latest CSR graph (may be nullptr if no route graph has been built yet) */
    std::shared_ptr<const RouteGraph> graph() const;

    /** Whether a route graph is currently built */
    bool hasGraph() const { return graph() != nullptr; }

    /** Whether a street is part of the current route, and the vehicle hasn't left it behind */
    bool contains(const ItemRef &item) const;

    /**
     * @brief Check if the vehicle reached the next waypoint or final destination
     * @return 0 = not reached, 1 = intermediate waypoint reached, 2 = final destination reached
     */
    int destinationReached() const;

    int destinationCount() const;
    std::vector<RouteWaypoint> destinations() const;
    QString destinationDescription(int index) const;
    bool hasPath() const;
    bool isRunning() const { return m_canceled != nullptr; }

   signals:
    /** The calculation of a route was started, or there is a new one. Is emitted before routeChanged(). It is also
     * `Done` without another route if the vehicle comes back to the current one during the calculation. */
    void statusChanged(RouteStatus status);
    /** There is another route, or none any more. The position on it follows with progressChanged(). */
    void routeChanged(const std::shared_ptr<const RouteResult> &route);
    /** There is a new position on the current route. Isn't emitted if the route has no segments, or if the vehicle had
     * already left it when it was ready. Another one is calculated then. */
    void progressChanged(const RouteProgress &progress);

   private:
    /** Why a new route is calculated, the most important reason is the last one */
    enum class Reason {
        LeftRoute, /**< The current route would be fine if the vehicle came back */
        Costs,     /**< The current route leads to the destinations, but there may be a better one */
        Request,   /**< The current route is for something else */
    };

    QThreadPool m_pool;
    std::shared_ptr<std::atomic<bool>> m_canceled;

    MapSet m_mapset;
    projection m_pro = projection_mg;
    std::optional<VehicleProfile> m_profile;
    RouteOptions m_options;
    int m_destinationDistance = 50;

    std::optional<RoutePosition> m_position; /**< The latest one of the vehicle */
    RoutePosition m_start;                   /**< Where the last calculation has started */
    std::optional<Reason> m_pending;         /**< There is no route for this yet */
    std::vector<RouteWaypoint> m_waypoints;
    std::vector<RouteTrafficPenalty> m_penalties;
    bool m_graphOutdated = false; /**< A new graph was requested, but the calculation hasn't finished yet */

    mutable std::mutex m_mutex;
    std::shared_ptr<const RouteGraph> m_graph;
    std::shared_ptr<const RouteLocator> m_locator; /**< Has the current route, is never `nullptr` */
    RouteProgress m_progress;
    RouteStatus m_status = RouteStatus::NoDestination;

    RouteFollower m_follower; /**< Of the current route, only used by the thread of the router */

    std::atomic<uint64_t> m_lastNumber = 0; /**< The last RouteResult::number */

    void updatePosition(const RoutePosition &position, bool async);
    void setProgress(const RouteProgress &progress);
    void setStatus(RouteStatus status);
    void triggerUpdate(Reason reason, bool rebuildGraph, bool async);
    /** Everything for a route from the current position. This is where the last calculation has started then. */
    RouteRequest makeRequest();
    /** Find the maneuvers of a route and make it ready to be shared, on any thread. Reads from the map. */
    std::shared_ptr<const RouteLocator> prepare(
        RouteResult route, const RouteGraph *graph, const std::atomic<bool> *canceled = nullptr);
    void applyRoute(std::shared_ptr<const RouteLocator> locator, std::shared_ptr<const RouteGraph> newGraph);
    void applyEmptyRoute(RouteStatus status);
};
