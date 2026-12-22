#include "pmtiles_reader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include <QtMath>

namespace {

/** For decoded tiles, in bytes. The ones around the vehicle in the center of a big city need about 5 MB. */
constexpr std::size_t default_capacity = 16 << 20;

/** For more tiles than this it is better to look for the ones that the map has */
constexpr std::int64_t max_small_range = 64;

/** The width of the world in units of the map */
constexpr double world_size = 2 * M_PI * earth_radius;

/** The position that attribute() returns after the last one, no other position can have it */
constexpr std::size_t no_more = SIZE_MAX;

/** Converts between the units of the map and the ones of the tiles with a zoom */
class Grid {
   public:
    /** @param extent The units of a tile */
    Grid(int zoom, int extent) : m_extent(extent), m_unit(world_size / std::ldexp(extent, zoom)) {}

    /* These are the same for a point on the border of two tiles, whichever of them it is read from */
    int toMapX(std::uint32_t tile, int x) const {
        return static_cast<int>(std::lround((std::int64_t(tile) * m_extent + x) * m_unit - world_size / 2));
    }
    int toMapY(std::uint32_t tile, int y) const {
        return static_cast<int>(std::lround(world_size / 2 - (std::int64_t(tile) * m_extent + y) * m_unit));
    }
    /** In tiles, from the border of the grid */
    double column(double x) const { return (x + world_size / 2) / (m_unit * m_extent); }
    double row(double y) const { return (world_size / 2 - y) / (m_unit * m_extent); }

   private:
    int m_extent;
    double m_unit;
};

std::size_t cache_capacity() {
    /* only for the measurements of the prototype */
    const int megabytes = qEnvironmentVariableIntValue("NAVIT_PMTILES_CACHE_MB");
    return megabytes > 0 ? static_cast<std::size_t>(megabytes) << 20 : default_capacity;
}

}  // namespace

VectorTileCache::VectorTileCache(const PmtilesArchive &archive) : m_archive(archive), m_tiles(cache_capacity()) {}

VectorTileCache::TilePointer VectorTileCache::load(const TileAddress &address) const {
    const std::optional<PmtilesArchive::TileData> data = m_archive.read(address);
    if (!data) return nullptr;
    const char *error = nullptr;
    TilePointer ret = VectorTile::decode(data->bytes(), error);
    if (!ret) m_archive.reportDamage(address, error);
    return ret;
}

VectorTileCache::TilePointer VectorTileCache::get(const TileAddress &address) {
    const std::uint64_t number = address.number();
    std::shared_ptr<Loading> loading;
    {
        std::lock_guard lock(m_mutex);
        if (auto *entry = m_tiles.find(number)) {
            TilePointer ret = entry->value;
            m_tiles.release(entry);
            return ret;
        }
        std::shared_ptr<Loading> &current = m_loading[number];
        if (!current) current = std::make_shared<Loading>();
        loading = current;
    }
    std::call_once(loading->once, [&] {
        loading->tile = load(address);
        /* there are many places without a tile at the sea, it is quick to find that out again */
        const std::size_t cost = loading->tile ? loading->tile->bytes() : sizeof(Loading);
        std::lock_guard lock(m_mutex);
        m_tiles.release(m_tiles.insert(number, loading->tile, cost));
        m_loading.erase(number);
    });
    return loading->tile;
}

void PmtilesReader::start(const std::optional<MapSelection> &selection) {
    m_area = selection ? std::make_optional(selection->area) : std::nullopt;
    m_address.zoom = m_archive.zoomFor(selection ? selection->order : TileAddress::max_zoom);
    m_range = m_archive.tiles(m_address.zoom);
    if (m_area) {
        const Grid grid(m_address.zoom, 1);
        /* the coordinates of the map are rounded */
        const auto tile = [](double position, int direction) {
            return static_cast<std::int64_t>(std::floor(position + direction * 1e-3));
        };
        m_range = m_area->isEmpty() ? TileRange()
                                    : m_range.intersected(
                                          {tile(grid.column(m_area->left), -1), tile(grid.row(m_area->top), -1),
                                           tile(grid.column(m_area->right), 1), tile(grid.row(m_area->bottom), 1)});
    }
    m_x = m_range.x0;
    m_y = m_range.y0;
    m_number.reset();
    if (m_range.count() > max_small_range) m_number = TileAddress::firstNumber(m_address.zoom);
    m_tile = nullptr;
}

ItemReader::Step PmtilesReader::nextAddress() {
    if (m_number) {
        const std::optional<std::uint64_t> number = m_archive.nextTile(*m_number);
        if (!number || *number >= TileAddress::firstNumber(m_address.zoom + 1)) {
            m_range = {};
            m_number.reset();
            return Step::End;
        }
        const std::optional<TileAddress> address = TileAddress::fromNumber(*number);
        if (!m_range.contains(*address)) {
            m_number = m_range.skip(*address);
            return Step::Busy;
        }
        m_number = *number + 1;
        m_address = *address;
        return Step::Item;
    }
    if (m_range.isEmpty() || m_y > m_range.y1) return Step::End;
    m_address.x = static_cast<std::uint32_t>(m_x);
    m_address.y = static_cast<std::uint32_t>(m_y);
    if (++m_x > m_range.x1) {
        m_x = m_range.x0;
        m_y++;
    }
    return Step::Item;
}

