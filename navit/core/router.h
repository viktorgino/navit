#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QString>
#include <QThreadPool>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "core/route_options.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

struct TrackingUpdate;

/**
 * @brief Optional traffic distortion applied to a specific road item
 */
struct RouteTrafficPenalty {
    ItemRef item;
    int delay = 0;       /**< Extra travel delay in tenths of a second */
    int maxspeed = 0;    /**< Capped speed in km/h (0 = no speed cap) */
    bool closed = false; /**< True if the segment is impassable */
    int direction = 0;   /**< +1 = forward only, -1 = reverse only, 0 = both directions */

    bool operator==(const RouteTrafficPenalty &) const = default;
};

/**
 * @brief Everything that a route depends on, except for the maps
 */
struct RouteRequest {
    projection pro = projection_mg; /**< Of the start and of the route */
    RoutePosition start = {};
    std::vector<RouteWaypoint> waypoints = {};
    VehicleProfile profile = {};
    RouteOptions options = {};
    std::vector<RouteTrafficPenalty> penalties = {};

    /** The start and the waypoints */
    std::vector<Point2i> points() const;
};

/**
 * @brief Compact CSR (Compressed Sparse Row) road graph for embedded-friendly routing
 */
struct NAVIT_CORE_EXPORT RouteGraph {
    struct SizeWeightLimit {
        int width = -1;
        int height = -1;
        int length = -1;
        int weight = -1;
        int axleWeight = -1;
    };

    struct EdgeData {
        ItemRef item;
        uint32_t startNode = 0;
        uint32_t endNode = 0;
        int length = 0;
        int flags = 0;
        int maxspeed = -1;
        int dangerousGoods = 0;
        int offset = 1;
        std::optional<SizeWeightLimit> sizeWeight;
        uint32_t coordOffset = 0;
        uint32_t coordCount = 0;
    };

    struct HalfEdge {
        uint32_t toNode = 0;
        uint32_t edgeIdx = 0;
        int8_t dir = 1; /**< +1 = start->end, -1 = end->start */
    };

    struct TurnRestriction {
        uint32_t fromNode = 0;
        uint32_t toNode = 0;
        bool isOnly = false; /**< false = forbidden ('no'), true = mandatory ('only') */
    };

    projection pro = projection_mg;
    std::vector<Point2i> nodes;
    std::vector<Point2i> coordPool;
    std::vector<EdgeData> edges;

    // CSR adjacency per node u: halfEdges[edgeOffsets[u] .. edgeOffsets[u+1])
    std::vector<uint32_t> edgeOffsets;
    std::vector<HalfEdge> halfEdges;

    // CSR turn restrictions per via-node u: restrictions[restrictionOffsets[u] .. restrictionOffsets[u+1])
    std::vector<uint32_t> restrictionOffsets;
    std::vector<TurnRestriction> restrictions;

    // Turn-restriction expanded state table:
    // Unrestricted nodes use stateId == nodeId.
    // Restricted nodes allocate one state per incident half-edge starting at restrictedStateBase[u].
    std::vector<uint32_t> restrictedStateBase;
    std::vector<uint32_t> stateNode;
    std::vector<uint32_t> statePrevNode;
    uint32_t totalStates = 0;

    std::unordered_map<uint64_t, uint32_t> coordToNode;

    static uint64_t packCoord(Point2i p) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(p.x)) << 32) | static_cast<uint32_t>(p.y);
    }

    bool hasRestrictions(uint32_t node) const { return restrictionOffsets[node] != restrictionOffsets[node + 1]; }

    /** Return whether moving from prevNode -> viaNode -> nextNode is permitted by turn restrictions */
    bool isTurnAllowed(uint32_t prevNode, uint32_t viaNode, uint32_t nextNode) const;

    /** Finalize CSR arrays and turn-restriction state tables after adding all nodes and edges */
    void finalize(const std::vector<std::tuple<uint32_t, uint32_t, uint32_t, bool>> &rawRestrictions);

    /**
     * @brief Build a compact CSR road graph from file maps
     *
     * It has the streets of VehicleProfile::route_depth, and some more if hasMoreStreets() says so.
     *
     * @return `nullptr` if it was canceled
     */
    static std::shared_ptr<RouteGraph> build(
        const std::vector<Map> &maps, const RouteRequest &request, const std::atomic<bool> *canceled = nullptr);

    /** Whether the largest streets aren't enough far away from the waypoints, because they are to be avoided */
    static bool hasMoreStreets(const RouteOptions &options);
};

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

    /** Compute effective routing speed (using route_weight) or 0 if impassable. What the driver wants to avoid isn't
     * slower, see RouteOptions::costFactor(). */
    static int segmentWeightSpeed(
        const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty = nullptr);

    /** Compute effective ETA speed (upstream model: actual vehicle speed capped by limits) or 0 if impassable */
    static int segmentEtaSpeed(
        const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty = nullptr);

    /** Pure function solving a route on an existing graph (safe on any thread) */
    static RouteResult solve(
        const RouteGraph &graph, const RouteRequest &request, const std::atomic<bool> *canceled = nullptr);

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
