#pragma once

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "watched_map.h"

/**
 * @brief Reads another map, but only has the data for some uses
 *
 * It has all items of the other one, so who uses it for something else gets a result instead of an error.
 */
class LimitedMap : public WatchedMap {
   public:
    LimitedMap(Map map, std::vector<MapUse> uses)
        : WatchedMap(std::move(map), std::make_shared<Counts>()), m_uses(std::move(uses)) {}

    static Map of(const Map &map, std::vector<MapUse> uses) {
        return {std::make_shared<LimitedMap>(map, std::move(uses)), map.options()};
    }

    bool supports(MapUse use) const override { return std::ranges::find(m_uses, use) != m_uses.end(); }

   private:
    std::vector<MapUse> m_uses;
};
