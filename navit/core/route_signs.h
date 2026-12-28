#pragma once

#include <cstddef>
#include <vector>

#include <QHash>
#include <QString>

#include "core/item_type.h"
#include "core/signpost.h"
#include "navit_core_export.h"

struct RouteResult;

/** @return Unknown for a ramp, and for what isn't a road for cars */
NAVIT_CORE_EXPORT RoadClass road_class(ItemType type);

/**
 * @brief Finds the sign that the driver looks for at a maneuver
 *
 * There can be ten towns on a sign, but nobody reads that many. The ones that are also on later signs of the route are
 * more useful than the others, then the first ones. They keep the order of the sign. It is the same with the numbers.
 *
 * It goes through the route only once, and only if that has signs.
 */
class SignFinder {
   public:
    static constexpr int maxPlaces = 3, maxRoads = 2;

    /** @param route Has to exist longer than this */
    explicit SignFinder(const RouteResult &route);

    /**
     * @param before The last segment before the junction
     * @param target The first one of the road that the route takes there
     * @return Empty if there is no sign. Its colours are the ones of the road before the junction. The signs beside a
     * slip road are for the road that it leads to.
     */
    Signpost find(std::size_t before, std::size_t target) const;

   private:
    struct Use {
        std::size_t segment;
        RoadClass road;
    };

    const RouteResult &m_route;
    QHash<QString, std::vector<Use>> m_roads; /**< Where the route is on the road with a number, in its order */
    QHash<QString, std::size_t> m_places;     /**< The last segment with a sign for a place */

    RoadClass classAfter(const QString &number, std::size_t segment) const;
};
