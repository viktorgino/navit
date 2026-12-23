#pragma once

#include <atomic>
#include <vector>

#include "core/coordinates.h"
#include "core/map_set.h"
#include "navit_core_export.h"

/**
 * @brief The sea, the lakes and the rivers in a part of the maps
 *
 * It is used to find out whether two places are on the same side of the water. The sea is known from the coast, and
 * other water if the maps have it as an area. A stream that is just a line doesn't matter.
 */
class NAVIT_CORE_EXPORT WaterAreas {
   public:
    /** Narrower water is ignored, in meters. That is a ditch, or a gap between the areas of the map. */
    static constexpr double min_width = 5;

    /**
     * @brief Read them from the maps
     *
     * @param canceled There may be some missing if this was set
     */
    WaterAreas(
        const std::vector<Map> &maps, const CoordRect &area, projection pro,
        const std::atomic<bool> *canceled = nullptr);

    /**
     * @brief Whether a straight line goes from land into the water
     *
     * What starts in the water, for example on a pier, can reach the land without that.
     */
    bool isBetween(Point2i from, Point2i to) const;

   private:
    struct Area {
        bool isCoast = false; /**< It is just a line, with the land on its left */
        CoordRect bounds;
        std::vector<PointList> lines = {}; /**< The outline and the islands */
    };
    projection m_pro;
    std::vector<Area> m_areas;
};
