#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/coordinates.h"
#include "core/map_driver.h"
#include "core/sea_merger.h"

/** @brief A map of a region in the memory, with land and with the sea that maptool puts around it */
class MemoryMap : public MapDriver {
   public:
    explicit MemoryMap(enum projection pro = projection_mg, bool has_tiled_sea = true)
        : m_pro(pro), m_has_tiled_sea(has_tiled_sea) {}

    struct Item {
        ItemType type;
        PointList points;
        std::string label = {};
        std::vector<PointList> holes = {};
        std::optional<CoordRect> cut = {}; /**< See ItemReader::cutAt() */
        std::string house_number = {};
        /* of a building */
        std::optional<int> height = {}, min_height = {};
        std::string building = {};
        std::optional<int> ground_size = {};
    };
    void add(ItemType type, PointList points) { add({.type = type, .points = std::move(points)}); }
    void add(Item item) { m_items.push_back(std::move(item)); }

    /** Add short lines that are spread over a square, all of them are inside */
    void addLand(const SeaSquare &square, int count = LandCounter::max_count, ItemType type = type_street_1_city) {
        const CoordRect area = square.area();
        const int step = area.width() / 12;
        for (int i = 0; i < count; i++) {
            const Point2i p{area.left + step * (1 + i % 10), area.bottom + step * (1 + i / 10 % 10)};
            add(type, {p, {p.x + step / 4, p.y}, {p.x + step / 2, p.y + step / 2}});
        }
    }
    void addSea(const SeaSquare &square) {
        const CoordRect a = square.area();
        add(type_poly_water_tiled,
            {{a.left, a.bottom}, {a.right, a.bottom}, {a.right, a.top}, {a.left, a.top}, {a.left, a.bottom}});
    }

    enum projection projection() const override { return m_pro; }
    bool hasTiledSea() const override { return m_has_tiled_sea; }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        ++reads;
        return std::make_unique<Reader>(*this, selection);
    }

    mutable std::atomic<int> reads = 0;

   private:
    std::vector<Item> m_items;
    enum projection m_pro;
    bool m_has_tiled_sea;

    class Reader : public ItemReader {
       public:
        Reader(const MemoryMap &map, const std::optional<MapSelection> &selection)
            : ItemReader(map.id()), m_items(map.m_items), m_selection(selection) {}

        Step next() override {
            while (++m_index < static_cast<int>(m_items.size())) {
                CoordRect bounds;
                if (!m_items[m_index].points.empty()) bounds = CoordRect::at(m_items[m_index].points.front());
                for (const Point2i &p : m_items[m_index].points) bounds.extend(p);
                if (m_selection && !bounds.intersects(m_selection->area)) continue;
                m_item.type = m_items[m_index].type;
                m_item.id_lo = m_index;
                return Step::Item;
            }
            return Step::End;
        }
        bool find(ItemId) override { return false; }
        std::span<const Point2i> coords() override { return m_items[m_index].points; }
        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            const Item &item = m_items[m_index];
            const std::size_t i = position++;
            if (type == attr_poly_hole && i < item.holes.size())
                result = {type, std::span<const Point2i>(item.holes[i])};
            else if (type == attr_label && i == 0 && !item.label.empty())
                result = {type, std::string_view(item.label)};
            else if (type == attr_house_number && i == 0 && !item.house_number.empty())
                result = {type, std::string_view(item.house_number)};
            else if (type == attr_height && i == 0 && item.height)
                result = {type, *item.height};
            else if (type == attr_min_height && i == 0 && item.min_height)
                result = {type, *item.min_height};
            else if (type == attr_ground_size && i == 0 && item.ground_size)
                result = {type, *item.ground_size};
            else if (type == attr_building && i == 0 && !item.building.empty())
                result = {type, std::string_view(item.building)};
            else
                return false;
            return true;
        }
        std::optional<CoordRect> cutAt() const override { return m_items[m_index].cut; }

       private:
        const std::vector<Item> &m_items;
        std::optional<MapSelection> m_selection;
        int m_index = -1;
    };
};
