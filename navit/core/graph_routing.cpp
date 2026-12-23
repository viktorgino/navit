#include "core/graph_routing.h"

#include <utility>

#include "core/route_alternatives.h"
#include "core/route_details.h"
#include "core/route_graph.h"
#include "core/route_solver.h"

namespace {

struct KeptGraph : RoutingBackend::Kept {
    std::shared_ptr<const RouteGraph> graph;

    explicit KeptGraph(std::shared_ptr<const RouteGraph> graph) : graph(std::move(graph)) {}

    bool fits(const RouteOptions &last, const RouteOptions &next) const override {
        return !RouteGraph::hasMoreStreets(next) || RouteGraph::hasMoreStreets(last);
    }
};

class MoreGraphRoutes : public RoutingBackend::MoreRoutes {
   public:
    explicit MoreGraphRoutes(RouteAlternatives alternatives) : m_alternatives(std::move(alternatives)) {}

    std::optional<RouteResult> next(const std::atomic<bool> *canceled) override {
        std::optional<RouteResult> ret = m_alternatives.next(canceled);
        if (ret) add_route_details(*ret, m_alternatives.graph(), canceled);
        return ret;
    }

   private:
    RouteAlternatives m_alternatives;
};

}  // namespace

RoutingBackend::Answer GraphRouting::calculate(const Task &task, const std::atomic<bool> *canceled) {
    const auto isCanceled = [&] { return canceled && canceled->load(std::memory_order_relaxed); };
    Answer ret;
    std::shared_ptr<const RouteGraph> graph;
    if (const auto kept = std::dynamic_pointer_cast<const KeptGraph>(task.kept)) {
        ret.kept = kept;
        graph = kept->graph;
    }
    std::shared_ptr<RouteSolver> solver;
    RouteSolver::Solution solution;
    const auto solve = [&] {
        solver = std::make_shared<RouteSolver>(graph, task.request);
        std::vector<RouteSolver::ExtraCost> extra;
        if (task.chosen) extra = RouteAlternatives::stayOn(*task.chosen, *graph, task.stay);
        solution = solver->solve(canceled, extra);
    };
    if (graph) solve();
    /* the vehicle may be outside of the graph that was made for another start, or its street only seems to be
     * unconnected because the small ones around it are missing */
    const auto isOutside = [&] {
        return solution.route.status == RouteStatus::NotFound ||
               (solution.otherStart && !graph->isDetailed(task.request.start.point));
    };
    if (!isCanceled() && (!graph || isOutside())) {
        graph = RouteGraph::build(m_maps, task.request, canceled);
        if (graph) {
            ret.kept = std::make_shared<const KeptGraph>(graph);
            solve();
        }
    }
    if (isCanceled()) return ret;
    if (task.wantsMore && solution.route.status == RouteStatus::Done)
        ret.more = std::make_shared<MoreGraphRoutes>(RouteAlternatives(solver, solution, !task.chosen));
    ret.route = std::move(solution.route);
    add_route_details(ret.route, *graph, canceled);
    return ret;
}
