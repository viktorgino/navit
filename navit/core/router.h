#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QThreadPool>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

struct TrackingUpdate;

/**
 * @brief Status of route calculation (integer values align with legacy attr_route_status)
 */
enum class RouteStatus {
    NoDestination = 0,
    DestinationSet = 1,
    NotFound = 3,
    BuildingPath = 5,
    BuildingGraph = 13,
    DoneNew = 17,
    DoneIncremental = 33,
};

/**
 * @brief A destination or intermediate waypoint along a route
 */
struct RouteWaypoint {
    Point2i point{};
    projection pro = projection_mg;
    QString description;

    bool operator==(const RouteWaypoint &) const = default;
};

/**
 * @brief Optional traffic distortion applied to a specific road item
 */
struct RouteTrafficPenalty {
    ItemRef item;
    int delay = 0;       /**< Extra travel delay in tenths of a second */
    int maxspeed = 0;    /**< Capped speed in km/h (0 = no speed cap) */
    bool closed = false; /**< True if the segment is impassable */
    int direction = 0;   /**< +1 = forward only, -1 = reverse only, 0 = both directions */
};

/**
 * @brief One street segment in a solved route
 */
struct RouteSegment {
    ItemRef item;
    PointList coords;     /**< Ordered polyline coordinates in result.pro */
    int length = 0;       /**< Segment length in meters */
    int duration = 0;     /**< Estimated travel time in tenths of a second (upstream ETA model) */
    int routeCost = 0;    /**< Routing cost in tenths of a second (using roadprofile route_weight) */
    int speedLimit = -1;  /**< Road maxspeed in km/h, -1 if unknown */
    int flags = 0;        /**< Street AF_* flags */
    int direction = 1;    /**< +1 = forward along street item, -1 = reverse */
    int legIndex = 0;     /**< 0-based waypoint leg this segment belongs to */
    uint32_t edgeIdx = 0; /**< Index into RouteGraph::edges (when backed by a graph) */
};

/**
 * @brief Complete output of a route computation
 */
struct RouteResult {
    RouteStatus status = RouteStatus::NoDestination;
    projection pro = projection_mg;
    std::vector<RouteSegment> segments;
    std::vector<PointList> geometry; /**< Contiguous polylines for direct 2D/3D rendering */
    int totalDistance = 0;           /**< Total remaining distance in meters */
    int totalTime = 0;               /**< Total remaining ETA in tenths of a second */
    bool startReverse = false;       /**< True if the route starts opposite the vehicle's street direction */
    Point2i startPos{};
    std::vector<RouteWaypoint> waypoints;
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

    /** Build a compact CSR road graph from file maps for the given waypoints and profile */
    static std::shared_ptr<RouteGraph> build(
        const std::vector<Map> &maps, const std::vector<Point2i> &points, projection pro, const VehicleProfile &profile,
        const std::atomic<bool> *canceled = nullptr);
};

/**
 * @brief Async cancellable C++20 shortest-path router replacing legacy route.c + fib-1.1
 *
 * Graph building and A* pathfinding run on a dedicated background worker thread (QThreadPool max=1)
 * with immediate atomic cancellation when destinations, profile, or off-route position change.
 * Synchronous computeSync() is also provided for deterministic tests.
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
    void setDestinationDistance(int meters) { m_destinationDistance = meters; }
    int destinationDistance() const { return m_destinationDistance; }
    projection routeProjection() const { return m_pro; }

    /** Set or replace traffic penalties (triggers async reroute if a destination is active) */
    void setTrafficPenalties(std::vector<RouteTrafficPenalty> penalties, bool async = true);
    void clearTrafficPenalties(bool async = true);

    /** Set current vehicle position from a raw coordinate */
    void setPosition(Point2i pos, projection pro, bool async = true);

    /** Set current vehicle position from Tracking (matched street + direction) */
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
    RouteResult computeSync();

    /** Thread-safe snapshot of the latest route result */
    RouteResult result() const;

    /** Latest CSR graph (may be nullptr if no route graph has been built yet) */
    std::shared_ptr<const RouteGraph> graph() const;

    /** Whether a route graph is currently built */
    bool hasGraph() const { return graph() != nullptr; }

    /** Whether the current route contains the given street item */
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

    /** Compute effective routing speed (using route_weight) or 0 if impassable */
    static int segmentWeightSpeed(
        const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty = nullptr);

    /** Compute effective ETA speed (upstream model: actual vehicle speed capped by limits) or 0 if impassable */
    static int segmentEtaSpeed(
        const VehicleProfile &profile, const RouteGraph::EdgeData &edge, const RouteTrafficPenalty *penalty = nullptr);

    /** Pure function solving a route on an existing graph (safe on any thread) */
    static RouteResult solve(
        const RouteGraph &graph, Point2i startPos, std::optional<ItemRef> startItem, int startStreetDirection,
        const std::vector<RouteWaypoint> &waypoints, const VehicleProfile &profile,
        const std::vector<RouteTrafficPenalty> &penalties = {}, const std::atomic<bool> *canceled = nullptr);

   signals:
    void statusChanged(RouteStatus status);
    void routeUpdated(const RouteResult &result);

   private:
    struct ItemRefHash {
        std::size_t operator()(const ItemRef &r) const noexcept {
            const std::size_t h1 = std::hash<int>{}(r.id_hi);
            const std::size_t h2 = std::hash<int>{}(r.id_lo);
            const std::size_t h3 = std::hash<void *>{}(r.map);
            return h1 ^ (h2 << 1) ^ (h3 << 2);
        }
    };

    struct StartState {
        bool valid = false;
        Point2i pos{};
        std::optional<ItemRef> item;
        int streetDirection = 0;
    };

    QThreadPool m_pool;
    std::shared_ptr<std::atomic<bool>> m_canceled;

    MapSet m_mapset;
    projection m_pro = projection_mg;
    std::optional<VehicleProfile> m_profile;
    int m_destinationDistance = 50;

    StartState m_start;
    std::vector<RouteWaypoint> m_waypoints;
    std::vector<RouteTrafficPenalty> m_penalties;

    mutable std::mutex m_mutex;
    std::shared_ptr<const RouteGraph> m_graph;
    RouteResult m_result;
    std::unordered_set<ItemRef, ItemRefHash> m_routeItems;

    void triggerUpdate(bool rebuildGraph, bool async);
    bool tryIncrementalUpdate();
    void applyResult(RouteResult res, std::shared_ptr<const RouteGraph> newGraph);
    void rebuildItemSetLocked();
};

Q_DECLARE_METATYPE(RouteStatus)
Q_DECLARE_METATYPE(RouteResult)
