#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/indexed_heap.h"
#include "core/item_type.h"
#include "core/route.h"
#include "core/route_graph.h"
#include "core/route_options.h"
#include "navit_core_export.h"

/**
 * @brief Finds the way with the lowest cost through a graph
 *
 * The streets of the start and the waypoints are only looked up once, and the memory for the search is kept. Can be
 * used by any thread, but only by one at a time.
 *
 * The start and the waypoints are on the closest street. Maps have many short pieces of streets without a connection to
 * the other ones, for example on car parks and behind gates, and some that can only be entered or only be left. If
 * there is no way because of that, the closest street that has one is used, and the route begins or ends some way from
 * the place. This isn't done for larger parts (#max_part_length) and not over a large distance (#max_other_distance),
 * so that there is no route to an island without a bridge or a ferry.
 */
class NAVIT_CORE_EXPORT RouteSolver {
   public:
    /** Unconnected streets are only left out if they are shorter than this together, in meters without ferries */
    static constexpr int max_part_length = 2000;
    /** How much farther away than the closest street the one that is used instead can be, in meters */
    static constexpr double max_other_distance = 1000;

    struct Solution {
        RouteResult route;
        std::vector<uint32_t> edges; /**< Index into RouteGraph::edges for each segment, empty without streets */
        bool otherStart = false;     /**< The route doesn't start at the closest street, because that isn't connected */
    };

    /** Makes a street less attractive for one calculation */
    struct ExtraCost {
        int percent = 0; /**< Of the cost of the street */
        int fixed = 0;   /**< In tenths of a second, for each time that the street is used */
    };

    RouteSolver(std::shared_ptr<const RouteGraph> graph, RouteRequest request);
    RouteSolver(const RouteSolver &) = delete;
    RouteSolver &operator=(const RouteSolver &) = delete;

    const RouteGraph &graph() const { return *m_graph; }
    const RouteRequest &request() const { return m_request; }

    /**
     * @brief Calculate a route
     *
     * @param canceled The result isn't complete if this was set
     * @param extra For each of RouteGraph::edges, or empty. It isn't part of the costs of the route that is found.
     */
    Solution solve(const std::atomic<bool> *canceled = nullptr, std::span<const ExtraCost> extra = {});

   private:
    /** Where a street is entered or left between its ends */
    struct Endpoint {
        uint32_t edge = 0;
        Point2i projected{};
        int segment = 0;   /**< Of the line of the edge */
        int fromStart = 0; /**< In meters from the start node of the edge */
        int toEnd = 0;     /**< In meters to the end node */
    };

    /** The penalties of a street, they belong to the request */
    struct Penalties {
        const RouteTrafficPenalty *forward = nullptr;
        const RouteTrafficPenalty *reverse = nullptr;
    };

    /** The best way to a state of the graph, see RouteGraph::stateNode */
    struct State {
        int cost = 0;
        uint32_t parent = 0; /**< The state before, or none if this is the first node */
        uint32_t edge = 0;   /**< How it is reached from there */
        int8_t direction = 0;
    };

    std::shared_ptr<const RouteGraph> m_graph;
    const RouteRequest m_request;
    std::unordered_map<ItemRef, Penalties, ItemRefHash> m_penalties;
    int m_max_speed = 0; /**< The highest RoadProfile::route_weight */
    /** Of the start and the waypoints, as far as they were looked up. Nothing if there is no street. */
    std::vector<std::optional<Endpoint>> m_endpoints;
    bool m_otherStart = false;          /**< See Solution::otherStart */
    std::span<const ExtraCost> m_extra; /**< Only during a calculation */
    std::vector<State> m_states;
    IndexedMinHeap m_heap;

    const RouteTrafficPenalty *penalty(const ItemRef &item, int direction) const;
    int weightSpeed(const RouteGraph::EdgeData &edge, int direction) const;
    int travelSpeed(const RouteGraph::EdgeData &edge, int direction) const;
    int cost(const RouteGraph::EdgeData &edge, int length, int direction) const;
    int searchCost(uint32_t edge, int length, int direction) const;
    const std::optional<Endpoint> &endpoint(std::size_t index);
    std::optional<Endpoint> findEndpoint(
        Point2i target, const std::optional<ItemRef> &street = std::nullopt, RoadKinds without = {}) const;
    std::optional<Endpoint> findDestination(Point2i target) const;
    Endpoint endpointAt(uint32_t edge, const ClosestPoint &place) const;
    /** The numbers of some edges */
    using Edges = std::unordered_set<uint32_t>;
    /**
     * @brief Find the streets that can be reached from a street, or from which it can be reached
     *
     * @param way 1 for the way from the street, -1 for the way to it
     * @return Nothing if they are longer than #max_part_length. The street itself is only part of it if the vehicle can
     * come back to it.
     */
    std::optional<Edges> smallPart(uint32_t edge, int way) const;
    /** @return `false` if it is certain that one can't drive from the place before to this one, or from here to the
     * next one. It isn't certain for a street in a large part, that may still be an island. */
    bool isConnected(std::size_t index, const Endpoint &endpoint) const;
    /** @return The closest street where isConnected() is true, nothing if there is none that is near enough */
    std::optional<Endpoint> findConnected(std::size_t index, Point2i target) const;
    void connectEndpoints(const std::vector<Point2i> &points);
    RouteSegment segment(uint32_t edge, PointList coords, int length, int direction, int leg) const;
    /**
     * @brief Add the way from one waypoint to the next one to a route
     *
     * @param direction How the vehicle arrives at the first one, and then at the next one
     * @return `false` if there is no way, or if it was canceled
     */
    bool solveLeg(
        const Endpoint &from, const Endpoint &to, int &direction, int leg, Solution &solution,
        const std::atomic<bool> *canceled);
};
