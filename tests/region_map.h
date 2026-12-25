#pragma once

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "core/map_ground.h"
#include "core/map_set.h"
#include "core/region_package.h"
#include "memory_map.h"

/** @brief Maps of regions in the memory, with a package or like a binfile. See MapGround. */
namespace RegionMap {

using Line = std::vector<GeoCoord>;

/** A closed line around a rectangle in degrees */
inline Line rectangle(double west, double south, double east, double north) {
    return {{south, west}, {south, east}, {north, east}, {north, west}, {south, west}};
}

inline PointList toMap(const Line &line) {
    PointList ret;
    for (const GeoCoord &p : line) ret.push_back(*from_geo(projection_mg, p));
    return ret;
}

/** The tiles of a package */
class Tiles : public MemoryMap {
   public:
    Tiles() : MemoryMap(projection_mg, false) {}
    bool hasGround() const override { return true; }
    bool hasTiles(const MapSelection &) const override { return has_all; }

    bool has_all = true;
};

inline Map package(
    std::vector<RegionPackage::Polygon> area, const std::shared_ptr<const MapDriver> &tiles = std::make_shared<Tiles>(),
    const char *region = "xx-one") {
    auto ret = std::make_shared<RegionPackage>();
    ret->region = region;
    ret->build = 2026110101;
    ret->area = std::move(area);
    return {tiles, {.type = "package", .path = region}, ret};
}

/** The square with a place, of the ones that maptool has for the sea */
inline SeaSquare squareAt(const GeoCoord &place, int level) {
    const Point2i p = *from_geo(projection_mg, place);
    const double size = std::ldexp(40000000., -level);
    return {level, static_cast<int>((p.x + 20000000.) / size), static_cast<int>((p.y + 20000000.) / size)};
}

}  // namespace RegionMap
