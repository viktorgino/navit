#include "pmtiles_reader.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "core/coordinates.h"

namespace {

/** For more tiles than this it is better to look for the ones that the map has */
constexpr std::int64_t max_small_range = 64;

/**
 * How much the tiles for an area may have together. It is a lot more than what can be seen on a screen: the largest
 * four tiles beside each other in Wales have 12 MB. Without a limit a few bytes in a damaged file could say that there
 * are millions of the same tile. A map without tiles for an overview can have too many for it, too.
 */
constexpr std::size_t max_read_size = 32 << 20;
/** At least this is counted for a tile, because a small one also takes time */
constexpr std::size_t min_tile_size = 1024;

/** The width of the world in units of the map */
constexpr double world_size = 2 * std::numbers::pi * earth_radius;

/** The position that attribute() returns after the last one, no other position can have it */
constexpr std::size_t no_more = SIZE_MAX;

/** Converts between the units of the map and the ones of the tiles with a zoom */
class Grid {
   public:
    /** @param extent The units of a tile */
    Grid(int zoom, int extent) : m_extent(extent), m_unit(world_size / std::ldexp(extent, zoom)) {}

    /* These are the same for a point on the border of two tiles, whichever of them it is read from */
    int toMapX(std::uint32_t tile, int x) const { return rounded(position(tile, x) - world_size / 2); }
    int toMapY(std::uint32_t tile, int y) const { return rounded(world_size / 2 - position(tile, y)); }
    /** In tiles, from the border of the grid */
    double column(double x) const { return (x + world_size / 2) / (m_unit * m_extent); }
    double row(double y) const { return (world_size / 2 - y) / (m_unit * m_extent); }

   private:
    int m_extent;
    double m_unit;

    double position(std::uint32_t tile, int offset) const {
        return static_cast<double>(std::int64_t(tile) * m_extent + offset) * m_unit;
    }
    /** All coordinates of a map need this, and it is a lot faster than std::lround() */
    static int rounded(double value) {
        constexpr int positive = 1 << 30; /* so that nothing is rounded up */
        return static_cast<int>(value + positive + 0.5) - positive;
    }
};

}  // namespace

PmtilesReader::PmtilesReader(MapId map, const PmtilesArchive &archive, const std::optional<MapSelection> &selection)
    : ItemReader(map), m_archive(archive) {
    m_address.zoom = m_archive.zoomFor(selection ? selection->order : TileAddress::max_zoom);
    const std::int64_t last = (std::int64_t(1) << m_address.zoom) - 1;
    m_range = {0, 0, last, last};
    if (selection) {
        m_area = selection->area;
        m_is_elsewhere = selection->is_elsewhere;
        const Grid grid(m_address.zoom, 1);
        /* the coordinates of the map are rounded */
        const auto tile = [](double position, int direction) {
            return static_cast<std::int64_t>(std::floor(position + direction * 1e-3));
        };
        const TileRange area{
            tile(grid.column(m_area->left), -1), tile(grid.row(m_area->top), -1), tile(grid.column(m_area->right), 1),
            tile(grid.row(m_area->bottom), 1)};
        m_range = m_area->isEmpty() ? TileRange() : m_range.intersected(area);
    }
    m_x = m_range.x0;
    m_y = m_range.y0;
    if (m_range.count() > max_small_range) m_number = TileAddress::firstNumber(m_address.zoom);
}

