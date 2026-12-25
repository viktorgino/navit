#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_set>
#include <vector>

#include "core/known_routes.h"
#include "core/route.h"
#include "core/route_graph.h"
#include "core/route_solver.h"
#include "navit_core_export.h"

/**
 * @brief Finds other ways to the destination that a driver may prefer
 *
 * The route is calculated again after the streets of the ones that are known have become more expensive. Not every
 * route that is found this way is useful, KnownRoutes has the rules.
 *
 * Can be used by any thread, but only by one at a time.
 */
class NAVIT_CORE_EXPORT RouteAlternatives {
   public:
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
    std::shared_ptr<RouteSolver> m_solver;
    KnownRoutes m_known;
    std::unordered_set<uint32_t> m_first;        /**< The edges of the first route */
    std::vector<RouteSolver::ExtraCost> m_extra; /**< Empty until streets have become more expensive */
    int m_attempts = 0;
    bool m_isBest;

    RouteWay describe(const RouteSolver::Solution &solution) const;
    void makeExpensive(const std::unordered_set<uint32_t> &edges);
};
