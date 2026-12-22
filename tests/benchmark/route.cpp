#include "benchmark.h"

#include <memory>
#include <random>
#include <vector>

#include "config_loader.h"
#include "core/route_alternatives.h"
#include "core/route_solver.h"
#include "core/vehicle_profile.h"
#include "street_network.h"

namespace {

enum class Part { Graph, First, Alternatives };

/**
 * @brief Calculate routes from one side of a country to the other one
 *
 * @param size How many crossings the country has in each direction
 * @param part What is measured
 */
QJsonObject calculate(int size, Part part, bool quick) {
    NavitVehicleProfilesConfig config;
    if (!ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, nullptr))
        return {};
    const auto map = StreetNetwork::random(1, size);
    const std::vector<Map> maps = {Map(map, {})};
    std::mt19937 random(1);
    const int streets = static_cast<int>(map->streets().size());
    const auto place = [&](int begin) { return map->middle(begin + static_cast<int>(random() % (streets / 5))); };

    std::vector<RouteRequest> requests;
    const int count = quick ? 2 : 20;
    for (int i = 0; i < count; ++i) {
        RouteRequest request;
        request.profile = VehicleProfile::fromConfig(config).front();
        request.profile.route_depth = "18:100%"; /* all streets */
        request.start.point = place(0);
        request.waypoints = {{place(streets * 7 / 10), projection_mg, {}}};
        requests.push_back(request);
    }
    std::shared_ptr<const RouteGraph> graph;
    if (part == Part::Graph) {
        QJsonObject ret =
            Benchmark::measure(quick ? 1 : 5, [&](int i) { graph = RouteGraph::build(maps, requests[i]); });
        ret["streets"] = static_cast<int>(graph->edges.size());
        return ret;
    }
    graph = RouteGraph::build(maps, requests.front());

    std::vector<std::shared_ptr<RouteSolver>> solvers;
    std::vector<RouteSolver::Solution> solutions(requests.size());
    for (const RouteRequest &request : requests) solvers.push_back(std::make_shared<RouteSolver>(graph, request));
    const auto solve = [&](int i) { solutions[i] = solvers[i]->solve(); };
    int found = 0;
    QJsonObject ret;
    if (part == Part::First) {
        ret = Benchmark::measure(count, solve);
        for (const RouteSolver::Solution &solution : solutions) found += solution.route.status == RouteStatus::Done;
    }
    else {
        for (int i = 0; i < count; ++i) solve(i);
        ret = Benchmark::measure(count, [&](int i) {
            RouteAlternatives alternatives(solvers[i], solutions[i]);
            for (int j = 0; j < 2 && alternatives.next(); ++j) ++found;
        });
    }
    ret["streets"] = static_cast<int>(graph->edges.size());
    ret["routes"] = static_cast<double>(found) / count;
    return found ? ret : QJsonObject();
}

}  // namespace

std::vector<Benchmark::Case> Benchmark::route_cases() {
    std::vector<Case> ret;
    for (const int size : {100, 400}) {
        const auto add = [&](const QString &name, Part part) {
            ret.push_back({QString("route/%1/%2").arg(name).arg(size), [size, part](bool quick) {
                               return calculate(size, part, quick);
                           }});
        };
        add("graph", Part::Graph);
        add("first", Part::First);
        add("alternatives", Part::Alternatives);
    }
    return ret;
}
