#include "core/route_alternatives.h"

#include <algorithm>
#include <utility>

namespace {

/** The node that a segment of a route leads to. The last one of a leg ends before it. */
uint32_t end_node(const RouteGraph &graph, uint32_t edge, int direction) {
    return direction > 0 ? graph.edges[edge].endNode : graph.edges[edge].startNode;
}

std::unordered_set<uint32_t> edges_of(const RouteSolver::Solution &solution) {
    return {solution.edges.begin(), solution.edges.end()};
}

}  // namespace

RouteAlternatives::RouteAlternatives(
    std::shared_ptr<RouteSolver> solver, const RouteSolver::Solution &first, bool isBest)
    : m_solver(std::move(solver)),
      m_known(m_solver->request().options.avoid, describe(first)),
      m_first(edges_of(first)),
      m_isBest(isBest) {}

RouteWay RouteAlternatives::describe(const RouteSolver::Solution &solution) const {
    const RouteResult &route = solution.route;
    RouteWay ret{
        .length = route.totalDistance, .time = route.totalTime, .cost = route.cost, .roads = route.roadLengths};
    ret.parts.reserve(solution.edges.size());
    for (std::size_t i = 0; i < solution.edges.size(); ++i) {
        const RouteSegment &segment = route.segments[i];
        ret.parts.push_back(
            {.street = solution.edges[i],
             .end = end_node(m_solver->graph(), solution.edges[i], segment.direction),
             .leg = segment.legIndex,
             .length = segment.length,
             .cost = segment.routeCost});
    }
    return ret;
}

void RouteAlternatives::makeExpensive(const std::unordered_set<uint32_t> &edges) {
    const RouteGraph &graph = m_solver->graph();
    m_extra.resize(graph.edges.size());
    for (const uint32_t edge : edges) {
        m_extra[edge].percent += KnownRoutes::used;
        m_extra[edge].fixed = 0;
    }
    const int leaving = static_cast<int>(m_known.leaving());
    for (const uint32_t edge : edges) {
        for (const uint32_t node : {graph.edges[edge].startNode, graph.edges[edge].endNode}) {
            for (uint32_t i = graph.edgeOffsets[node]; i < graph.edgeOffsets[node + 1]; ++i) {
                RouteSolver::ExtraCost &next = m_extra[graph.halfEdges[i].edgeIdx];
                if (next.percent == 0) next.fixed = leaving;
            }
        }
    }
}

std::optional<RouteResult> RouteAlternatives::next(const std::atomic<bool> *canceled) {
    /* there are no streets on the route if the vehicle drives cross-country */
    if (m_first.empty()) return std::nullopt;
    if (m_isBest && m_extra.empty()) makeExpensive(m_first);
    while (m_attempts < KnownRoutes::max_attempts) {
        ++m_attempts;
        RouteSolver::Solution solution = m_solver->solve(canceled, m_extra);
        if (canceled && canceled->load(std::memory_order_relaxed)) return std::nullopt;
        if (solution.route.status != RouteStatus::Done) return std::nullopt;
        solution.route.isUsual = m_extra.empty();

        const RouteWay way = describe(solution);
        const bool isUseful = m_known.isUseful(way);
        if (m_extra.empty()) makeExpensive(m_first);
        makeExpensive(edges_of(solution));
        if (!isUseful) continue;
        m_known.add(way);
        return std::move(solution.route);
    }
    return std::nullopt;
}

std::vector<RouteSolver::ExtraCost> RouteAlternatives::stayOn(
    const RouteResult &route, const RouteGraph &graph, int percent) {
    std::unordered_set<ItemRef, ItemRefHash> streets;
    for (const RouteSegment &segment : route.segments) streets.insert(segment.item);
    std::vector<RouteSolver::ExtraCost> ret(graph.edges.size());
    for (std::size_t i = 0; i < ret.size(); ++i) {
        if (!streets.contains(graph.edges[i].item)) ret[i].percent = percent;
    }
    return ret;
}
