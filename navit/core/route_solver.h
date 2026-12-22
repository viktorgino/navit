#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/coordinates.h"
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
 */
class NAVIT_CORE_EXPORT RouteSolver {
   public:
    struct Solution {
        RouteResult route;
        std::vector<uint32_t> edges; /**< Index into RouteGraph::edges for each segment, empty without streets */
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
