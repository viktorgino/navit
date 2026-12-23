#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/attribute_type.h"
#include "core/coordinates.h"
#include "core/map_driver.h"

/**
 * @brief A road without an end in the memory
 *
 * It consists of streets of about 100 m, each one is an item. There is a crossing with a bend and a new name after
 * every tenth of them. The items are counted, because reading them is the most expensive part on a slow disk.
 */
class RoadMap : public MapDriver {
   public:
    static constexpr int street_length = 150; /**< In units of the map, about 100 m */

    explicit RoadMap(int streets) {
        Point2i p = *from_geo(projection_mg, {48, 11});
        for (int i = 0; i < streets; i++) {
            const bool north = i / 10 % 2 == 0;
            const Point2i step = north ? Point2i{0, street_length} : Point2i{street_length, 0};
            const Point2i end{p.x + step.x, p.y + step.y};
            const Point2i middle{p.x + step.x / 2 + (north ? 3 : 0), p.y + step.y / 2 + (north ? 0 : 3)};
            m_streets.push_back({{p, middle, end}, "Street " + std::to_string(i / 10)});
            if (i % 10 == 9) m_streets.push_back({{end, {end.x + step.x, end.y + step.y}}, "Side street"});
            p = end;
        }
    }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return std::make_unique<Reader>(*this, selection);
    }

    /** How many items were read again by their id */
    int found() const { return m_found; }

   private:
    struct Street {
        PointList coords;
        std::string name;
    };

    class Reader : public ItemReader {
       public:
        Reader(const RoadMap &map, const std::optional<MapSelection> &selection)
            : ItemReader(map.id()), m_map(map), m_selection(selection) {}

        Step next() override {
            while (++m_index < static_cast<int>(m_map.m_streets.size())) {
                CoordRect area = CoordRect::at(coords().front());
                area.extend(coords().back());
                if (m_selection && !m_selection->area.intersects(area)) continue;
                setItem();
                return Step::Item;
            }
            return Step::End;
        }

        bool find(ItemId id) override {
            if (id.lo < 0 || id.lo >= static_cast<int>(m_map.m_streets.size())) return false;
            m_index = id.lo;
            setItem();
            m_map.m_found++;
            return true;
        }

        std::span<const Point2i> coords() override { return m_map.m_streets[m_index].coords; }

        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            if (position || (type != attr_any && type != attr_street_name)) return false;
            position = 1;
            result = {attr_street_name, std::string_view(m_map.m_streets[m_index].name)};
            return true;
        }

       private:
        const RoadMap &m_map;
        std::optional<MapSelection> m_selection;
        int m_index = -1;

        void setItem() {
            m_item.type = type_street_3_city;
            m_item.id_lo = m_index;
        }
    };

    std::vector<Street> m_streets;
    mutable std::atomic<int> m_found = 0;
};
