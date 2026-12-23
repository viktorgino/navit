#include "street_driver.h"

#include <iterator>
#include <unordered_set>

#include "core/countries.h"
#include "core/street_flags.h"

namespace {

class StreetReader : public ItemReader {
   public:
    StreetReader(MapId map, const StreetTiles &tiles, const std::optional<MapSelection> &selection)
        : ItemReader(map), m_tiles(tiles) {
        if (!selection) return;
        const GeoCoord low = to_geo(projection_mg, {selection->area.left, selection->area.bottom}),
                       high = to_geo(projection_mg, {selection->area.right, selection->area.top});
        m_area = {.south = low.lat, .west = low.lng, .north = high.lat, .east = high.lng};
    }

    Step next() override {
        if (m_next < m_streets.size()) return open(m_streets[m_next++]) ? Step::Item : Step::Busy;
        /* not before, who only wants to find a street doesn't need them */
        if (!m_lists) m_lists = m_tiles.lists(m_area);
        if (m_next_list == m_lists->size()) return Step::End;
        m_next = 0;
        m_streets.clear();
        m_tiles.read((*m_lists)[m_next_list++], m_area, m_streets);
        /* a street can be in the lists of several squares, and twice in one if it goes from one tile into another */
        if (m_area) std::erase_if(m_streets, [this](std::uint64_t street) { return !m_known.insert(street).second; });
        return Step::Busy;
    }

    bool find(ItemId id) override {
        const auto high = static_cast<std::uint64_t>(static_cast<std::uint32_t>(id.hi));
        return open(high << 32 | static_cast<std::uint32_t>(id.lo));
    }

    std::span<const Point2i> coords() override { return m_points; }

    bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
        static constexpr enum attr_type types[] = {attr_flags,         attr_street_name, attr_street_name_systematic,
                                                   attr_maxspeed,      attr_country_id,  attr_street_lanes,
                                                   attr_street_bridge, attr_street_layer};
        while (position < std::size(types)) {
            const enum attr_type current = types[position++];
            if (type != attr_any && type != current) continue;
            result = {current, value(current)};
            if (!std::holds_alternative<std::monostate>(result.value)) return true;
        }
        return false;
    }

   private:
    const StreetTiles &m_tiles;
    std::optional<StreetTiles::Area> m_area;
    std::optional<std::vector<StreetTiles::List>> m_lists;
    std::size_t m_next_list = 0;
    std::vector<std::uint64_t> m_streets; /**< Of the last list */
    std::size_t m_next = 0;
    std::unordered_set<std::uint64_t> m_known;

    TileStreet m_street;
    std::vector<StreetTiles::Coordinate> m_line;
    PointList m_points;
    std::string m_numbers;

    /** @return `false` if there is no such street, or if it is damaged */
    bool open(std::uint64_t number) {
        const std::optional<TileStreet> street = m_tiles.find(number);
        if (!street || !StreetTiles::readLine(*street, m_line)) return false;
        m_street = *street;
        m_points.clear();
        for (const auto &[lat, lng] : m_line) m_points.push_back(*from_geo(projection_mg, {lat, lng}));
        const ItemId id = StreetDriver::idOf(number);
        m_item.type = m_street.type;
        m_item.id_hi = id.hi;
        m_item.id_lo = id.lo;
        return true;
    }

    /** @return Nothing if the street doesn't have the attribute */
    AttributeValue value(enum attr_type type) {
        const auto number = [](int number) { return number ? AttributeValue(number) : AttributeValue(); };
        const auto text = [](std::string_view text) { return text.empty() ? AttributeValue() : AttributeValue(text); };
        switch (type) {
            case attr_flags:
                return m_street.flags;
            case attr_street_name:
                return text(StreetTiles::names(m_street, m_numbers).name);
            case attr_street_name_systematic:
                return text(StreetTiles::names(m_street, m_numbers).numbers);
            case attr_maxspeed:
                return number(m_street.speed_limit);
            case attr_country_id: {
                const Country *country = find_country(m_tiles.country(m_street));
                return number(country ? country->id : 0);
            }
            case attr_street_lanes:
                return number(m_street.lanes);
            case attr_street_bridge:
                return number(m_street.bridge);
            case attr_street_layer:
                return number(StreetTiles::layer(m_street));
            default:
                return {};
        }
    }
};

}  // namespace

std::unique_ptr<ItemReader> StreetDriver::read(const std::optional<MapSelection> &selection) const {
    return std::make_unique<StreetReader>(id(), m_tiles, selection);
}
