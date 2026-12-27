#pragma once

#include <memory>
#include <utility>

#include "core/geometry.h"
#include "core/map_set.h"
#include "core/region_package.h"
#include "place_index_fixture.h"

/** @brief The part of a package that is for the search, with an index in memory */
class IndexedPackage : public MapDriver {
   public:
    explicit IndexedPackage(std::shared_ptr<const PlaceIndex> index) : m_index(std::move(index)) {}

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override { return nullptr; }
    const PlaceIndex *placeIndex() const override { return m_index.get(); }

    /** @param areas Squares, the package has everything in them */
    static Map of(
        std::shared_ptr<const PlaceIndex> index, const std::vector<std::pair<GeoCoord, GeoCoord>> &areas,
        const QString &name = QStringLiteral("Testland")) {
        auto package = std::make_shared<RegionPackage>();
        package->region = name.toLower();
        package->names["en"] = name;
        /* for the opening hours */
        package->timezone = QStringLiteral("Europe/London");
        package->build = 2026010101;
        for (const auto &[a, b] : areas) {
            package->area.push_back({{a, {a.lat, b.lng}, b, {b.lat, a.lng}, a}});
            for (const GeoCoord &corner : {a, b})
                package->bounds.extend(from_geo(projection_mg, corner).value_or(Point2i()));
        }
        return {
            std::make_shared<IndexedPackage>(std::move(index)), {.type = "package", .path = name}, std::move(package)};
    }

   private:
    const std::shared_ptr<const PlaceIndex> m_index;
};