ItemReader::Step PmtilesReader::nextAddress() {
    if (m_number) {
        const std::optional<std::uint64_t> number = m_archive.nextTile(*m_number);
        if (!number || *number >= TileAddress::firstNumber(m_address.zoom + 1)) return Step::End;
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

bool PmtilesReader::isElsewhere(const TileAddress &address) const {
    if (!m_is_elsewhere) return false;
    const Grid grid(address.zoom, 1);
    return m_is_elsewhere(
        address.number(), {.left = grid.toMapX(address.x, 0),
                           .bottom = grid.toMapY(address.y, 1),
                           .right = grid.toMapX(address.x, 1),
                           .top = grid.toMapY(address.y, 0)});
}

bool PmtilesReader::hasAllTiles() const {
    for (const std::uint64_t number : m_archive.damagedTiles()) {
        const std::optional<TileAddress> address = TileAddress::fromNumber(number);
        if (address && address->zoom == m_address.zoom && m_range.contains(*address) && !isElsewhere(*address))
            return false;
    }
    /* so many are only read if the map has none for this level */
    if (m_range.count() > max_small_range) return true;
    TileAddress address = m_address;
    for (std::int64_t y = m_range.y0; y <= m_range.y1; y++) {
        for (std::int64_t x = m_range.x0; x <= m_range.x1; x++) {
            address.x = static_cast<std::uint32_t>(x);
            address.y = static_cast<std::uint32_t>(y);
            if (!isElsewhere(address) && m_archive.nextTile(address.number()) != address.number()) return false;
        }
    }
    return true;
}

void PmtilesReader::setTile(const TileAddress &address) {
    m_address = address;
    m_item.id_hi = static_cast<int>(address.number());
    m_tile = m_archive.read(address);
    m_read += std::max(m_tile ? m_tile->bytes() : 0, min_tile_size);
    m_next = 0;
    m_box_extent = 0;
}

void PmtilesReader::setItem(std::size_t index) {
    m_index = index;
    m_has_coords = false;
    m_item.type = m_tile->item(index).type;
    m_item.id_lo = static_cast<int>(index);
}

VectorTile::Box PmtilesReader::boxFor(int extent) const {
    const Grid grid(m_address.zoom, 1);
    const auto unit = [&](double position, std::uint32_t tile, int direction) {
        constexpr double limit = std::numeric_limits<std::int16_t>::max();
        return static_cast<std::int16_t>(std::clamp(std::floor((position - tile) * extent) + direction, -limit, limit));
    };
    return {
        unit(grid.column(m_area->left), m_address.x, -1), unit(grid.row(m_area->top), m_address.y, -1),
        unit(grid.column(m_area->right), m_address.x, 2), unit(grid.row(m_area->bottom), m_address.y, 2)};
}

ItemReader::Step PmtilesReader::next() {
    if (m_tile) {
        for (const std::size_t size = m_tile->size(); m_next < size; m_next++) {
            if (m_area) {
                /* nearly always the same, but each layer can have its own units */
                const VectorTile::Item &item = m_tile->item(m_next);
                if (item.extent != m_box_extent) {
                    m_box = boxFor(item.extent);
                    m_box_extent = item.extent;
                }
                if (!item.box.intersects(m_box)) continue;
            }
            setItem(m_next++);
            return Step::Item;
        }
        m_tile.reset();
    }
    if (m_area && m_read > max_read_size) {
        m_archive.report(QStringLiteral("an area has too many tiles, there are none for an overview"));
        return Step::End;
    }
    const Step step = nextAddress();
    if (step != Step::Item) return step;
    if (isElsewhere(m_address))
        m_read += min_tile_size; /* a damaged map can say that there are millions of them */
    else
        setTile(m_address);
    return Step::Busy;
}

bool PmtilesReader::find(ItemId id) {
    if (id.hi < 0 || id.lo < 0) return false;
    if (!m_tile || m_item.id_hi != id.hi) {
        const std::optional<TileAddress> address = TileAddress::fromNumber(static_cast<std::uint64_t>(id.hi));
        if (!address) return false;
        setTile(*address);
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
    const VectorTile::Item &item = m_tile->item(m_index);
    if (!item.cut) return std::nullopt;
    const Grid grid(m_address.zoom, item.extent);
    constexpr int no_cut = std::numeric_limits<int>::max();
    return CoordRect{
        .left = item.cut & VectorTile::West ? grid.toMapX(m_address.x, 0) : -no_cut,
        .bottom = item.cut & VectorTile::South ? grid.toMapY(m_address.y, item.extent) : -no_cut,
        .right = item.cut & VectorTile::East ? grid.toMapX(m_address.x, item.extent) : no_cut,
        .top = item.cut & VectorTile::North ? grid.toMapY(m_address.y, 0) : no_cut};
}

Attribute PmtilesReader::toAttribute(const VectorTile::Property &property) const {
    if (property.isText()) return {property.type, m_tile->text(property)};
    return {property.type, property.number};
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
    const VectorTile::Item &item = m_tile->item(m_index);
    if (type == attr_ground_size && is_first && item.whole_size) {
        const Grid grid(m_address.zoom, item.extent);
        const double unit =
            static_cast<double>(grid.toMapX(m_address.x, item.extent) - grid.toMapX(m_address.x, 0)) / item.extent;
        result = {type, static_cast<int>(std::lround(item.whole_size * unit * unit))};
        position = no_more;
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
    if (type != attr_any && (type != attr_label || !is_first)) return false;
    /* what is shown for an item, the same as for other maps */
    for (const enum attr_type name :
         {attr_label, attr_house_number, attr_street_name, attr_street_name_systematic, attr_district_name,
          attr_town_name}) {
        const auto found = std::ranges::find(properties, name, &VectorTile::Property::type);
        if (found == properties.end()) continue;
        if (name == attr_label) return false; /* it has its own, which was read already */
        result = {attr_label, toAttribute(*found).value};
        return true;
    }
    return false;
}
