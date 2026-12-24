#pragma once

#include <atomic>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "core/map_set.h"
#include "core/routing_backend.h"
#include "navit_core_export.h"

/**
 * @brief Calculates routes on the data that is part of a map package
 *
 * The plugin for the data finds the way, see NavitRoutingData. This makes a RouteResult from its streets, so that
 * nobody has to know where a route comes from.
 *
 * Not there yet: other routes, and what RouteTrafficPenalty tells about the traffic.
 */
class NAVIT_CORE_EXPORT PackageRouting : public RoutingBackend {
   public:
    /** @param package A map with a RegionPackage and with Map::routing() */
    explicit PackageRouting(Map package) : m_map(std::move(package)) {}

    /** @return One for each package that has data for routes, in their order */
    static std::vector<std::shared_ptr<RoutingBackend>> of(const MapCollection &maps);

    bool covers(std::span<const GeoCoord> places) const override;
    bool hasProfile(const VehicleProfile &profile) const override;
    QString reasonAgainst(const VehicleProfile &profile, std::span<const GeoCoord> places) const override;
    Answer calculate(const Task &task, const std::atomic<bool> *canceled) override;

   private:
    const Map m_map;
};