void PmtilesReader::setBox(int extent) {
    const Grid grid(m_address.zoom, 1);
    const auto unit = [&](double position, std::uint32_t tile, int direction) {
        const double value = std::floor((position - tile) * extent) + direction;
        constexpr double limit = std::numeric_limits<std::int16_t>::max();
        return static_cast<std::int16_t>(std::clamp(value, -limit, limit));
    };
    m_box = {
        unit(grid.column(m_area->left), m_address.x, -1), unit(grid.row(m_area->top), m_address.y, -1),
        unit(grid.column(m_area->right), m_address.x, 2), unit(grid.row(m_area->bottom), m_address.y, 2)};
    m_box_extent = extent;
}

void PmtilesReader::setItem(std::size_t index) {
    m_index = index;
    m_has_coords = false;
    m_item.type = m_tile->item(index).type;
    m_item.id_hi = static_cast<int>(m_address.number());
    m_item.id_lo = static_cast<int>(index);
}

ItemReader::Step PmtilesReader::next() {
    if (m_tile) {
        for (const std::size_t size = m_tile->size(); m_next < size; m_next++) {
            if (m_area) {
                /* nearly always the same, but each layer can have its own units */
                const VectorTile::Item &item = m_tile->item(m_next);
                if (item.extent != m_box_extent) setBox(item.extent);
                if (!item.box.intersects(m_box)) continue;
            }
            setItem(m_next++);
            return Step::Item;
        }
        m_tile = nullptr;
    }
    const Step step = nextAddress();
    if (step != Step::Item) return step;
    m_tile = m_cache.get(m_address);
    m_next = 0;
    m_box_extent = 0;
    return Step::Busy;
}

bool PmtilesReader::find(ItemId id) {
    if (id.hi < 0 || id.lo < 0) return false;
    if (!m_tile || m_address.number() != static_cast<std::uint64_t>(id.hi)) {
        const std::optional<TileAddress> address = TileAddress::fromNumber(static_cast<std::uint64_t>(id.hi));
        if (!address) return false;
        m_address = *address;
        m_tile = m_cache.get(m_address);
    }
    const auto index = static_cast<std::size_t>(id.lo);
    if (!m_tile || index >= m_tile->size()) return false;
    setItem(index);
    return true;
}

void PmtilesReader::convert(std::span<const VectorTile::Point> points, PointList &result) const {
    const Grid grid(m_address.zoom, m_tile->item(m_index).extent);
    result.resize(points.size());
    std::ranges::transform(points, result.begin(), [&](VectorTile::Point p) {
        return Point2i{grid.toMapX(m_address.x, p.x), grid.toMapY(m_address.y, p.y)};
    });
}

std::span<const Point2i> PmtilesReader::coords() {
    if (!m_has_coords) convert(m_tile->part(m_index, 0), m_coords);
    m_has_coords = true;
    return m_coords;
}

std::optional<CoordRect> PmtilesReader::cutAt() const {
    if (!m_tile->isCut(m_index)) return std::nullopt;
    const int extent = m_tile->item(m_index).extent;
    const Grid grid(m_address.zoom, extent);
    return CoordRect{
        .left = grid.toMapX(m_address.x, 0),
        .bottom = grid.toMapY(m_address.y, extent),
        .right = grid.toMapX(m_address.x, extent),
        .top = grid.toMapY(m_address.y, 0)};
}

Attribute PmtilesReader::toAttribute(const VectorTile::Property &property) const {
    if (const int *number = std::get_if<int>(&property.value)) return {property.type, *number};
    return {property.type, m_tile->text(std::get<VectorTile::TextPlace>(property.value))};
}

bool PmtilesReader::attribute(enum attr_type type, std::size_t &position, Attribute &result) {
    if (position == no_more) return false;
    const std::span<const VectorTile::Property> properties = m_tile->properties(m_index);
    const bool is_first = position == 0;
    /* the properties, and then the holes */
    for (; position < properties.size(); position++) {
        if (type != attr_any && properties[position].type != type) continue;
        result = toAttribute(properties[position++]);
        return true;
    }
    if (type == attr_any || type == attr_poly_hole) {
        const std::size_t hole = position - properties.size() + 1;
        if (hole < m_tile->parts(m_index)) {
            convert(m_tile->part(m_index, hole), m_hole);
            result = {attr_poly_hole, std::span<const Point2i>(m_hole)};
            position++;
            return true;
        }
    }
    position = no_more;
    if (type != attr_label || !is_first) return false;
    /* what is shown for an item without a label, the same as for other maps */
    for (const enum attr_type name :
         {attr_house_number, attr_street_name, attr_street_name_systematic, attr_district_name, attr_town_name}) {
        const auto found = std::ranges::find(properties, name, &VectorTile::Property::type);
        if (found == properties.end()) continue;
        result = {attr_label, toAttribute(*found).value};
        return true;
    }
    return false;
}
