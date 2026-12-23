#pragma once

#include <atomic>
#include <span>
#include <utility>
#include <vector>

#include "core/map_set.h"
#include "core/routing_backend.h"
#include "navit_core_export.h"

/**
 * @brief Our own way to calculate routes, on the streets of any maps
 *
 * It reads the streets around the way into a RouteGraph, finds the best route with RouteSolver and others with
 * RouteAlternatives. The graph is kept for the next route, unless the vehicle has left it.
 */
class NAVIT_CORE_EXPORT GraphRouting : public RoutingBackend {
   public:
    explicit GraphRouting(std::vector<Map> maps) : m_maps(std::move(maps)) {}

    /** Where the maps have streets is only known after they were read */
    bool covers(std::span<const GeoCoord>) const override { return true; }
    /** The profile itself tells which streets of the map it can use */
    bool hasProfile(const VehicleProfile &) const override { return true; }

    Answer calculate(const Task &task, const std::atomic<bool> *canceled) override;

   private:
    const std::vector<Map> m_maps;
};
