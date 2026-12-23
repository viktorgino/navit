#pragma once

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/attribute_type.h"
#include "core/coordinates.h"
#include "core/map_driver.h"
#include "core/street_flags.h"

/**
 * @brief Streets in the memory, for routes with everything that a map can have
 *
 * The items that are read are counted. Like in a real map, small streets are only read up close.
 */
class StreetNetwork : public MapDriver {
   public:
    struct Street {
        ItemType type = type_street_3_city;
        PointList coords = {};
        int flags = AF_ALL;
        int maxspeed = 0; /**< In km/h, 0 if there is no limit */
        int order = 0;    /**< It isn't read with a lower order than this */
    };

    /** @return The `id_lo` of the item */
    int add(Street street) {
        m_streets.push_back(std::move(street));
        return static_cast<int>(m_streets.size()) - 1;
    }
    const std::vector<Street> &streets() const { return m_streets; }

    /** How many items were read by all readers, without the ones that were left out */
    int itemsRead() const { return m_itemsRead; }

    /** How often the streets of an area were read, like for a new graph */
    int areasRead() const { return m_areasRead; }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        if (selection) ++m_areasRead;
        return std::make_unique<Reader>(*this, selection);
    }

    /** The middle of the first line of a street */
    Point2i middle(int street) const {
        const PointList &coords = m_streets[street].coords;
        return {(coords[0].x + coords[1].x) / 2, (coords[0].y + coords[1].y) / 2};
    }

    /**
     * @brief Make a country
     *
     * It has a grid of streets with some gaps. Every fifth line of it is a main road, and every tenth is a motorway.
     * There are one-way streets, turn restrictions, speed limits, tolls, ferries, tracks and streets that are closed in
     * winter. There is a river in the middle, with a few ferries and bridges that have a toll.
     *
     * @param size The number of crossings in each direction
     * @param spacing Between them, in units of the map
     */
    static std::shared_ptr<StreetNetwork> random(unsigned seed, int size, int spacing = 1500) {
        auto ret = std::make_shared<StreetNetwork>();
        std::mt19937 random(seed);
        const auto number = [&](int min, int max) { return std::uniform_int_distribution<int>(min, max)(random); };
        const Point2i corner = *from_geo(projection_mg, {48, 11});
        std::vector<Point2i> crossings;
        const int shift = spacing / 5;
        for (int i = 0; i < size * size; ++i)
            crossings.push_back(
                {corner.x + i % size * spacing + number(-shift, shift),
                 corner.y + i / size * spacing + number(-shift, shift)});

        const auto connect = [&](int from, int to, int line) {
            const bool river = to - from == size && from / size == size / 2;
            if (river && number(0, 3)) return;
            const Point2i a = crossings[from], b = crossings[to];
            Street street;
            street.coords = {a, {(a.x + b.x) / 2 + number(-shift, shift), (a.y + b.y) / 2 + number(-shift, shift)}, b};
            if (line % 10 == 5) {
                street.type = type_highway_land;
                if (number(0, 2) == 0) street.flags |= AF_TOLL;
            }
            else if (line % 5 == 0) {
                street.type = type_street_4_land;
                street.order = 6;
            }
            else {
                if (number(0, 9) == 0) return;
                const ItemType types[] = {type_street_1_city, type_street_2_land,   type_street_3_city,
                                          type_street_3_land, type_track_gravelled, type_ferry};
                street.type = types[number(0, number(0, 3) ? 3 : 5)];
                street.order = 8;
                if (number(0, 19) == 0) street.flags |= AF_ONEWAY;
                if (number(0, 19) == 0 && street.type != type_ferry) street.flags |= AF_TOLL;
                if (number(0, 19) == 0) street.flags |= AF_SEASONAL;
                if (number(0, 19) == 0) street.flags |= AF_UNPAVED;
                if (number(0, 9) == 0) street.flags |= AF_SPEED_LIMIT, street.maxspeed = number(1, 6) * 10;
            }
            if (river && number(0, 1)) street = {.type = type_ferry, .coords = street.coords};
            if (river && street.type != type_ferry) street.flags |= AF_TOLL;
            ret->add(street);
        };
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const int crossing = y * size + x;
                if (x + 1 < size) connect(crossing, crossing + 1, y);
                if (y + 1 < size) connect(crossing, crossing + size, x);
            }
        }
        for (int i = 0; i < size * size / 10; ++i) {
            const int x = number(1, size - 2), y = number(1, size - 2), via = y * size + x;
            const int neighbours[] = {via - 1, via + size, via + 1, via - size};
            const int from = number(0, 3), turn = number(1, 3);
            ret->add(
                {.type = number(0, 2) ? type_street_turn_restriction_no : type_street_turn_restriction_only,
                 .coords = {crossings[neighbours[from]], crossings[via], crossings[neighbours[(from + turn) % 4]]}});
        }
        return ret;
    }

   private:
    class Reader : public ItemReader {
       public:
        Reader(const StreetNetwork &map, const std::optional<MapSelection> &selection)
            : ItemReader(map.id()), m_map(map), m_selection(selection) {}

        Step next() override {
            while (++m_index < static_cast<int>(m_map.m_streets.size())) {
                if (m_selection && !isSelected()) continue;
                setItem();
                return Step::Item;
            }
            return Step::End;
        }

        bool find(ItemId id) override {
            if (id.lo < 0 || id.lo >= static_cast<int>(m_map.m_streets.size())) return false;
            m_index = id.lo;
            setItem();
            return true;
        }

        std::span<const Point2i> coords() override { return street().coords; }

        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            for (; position < 3; ++position) {
                const enum attr_type types[] = {attr_flags, attr_maxspeed, attr_street_name};
                if (type != attr_any && type != types[position]) continue;
                if (position == 1 && !street().maxspeed) continue;
                result.type = types[position];
                if (position == 0) result.value = street().flags;
                if (position == 1) result.value = street().maxspeed;
                if (position == 2) result.value = std::string_view(m_name);
                ++position;
                return true;
            }
            return false;
        }

       private:
        const StreetNetwork &m_map;
        std::optional<MapSelection> m_selection;
        int m_index = -1;
        std::string m_name;

        const Street &street() const { return m_map.m_streets[m_index]; }
        bool isSelected() const {
            if (street().order > m_selection->order) return false;
            CoordRect area = CoordRect::at(street().coords.front());
            for (const Point2i &p : street().coords) area.extend(p);
            return m_selection->area.intersects(area);
        }
        void setItem() {
            m_item.type = street().type;
            m_item.id_lo = m_index;
            m_name = "Street " + std::to_string(m_index);
            ++m_map.m_itemsRead;
        }
    };

    std::vector<Street> m_streets;
    mutable std::atomic<int> m_itemsRead = 0;
    mutable std::atomic<int> m_areasRead = 0;
};
