#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/route.h"
#include "core/route_graph.h"
#include "core/route_solver.h"
#include "navit_core_export.h"

/**
 * @brief Finds other ways to the destination that a driver may prefer
 *
 * The route is calculated again after the streets of the ones that are known have become more expensive. Not every
 * route that is found this way is useful, it has to
 *  - take at most 25 % longer than the best one (#max_longer),
 *  - not use more of the streets that the driver wants to avoid. A short one isn't expensive enough on a long way,
 *  - share less than 75 % of its length with each of the other ones (#max_shared),
 *  - have no needless detours: where it leaves another one and comes back to it, this part mustn't be much worse than
 *    the part it replaces (#max_detour).
 *
 * Can be used by any thread, but only by one at a time.
 */
class NAVIT_CORE_EXPORT RouteAlternatives {
   public:
    static constexpr int max_longer = 25;  /**< In percent, also for the cost and for each kind of streets to avoid */
    static constexpr int max_shared = 75;  /**< In percent */
    static constexpr int max_detour = 50;  /**< In percent, how much more a part may cost than the one it replaces */
    static constexpr int max_attempts = 5; /**< How often the route is calculated again */

    /**
     * @param solver What was used for the first route
     * @param first The route that is known already
     * @param isBest There is no better one than this, so it needn't be searched for
     */
    RouteAlternatives(std::shared_ptr<RouteSolver> solver, const RouteSolver::Solution &first, bool isBest = true);

    const RouteGraph &graph() const { return m_solver->graph(); }

    /** @brief Find the next one, nothing if there isn't any or if it was canceled */
    std::optional<RouteResult> next(const std::atomic<bool> *canceled = nullptr);

    /**
     * @brief The costs for a new route that stays on a known one if it isn't much worse
     *
     * @param percent How much more the streets cost that aren't on this route
     * @return For RouteSolver::solve()
     */
    static std::vector<RouteSolver::ExtraCost> stayOn(const RouteResult &route, const RouteGraph &graph, int percent);

   private:
    /** What has to be known about a route to compare others with it */
    struct Known {
        std::unordered_set<uint32_t> edges;
        /** The cost from the start of the leg to its nodes, the key has the leg and the node */
        std::unordered_map<uint64_t, int64_t> places;
        std::vector<int64_t> legs; /**< The cost of each leg */
        int length = 0;
        int time = 0;
        int64_t cost = 0;
        RoadKindLengths roads;
    };

    std::shared_ptr<RouteSolver> m_solver;
    std::vector<Known> m_known;
    std::vector<RouteSolver::ExtraCost> m_extra; /**< Empty until streets have become more expensive */
    int m_attempts = 0;
    bool m_isBest;

    Known describe(const RouteSolver::Solution &solution) const;
    void makeExpensive(const std::unordered_set<uint32_t> &edges);
    bool isUseful(const RouteSolver::Solution &solution, const Known &route) const;
    bool hasDetour(const RouteSolver::Solution &solution, const Known &route, const Known &other) const;
};
