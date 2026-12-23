#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "core/coordinates.h"
#include "core/item_type.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/route_follower.h"
#include "core/route_options.h"
#include "core/vehicle_profile.h"
#include "navit_core_export.h"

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

    std::vector<Map> maps; /**< The streets belong to them, they aren't closed as long as the graph exists */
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

    std::vector<CoordRect> detailedAreas; /**< Where it has the small streets, too */

    static uint64_t packCoord(Point2i p) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(p.x)) << 32) | static_cast<uint32_t>(p.y);
    }

    bool hasRestrictions(uint32_t node) const { return restrictionOffsets[node] != restrictionOffsets[node + 1]; }

    /** Return whether moving from prevNode -> viaNode -> nextNode is permitted by turn restrictions */
    bool isTurnAllowed(uint32_t prevNode, uint32_t viaNode, uint32_t nextNode) const;

    /** Whether the graph has all streets around a place */
    bool isDetailed(Point2i place) const;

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
