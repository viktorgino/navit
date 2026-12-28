#include "vector_tile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/street_flags.h"
#include "protobuf_reader.h"

namespace {

using Bytes = ProtobufReader::Bytes;
using Point = VectorTile::Point;
using Item = VectorTile::Item;
using Property = VectorTile::Property;

/** The attributes that are needed to draw the map, and the ones for DriverAlerts */
enum class Key {
    Unknown,
    Type,
    Name,
    Ref,
    HouseNumber,
    Height,
    Levels,
    MinHeight,
    MinLevel,
    Building,
    Oneway,
    Roundabout,
    Tunnel,
    Network,
    /* only a few items have these */
    MaxSpeed,
    Direction,
    Barrier,
    Hazard,
    Hours,
    Enforcement,
    Service,
    Tram,
};

constexpr std::array<std::pair<std::string_view, Key>, 21> keys{{
    {"type", Key::Type},
    {"name", Key::Name},
    {"ref", Key::Ref},
    {"housenumber", Key::HouseNumber},
    {"height", Key::Height},
    {"levels", Key::Levels},
    {"min_height", Key::MinHeight},
    {"min_level", Key::MinLevel},
    {"building", Key::Building},
    {"oneway", Key::Oneway},
    {"roundabout", Key::Roundabout},
    {"tunnel", Key::Tunnel},
    {"network", Key::Network},
    {"maxspeed", Key::MaxSpeed},
    {"direction", Key::Direction},
    {"barrier", Key::Barrier},
    {"hazard", Key::Hazard},
    {"hours", Key::Hours},
    {"enforcement", Key::Enforcement},
    {"service", Key::Service},
    {"tram", Key::Tram},
}};

constexpr double meters_per_level = 3;
/** Nothing is higher, so it must be a mistake in the map */
constexpr double max_height = 1000;
/** In km/h, no limit is higher */
constexpr double max_limit = 200;

/** Areas go further than the border of their tile by at least this part of its width, see docs/pmtiles.rst */
constexpr int min_overlap = 64;

/** There has to be room for the overlap in 16 bits */
constexpr std::uint64_t max_extent = 16384;

/**
 * For the items of a tile, and for the lists that are needed to decode it, in bytes. The biggest tile of Wales needs
 * 4 MB. Without a limit a damaged file of a few kB could need gigabytes, because repeated points and values compress
 * very well.
 */
constexpr std::size_t max_memory = 32 << 20;

/** With its holes. The largest area of Wales has 2462. Drawing one with a lot more could take minutes. */
constexpr std::size_t max_area_points = 32768;

/** How many points of areas are compared with a hole of them in a tile, for the same reason */
constexpr std::size_t max_hole_checks = 100'000'000;

std::string_view to_text(Bytes data) { return {reinterpret_cast<const char *>(data.data()), data.size()}; }

/** A point before the overlap is cut off. The center of a large area can be far outside of the tile. */
struct Vertex {
    std::int32_t x = 0, y = 0;

    bool operator==(const Vertex &) const = default;
};
using Line = std::span<const Vertex>;

struct VertexBox {
    std::int32_t x0, y0, x1, y1;

    static VertexBox around(Line line) {
        VertexBox ret{line[0].x, line[0].y, line[0].x, line[0].y};
        for (const Vertex p : line) {
            ret.x0 = std::min(ret.x0, p.x), ret.x1 = std::max(ret.x1, p.x);
            ret.y0 = std::min(ret.y0, p.y), ret.y1 = std::max(ret.y1, p.y);
        }
        return ret;
    }
};

/** The borders of an area and of its holes, without a memory block for each */
class RingList {
   public:
    std::size_t size() const { return m_rings.size(); }
    Line operator[](std::size_t i) const {
        const std::size_t begin = i ? m_rings[i - 1].end : 0;
        return points().subspan(begin, m_rings[i].end - begin);
    }
    bool isHole(std::size_t i) const { return m_rings[i].is_hole; }
    /** Of all rings */
    Line points() const { return m_points; }
    void clear() {
        m_points.clear();
        m_rings.clear();
    }
    void add(Line points, bool is_hole) {
        append(points);
        finish(is_hole);
    }
    /** Add points to a ring that ends with finish() */
    void append(Line points) { m_points.insert(m_points.end(), points.begin(), points.end()); }
    void finish(bool is_hole) { m_rings.push_back({m_points.size(), is_hole}); }

   private:
    struct Ring {
        std::size_t end = 0;
        bool is_hole = false;
    };
    std::vector<Vertex> m_points;
    std::vector<Ring> m_rings;
};

/** A value of a layer: a text or a number, or nothing if it is damaged */
struct LayerValue {
    std::optional<std::string_view> text;
    std::optional<double> number;
    std::optional<std::int32_t> text_offset; /**< In the texts of the result, once an item has used it */
    std::optional<enum item_type> type;      /**< The type with this name, once it was needed */
};

/* The result consists of this and then the lists, ordered by their alignment */
struct Header {
    std::uint32_t items = 0, parts = 0, properties = 0, points = 0, text_size = 0, is_damaged = 0;
};
static_assert(alignof(Header) == 4 && alignof(Item) == 4 && alignof(Property) == 4 && alignof(Point) == 2);

class Decoder {
   public:
    const char *problem = nullptr; /**< The first one */

    void addTile(Bytes data) {
        ProtobufReader tile(data);
        while (tile.next()) {
            if (tile.field() == 3)
                addLayer(tile.bytes());
            else
                tile.skip();
        }
        if (tile.failed()) report("it ends too early");
        if (!m_too_big) return;
        *this = Decoder();
        report("it is too big");
    }

    CachedFile::Made result() {
        /* the ends of the last item */
        m_items.push_back(nextItem(type_none));
        m_parts.push_back(static_cast<std::uint32_t>(m_points.size()));
        const auto count = [](const auto &list) { return static_cast<std::uint32_t>(list.size()); };
        const Header header{count(m_items),  count(m_parts), count(m_properties),
                            count(m_points), count(m_texts), problem != nullptr};
        CachedFile::Made ret;
        ret.size = sizeof(header) + memory();
        ret.bytes = std::make_unique_for_overwrite<unsigned char[]>(ret.size);
        unsigned char *end = ret.bytes.get();
        const auto add = [&end](const auto *data, std::size_t size) {
            if (size) std::memcpy(end, data, size * sizeof(*data));
            end += size * sizeof(*data);
        };
        add(&header, 1);
        add(m_items.data(), m_items.size());
        add(m_parts.data(), m_parts.size());
        add(m_properties.data(), m_properties.size());
        add(m_points.data(), m_points.size());
        add(m_texts.data(), m_texts.size());
        return ret;
    }

   private:
    std::vector<Item> m_items;
    std::vector<std::uint32_t> m_parts;
    std::vector<Property> m_properties;
    std::vector<Point> m_points;
    std::string m_texts;
    bool m_too_big = false;

    /* the current layer */
    int m_extent = 0;
    std::vector<Key> m_keys;
    std::vector<LayerValue> m_values;

    /* the current feature */
    std::vector<Vertex> m_vertices;
    std::vector<std::size_t> m_starts; /**< The first vertex of each line */
    std::uint32_t m_first_property = 0;

    std::vector<Vertex> m_line;

    /* the current area */
    RingList m_rings, m_cut_rings;
    std::vector<std::size_t> m_borders;                             /**< The rings that aren't holes */
    std::vector<std::pair<std::size_t, std::size_t>> m_hole_owners; /**< The border, and the hole that is in it */
    std::size_t m_hole_checks = 0;                                  /**< Of all areas, see #max_hole_checks */

    /** A part of a ring that is on the right side of a cut, as a range of #m_piece_points */
    struct Piece {
        std::size_t begin = 0, end = 0;
        std::size_t next = 0; /**< The one that follows on the border of the cut area */
        bool used = false;
    };
    struct Crossing {
        double position = 0; /**< Along the cut */
        std::size_t piece = 0;
        bool is_end = false; /**< Of the piece */
    };
    std::vector<Vertex> m_piece_points;
    std::vector<Piece> m_pieces;
    std::vector<Crossing> m_crossings;

    void report(const char *what) {
        if (!problem) problem = what;
    }

    void checkMemory(std::size_t bytes) {
        if (bytes > max_memory) m_too_big = true;
    }
    std::size_t memory() const {
        return m_items.size() * sizeof(Item) + m_parts.size() * sizeof(m_parts[0]) +
               m_properties.size() * sizeof(Property) + m_points.size() * sizeof(Point) + m_texts.size();
    }

    Item nextItem(enum item_type type) const {
        Item ret;
        ret.type = type;
        ret.part = static_cast<std::uint32_t>(m_parts.size());
        ret.property = m_first_property;
        ret.property_end = static_cast<std::uint32_t>(m_properties.size());
        ret.extent = static_cast<std::int16_t>(m_extent);
        return ret;
    }

    void addLayer(Bytes data) {
        std::uint64_t extent = 4096;
        m_keys.clear();
        m_values.clear();
        ProtobufReader layer(data);
        while (layer.next() && !m_too_big) {
            switch (layer.field()) {
                case 3: {
                    const auto key =
                        std::ranges::find(keys, to_text(layer.bytes()), &decltype(keys)::value_type::first);
                    m_keys.push_back(key == keys.end() ? Key::Unknown : key->second);
                    break;
                }
                case 4:
                    m_values.push_back(readValue(layer.bytes()));
                    break;
                case 5:
                    extent = layer.number();
                    break;
                default:
                    layer.skip();
            }
            checkMemory(m_keys.size() * sizeof(Key) + m_values.size() * sizeof(LayerValue));
        }
        if (layer.failed()) return report("a layer is damaged");
        if (!extent || extent > max_extent) return report("a layer has a wrong size");
        m_extent = static_cast<int>(extent);
        /* the keys and values can be after the features that use them */
        ProtobufReader again(data);
        while (again.next() && !m_too_big) {
            if (again.field() == 2)
                addFeature(again.bytes());
            else
                again.skip();
        }
    }

    LayerValue readValue(Bytes data) {
        LayerValue ret;
        ProtobufReader value(data);
        while (value.next()) {
            switch (value.field()) {
                case 1:
                    ret.text = to_text(value.bytes());
                    break;
                case 2:
                    ret.number = value.fixed32();
                    break;
                case 3:
                    ret.number = value.fixed64();
                    break;
                case 4:
                    ret.number = static_cast<double>(static_cast<std::int64_t>(value.number()));
                    break;
                case 5:
                    ret.number = static_cast<double>(value.number());
                    break;
                case 6:
                    ret.number = static_cast<double>(value.signedNumber());
                    break;
                case 7:
                    ret.number = value.number() ? 1 : 0;
                    break;
                default:
                    value.skip();
            }
        }
        if (value.failed()) {
            report("a value is damaged");
            return {};
        }
        if (ret.number && !std::isfinite(*ret.number)) ret.number.reset();
        return ret;
    }

    void addFeature(Bytes data) {
        Bytes tags, geometry;
        std::uint64_t kind = 0;
        ProtobufReader feature(data);
        while (feature.next()) {
            switch (feature.field()) {
                case 2:
                    tags = feature.bytes();
                    break;
                case 3:
                    kind = feature.number();
                    break;
                case 4:
                    geometry = feature.bytes();
                    break;
                default:
                    feature.skip();
            }
        }
        if (feature.failed()) return report("a feature is damaged");

        std::array<LayerValue *, keys.size() + 1> values{};
        ProtobufReader indices(tags);
        while (!indices.atEnd()) {
            const std::uint64_t key = indices.varint(), value = indices.varint();
            if (indices.failed() || key >= m_keys.size() || value >= m_values.size())
                return report("a feature has a wrong attribute");
            values[static_cast<std::size_t>(m_keys[key])] = &m_values[value];
        }
        LayerValue *name = values[static_cast<std::size_t>(Key::Type)];
        if (!name || !name->text) return;
        if (!name->type) name->type = ItemType::fromName(*name->text);
        const ItemType type = *name->type;
        const std::uint64_t expected = type.isPoint() ? 1 : type.isArea() ? 3 : 2;
        /* it is from a newer map, or from one that isn't made for Navit */
        if (type == type_none || kind != expected) return;

        if (!readGeometry(geometry)) return report("a feature has wrong coordinates");
        if (m_too_big) return;
        const std::size_t first_item = m_items.size();
        m_first_property = static_cast<std::uint32_t>(m_properties.size());
        addProperties(type, values);
        if (type.isPoint())
            addPoints(type);
        else if (type.isArea())
            addAreas(type);
        else
            for (std::size_t i = 0; i < m_starts.size() && !m_too_big; i++) addLine(type, line(i));
        if (m_items.size() == first_item) m_properties.resize(m_first_property);
    }

    void addProperties(ItemType type, const std::array<LayerValue *, keys.size() + 1> &values) {
        const auto text = [&](Key key, enum attr_type attribute) {
            LayerValue *value = values[static_cast<std::size_t>(key)];
            if (!value || !value->text) return;
            if (!value->text_offset) {
                value->text_offset = static_cast<std::int32_t>(m_texts.size());
                m_texts += *value->text;
            }
            m_properties.push_back({attribute, *value->text_offset, static_cast<std::int32_t>(value->text->size())});
        };
        const auto number = [&](Key key) {
            const LayerValue *value = values[static_cast<std::size_t>(key)];
            return value ? value->number : std::nullopt;
        };
        const std::optional<int> default_flags = type.defaultFlags();
        text(
            Key::Name, default_flags       ? attr_street_name
                       : type.isDistrict() ? attr_district_name
                       : type.isTown()     ? attr_town_name
                                           : attr_label);
        text(Key::Ref, attr_street_name_systematic);
        text(Key::Network, attr_street_network);
        text(Key::HouseNumber, attr_house_number);

        int flags = 0;
        if (const double oneway = number(Key::Oneway).value_or(0); oneway != 0)
            flags |= oneway > 0 ? AF_ONEWAY | AF_ROUNDABOUT_VALID : AF_ONEWAYREV | AF_ROUNDABOUT_VALID;
        if (number(Key::Roundabout).value_or(0) != 0) flags |= AF_ONEWAY | AF_ROUNDABOUT | AF_ROUNDABOUT_VALID;
        if (number(Key::Tunnel).value_or(0) != 0) flags |= AF_UNDERGROUND;
        if (flags && default_flags) m_properties.push_back({attr_flags, *default_flags | flags});

        /** In meters, 0 if it isn't known or can't be right */
        const auto meters = [&](Key key, Key level_key) {
            for (const double height : {number(key).value_or(0), number(level_key).value_or(0) * meters_per_level}) {
                if (height > 0 && height <= max_height) return height;
            }
            return 0.;
        };
        text(Key::Building, attr_building);
        const double height = meters(Key::Height, Key::Levels), min_height = meters(Key::MinHeight, Key::MinLevel);
        const int top = height > 0 ? std::max(static_cast<int>(std::lround(height)), 1) : 0;
        int bottom = static_cast<int>(std::lround(min_height));
        /* a thin roof above a street stays there, although both are rounded to the same number */
        if (bottom == top && min_height < height) bottom--;
        if (top) m_properties.push_back({attr_height, top});
        if (bottom > 0) m_properties.push_back({attr_min_height, bottom});

        /* All streets have a limit, but the position gets it from the data for routes. Here it would only need memory.
         */
        if (type == type_tec_common) {
            if (const double limit = number(Key::MaxSpeed).value_or(0); limit > 0 && limit <= max_limit)
                m_properties.push_back({attr_maxspeed, static_cast<int>(std::lround(limit))});
            if (const std::optional<double> direction = number(Key::Direction);
                direction && *direction >= 0 && *direction <= 360)
                m_properties.push_back({attr_direction, static_cast<int>(std::lround(*direction)) % 360});
            text(Key::Enforcement, attr_camera_enforcement);
        }
        if (type == type_rail_light && number(Key::Tram).value_or(0) != 0) m_properties.push_back({attr_rail_tram, 1});
        /* the ones that aren't streets are railways */
        if (!type.isPoint() && !type.isArea() && !default_flags) text(Key::Service, attr_rail_service);
        if (type == type_poi_level_crossing) text(Key::Barrier, attr_crossing_barrier);
        if (default_flags && values[static_cast<std::size_t>(Key::Hazard)]) {
            text(Key::Hazard, attr_street_hazard);
            text(Key::Hours, attr_open_hours);
        }
    }

    /**
     * Reads the commands of a geometry: go to a point, a line to a point, close the line
     *
     * @return Whether they are right. #m_vertices and #m_starts have the lines then, unless they are too big.
     */
    bool readGeometry(Bytes data) {
        enum { Move = 1, Draw = 2, Close = 7 };
        m_vertices.clear();
        m_starts.clear();
        ProtobufReader commands(data);
        std::int64_t position[2] = {};
        while (!commands.atEnd()) {
            const std::uint64_t value = commands.varint(), command = value & 7, count = value >> 3;
            /* areas are always closed */
            if (command == Close && !commands.failed()) continue;
            /* a point needs at least two bytes, so a few of them can't keep us busy for a long time */
            if (commands.failed() || count > commands.left() / 2) return false;
            if (command != Move && (command != Draw || m_starts.empty())) return false;
            checkMemory((m_vertices.size() + count) * (sizeof(Vertex) + sizeof(m_starts[0])));
            if (m_too_big) return true;
            for (std::uint64_t i = 0; i < count; i++) {
                for (std::int64_t &coordinate : position) {
                    const std::uint64_t step = commands.varint();
                    if (commands.failed() || step > std::numeric_limits<std::uint32_t>::max()) return false;
                    coordinate += ProtobufReader::zigzag(step);
                    if (std::abs(coordinate) > std::numeric_limits<std::int32_t>::max()) return false;
                }
                if (command == Move) m_starts.push_back(m_vertices.size());
                m_vertices.push_back({static_cast<std::int32_t>(position[0]), static_cast<std::int32_t>(position[1])});
            }
        }
        return true;
    }
    Line line(std::size_t i) const { return lines(i, i + 1); }
    /** All points from the line `first` up to the one before `end` */
    Line lines(std::size_t first, std::size_t end) const {
        const std::size_t begin = m_starts[first];
        return Line(m_vertices).subspan(begin, (end < m_starts.size() ? m_starts[end] : m_vertices.size()) - begin);
    }

    /**
     * Add a line, the border of an area or one of its holes to the last item. It must not be outside of the tile.
     *
     * @param is_closed The last point is the same as the first one, like for the areas of other maps
     */
    void addPart(Line line, bool is_closed = false) {
        m_parts.push_back(static_cast<std::uint32_t>(m_points.size()));
        const auto add = [&](Vertex p) {
            m_points.push_back({static_cast<std::int16_t>(p.x), static_cast<std::int16_t>(p.y)});
        };
        std::ranges::for_each(line, add);
        if (is_closed && line.front() != line.back()) add(line.front());
        checkMemory(memory());
    }
    void addItem(enum item_type type, Line line, int cut = 0) {
        const VertexBox box = VertexBox::around(line);
        Item &item = m_items.emplace_back(nextItem(type));
        item.box = {
            static_cast<std::int16_t>(box.x0), static_cast<std::int16_t>(box.y0), static_cast<std::int16_t>(box.x1),
            static_cast<std::int16_t>(box.y1)};
        item.cut = static_cast<std::uint8_t>(cut);
        addPart(line, ItemType(type).isArea());
    }

    void addPoints(enum item_type type) {
        for (const Vertex &p : m_vertices) {
            /* the other ones are in the tiles beside this one, too */
            if (p.x < 0 || p.y < 0 || p.x >= m_extent || p.y >= m_extent) continue;
            addItem(type, {&p, 1});
            if (m_too_big) return;
        }
    }

    /** Add the parts of a line that are in the tile */
    void addLine(enum item_type type, Line line) {
        if (line.size() < 2) return;
        const VertexBox box = VertexBox::around(line);
        if (box.x0 >= 0 && box.y0 >= 0 && box.x1 <= m_extent && box.y1 <= m_extent) return addItem(type, line);
        m_line.clear();
        const auto finish = [&] {
            if (m_line.size() >= 2) addItem(type, m_line);
            m_line.clear();
        };
        for (std::size_t i = 1; i < line.size(); i++) {
            const auto segment = inside(line[i - 1], line[i]);
            if (!segment) continue;
            /* the line was outside in between */
            if (m_line.empty() || m_line.back() != segment->first) {
                finish();
                m_line.push_back(segment->first);
            }
            if (m_line.back() != segment->second) m_line.push_back(segment->second);
        }
        finish();
    }

    /** @return The part of a segment that is in the tile. The next tile gets the same point on the border. */
    std::optional<std::pair<Vertex, Vertex>> inside(Vertex p, Vertex q) const {
        double from = 0, to = 1;
        for (const auto &[begin, end] : {std::pair<double, double>(p.x, q.x), {p.y, q.y}}) {
            const double delta = end - begin;
            if (delta == 0) {
                if (begin < 0 || begin > m_extent) return std::nullopt;
                continue;
            }
            const double a = -begin / delta, b = (m_extent - begin) / delta;
            from = std::max(from, std::min(a, b));
            to = std::min(to, std::max(a, b));
        }
        if (from > to) return std::nullopt;
        const auto at = [&](double t) {
            return Vertex{
                static_cast<std::int32_t>(std::lround(p.x + t * (static_cast<double>(q.x) - p.x))),
                static_cast<std::int32_t>(std::lround(p.y + t * (static_cast<double>(q.y) - p.y)))};
        };
        return std::pair(at(from), at(to));
    }

    /** @return Twice the size of a ring, the sign tells its direction */
    static double size(Line ring) {
        double ret = 0;
        for (std::size_t i = 0; i < ring.size(); i++) {
            const Vertex p = ring[i], q = ring[i + 1 < ring.size() ? i + 1 : 0];
            ret += static_cast<double>(p.x) * q.y - static_cast<double>(q.x) * p.y;
        }
        return ret;
    }

    void addAreas(enum item_type type) {
        /* The borders of areas and the ones of holes have opposite directions. Which is which should be the same in all
         * tiles, but some programs turn simplified areas around. The first ring is never a hole. */
        const auto is_empty = [&](std::size_t i) { return size(line(i)) == 0; };
        std::size_t i = 0;
        while (i < m_starts.size() && is_empty(i)) i++;
        if (i == m_starts.size()) return;
        const bool direction = size(line(i)) > 0;
        while (i < m_starts.size() && !m_too_big) {
            const std::size_t border = i++;
            const auto is_hole = [&] {
                return i < m_starts.size() && (is_empty(i) || (size(line(i)) > 0) != direction);
            };
            while (is_hole()) i++;
            addArea(type, border, i);
        }
    }

    /** @param end One after the last hole, the first one follows the border */
    void addArea(enum item_type type, std::size_t border, std::size_t end) {
        const Line points = lines(border, end);
        if (points.size() > max_area_points) return report("an area has too many points");
        const VertexBox box = VertexBox::around(line(border));
        if (box.x0 >= m_extent || box.y0 >= m_extent || box.x1 <= 0 || box.y1 <= 0) return;
        const int cut = (box.x0 < 0 ? VectorTile::West : 0) | (box.y0 < 0 ? VectorTile::North : 0) |
                        (box.x1 > m_extent ? VectorTile::East : 0) | (box.y1 > m_extent ? VectorTile::South : 0);
        if (const VertexBox all = end == border + 1 ? box : VertexBox::around(points);
            all.x0 >= 0 && all.y0 >= 0 && all.x1 <= m_extent && all.y1 <= m_extent) {
            /* nearly all of them are not cut */
            if (isFlat(box)) return;
            addItem(type, line(border));
            for (std::size_t i = border + 1; i < end && !m_too_big; i++) {
                if (size(line(i)) != 0) addPart(line(i), true);
            }
            return;
        }
        /* The next tile has the rest. It would be darker where both draw an area that is a bit transparent. But a real
         * border that is along the cut can only be told from it if the area goes further, see ItemReader::cutAt(). */
        const int margin = std::max(m_extent / 512, 1);
        int overlap = 0;
        for (std::size_t i = border; cut && !overlap && i < end; i++) {
            if (isAlongCut(line(i), cut, margin)) overlap = margin;
        }
        cutArea(border, end, overlap);

        m_borders.clear();
        for (std::size_t i = 0; i < m_rings.size(); i++) {
            if (!m_rings.isHole(i) && !isFlat(m_rings[i])) m_borders.push_back(i);
        }
        m_hole_owners.clear();
        for (std::size_t i = 0; i < m_rings.size() && !m_borders.empty(); i++) {
            if (!m_rings.isHole(i) || isFlat(m_rings[i])) continue;
            const std::optional<std::size_t> owner = borderAround(m_rings[i]);
            if (!owner) return report("an area has too many holes");
            m_hole_owners.emplace_back(*owner, i);
        }
        std::ranges::sort(m_hole_owners);
        auto hole = m_hole_owners.begin();
        const std::uint32_t whole_size = type == type_poly_building ? wholeSize(line(border), box) : 0;
        for (const std::size_t i : m_borders) {
            addItem(type, m_rings[i], cut);
            m_items.back().whole_size = whole_size;
            for (; hole != m_hole_owners.end() && hole->first == i; ++hole) addPart(m_rings[hole->second], true);
            if (m_too_big) return;
        }
    }

    /**
     * @brief Get the size of an area that is cut, in square units
     *
     * The ring only has all of the area if the overlap of the tiles is larger than the rest that is in the next one.
     * The other tile has to come to the same result, so the part of this one has to be that small as well.
     *
     * @return 0 if one of the tiles may have less of it
     */
    std::uint32_t wholeSize(Line border, const VertexBox &box) const {
        const int overlap = m_extent / min_overlap;
        const auto is_small = [&](int begin, int end) {
            return (begin >= 0 || end < overlap) && (end <= m_extent || begin > m_extent - overlap) &&
                   begin > -overlap && end < m_extent + overlap;
        };
        if (!is_small(box.x0, box.x1) || !is_small(box.y0, box.y1)) return 0;
        return static_cast<std::uint32_t>(std::abs(size(border)) / 2);
    }

    /** Whether nothing is left of a ring but a line along the side where it was cut */
    static bool isFlat(Line ring) { return isFlat(VertexBox::around(ring)); }
    static bool isFlat(const VertexBox &box) { return box.x0 == box.x1 || box.y0 == box.y1; }

    /** @return Which one of #m_borders a hole is in, nothing if it would take too long to find it */
    std::optional<std::size_t> borderAround(Line hole) {
        std::size_t ret = m_borders.front();
        if (m_borders.size() == 1) return ret;
        std::ptrdiff_t most = -1;
        const VertexBox box = VertexBox::around(hole);
        for (const std::size_t i : m_borders) {
            const Line border = m_rings[i];
            m_hole_checks += border.size();
            const VertexBox outer = VertexBox::around(border);
            if (box.x0 < outer.x0 || box.y0 < outer.y0 || box.x1 > outer.x1 || box.y1 > outer.y1) continue;
            m_hole_checks += border.size() * hole.size();
            if (m_hole_checks > max_hole_checks) return std::nullopt;
            /* some of its points can be exactly on the border */
            const std::ptrdiff_t inside = std::ranges::count_if(hole, [&](Vertex p) { return isInside(border, p); });
            if (inside > most) {
                most = inside;
                ret = i;
            }
        }
        return m_hole_checks > max_hole_checks ? std::nullopt : std::make_optional(ret);
    }

    static bool isInside(Line ring, Vertex p) {
        bool ret = false;
        for (std::size_t i = 0; i < ring.size(); i++) {
            const Vertex a = ring[i], b = ring[i + 1 < ring.size() ? i + 1 : 0];
            if ((a.y > p.y) == (b.y > p.y)) continue;
            const double x = a.x + (static_cast<double>(p.y) - a.y) / (static_cast<double>(b.y) - a.y) *
                                       (static_cast<double>(b.x) - a.x);
            if (p.x < x) ret = !ret;
        }
        return ret;
    }

    /** Whether some of a ring is along a side of the tile where its area is cut */
    bool isAlongCut(Line ring, int cut, int margin) const {
        const auto is_along = [&](std::int64_t p, std::int64_t q, int side) {
            return std::abs(p - side) <= margin && std::abs(q - side) <= margin;
        };
        for (std::size_t i = 0; i < ring.size(); i++) {
            const Vertex p = ring[i], q = ring[i + 1 < ring.size() ? i + 1 : 0];
            if (std::abs(std::int64_t(p.y) - q.y) > margin &&
                ((cut & VectorTile::West && is_along(p.x, q.x, 0)) ||
                 (cut & VectorTile::East && is_along(p.x, q.x, m_extent))))
                return true;
            if (std::abs(std::int64_t(p.x) - q.x) > margin &&
                ((cut & VectorTile::North && is_along(p.y, q.y, 0)) ||
                 (cut & VectorTile::South && is_along(p.y, q.y, m_extent))))
                return true;
        }
        return false;
    }

    /**
     * Cut off what is outside of the tile. #m_rings has the rest: its borders and holes, or nothing.
     *
     * @param border The first line of the area
     * @param overlap How far it can go beyond the sides
     */
    void cutArea(std::size_t border, std::size_t end, int overlap) {
        m_rings.clear();
        for (std::size_t i = border; i < end; i++) {
            if (i == border || size(line(i)) != 0) m_rings.add(line(i), i != border);
        }
        for (const auto &[axis, side, sign] :
             {std::tuple(&Vertex::x, -overlap, 1),
              {&Vertex::y, -overlap, 1},
              {&Vertex::x, m_extent + overlap, -1},
              {&Vertex::y, m_extent + overlap, -1}})
            cutSide(axis, side, sign);
    }

    /**
     * Cut #m_rings at a line. A ring can become several ones, for example the teeth of a comb. If they were connected,
     * there would be a line along the side of the tile where the area isn't.
     *
     * @param sign 1 if everything below the side is cut off, -1 for everything above it
     */
    void cutSide(std::int32_t Vertex::*axis, int side, int sign) {
        const auto is_outside = [&](Vertex p) { return sign > 0 ? p.*axis < side : p.*axis > side; };
        if (std::ranges::none_of(m_rings.points(), is_outside)) return;
        m_cut_rings.clear();
        for (std::size_t i = 0; i < m_rings.size(); i++) {
            const Line ring = m_rings[i];
            const auto outside = std::ranges::find_if(ring, is_outside);
            if (outside == ring.end()) {
                m_cut_rings.add(ring, m_rings.isHole(i));
                continue;
            }
            findPieces(ring, outside - ring.begin(), axis, side, is_outside);
            connectPieces();
            for (Piece &first : m_pieces) {
                if (first.used) continue;
                for (Piece *piece = &first; !piece->used; piece = &m_pieces[piece->next]) {
                    piece->used = true;
                    m_cut_rings.append(Line(m_piece_points).subspan(piece->begin, piece->end - piece->begin));
                }
                m_cut_rings.finish(m_rings.isHole(i));
            }
        }
        std::swap(m_rings, m_cut_rings);
    }

    /** @param first A point of the ring that is outside */
    void findPieces(Line ring, std::size_t first, std::int32_t Vertex::*axis, int side, const auto &is_outside) {
        m_piece_points.clear();
        m_pieces.clear();
        m_crossings.clear();
        std::int32_t Vertex::*const along = axis == &Vertex::x ? &Vertex::y : &Vertex::x;
        const auto add = [&](Vertex p) {
            if (m_piece_points.size() == m_pieces.back().begin || m_piece_points.back() != p)
                m_piece_points.push_back(p);
        };
        Vertex p = ring[first];
        bool p_outside = true;
        for (std::size_t i = first + 1; i <= first + ring.size(); i++) {
            const Vertex q = ring[i < ring.size() ? i : i - ring.size()];
            const bool q_outside = is_outside(q);
            if (p_outside != q_outside) {
                /* the next tile has to get the same point, also if its ring has the other direction */
                const auto [a, b] = p.*axis > q.*axis ? std::pair(q, p) : std::pair(p, q);
                const double part = (static_cast<double>(side) - a.*axis) / (static_cast<double>(b.*axis) - a.*axis),
                             position = a.*along + part * (static_cast<double>(b.*along) - a.*along);
                if (p_outside) m_pieces.push_back({.begin = m_piece_points.size()});
                m_crossings.push_back({position, m_pieces.size() - 1, q_outside});
                Vertex crossing;
                crossing.*axis = side;
                crossing.*along = static_cast<std::int32_t>(std::lround(position));
                add(crossing);
                if (q_outside) m_pieces.back().end = m_piece_points.size();
            }
            if (!q_outside) add(q);
            p = q;
            p_outside = q_outside;
        }
    }

    /** Find out which piece follows on which other one. Along the cut, the area is between the first and the second
     * crossing, between the third and the fourth one, and so on. */
    void connectPieces() {
        std::ranges::sort(m_crossings, {}, &Crossing::position);
        for (std::size_t i = 0; i < m_crossings.size(); i += 2) {
            const Crossing &a = m_crossings[i];
            /* The order isn't known where the ring only touches the cut. More than a few of them can't be right. */
            std::size_t other = i + 1;
            while (other < i + 8 && other + 1 < m_crossings.size() && m_crossings[other].is_end == a.is_end &&
                   m_crossings[other + 1].position == m_crossings[i + 1].position)
                other++;
            std::swap(m_crossings[i + 1], m_crossings[other]);
            const Crossing &b = m_crossings[i + 1];
            if (a.is_end == b.is_end) {
                /* the ring crosses itself, a line along the cut is better than a wrong area */
                for (std::size_t j = 0; j < m_pieces.size(); j++) m_pieces[j].next = (j + 1) % m_pieces.size();
                return;
            }
            m_pieces[a.is_end ? a.piece : b.piece].next = a.is_end ? b.piece : a.piece;
        }
    }
};

}  // namespace

CachedFile::Made VectorTile::decode(std::span<const unsigned char> data, const char *&problem) {
    Decoder decoder;
    decoder.problem = problem;
    decoder.addTile(data);
    if (decoder.problem) problem = decoder.problem;
    return decoder.result();
}

VectorTile::VectorTile(const unsigned char *decoded) {
    const auto next = [&begin = decoded]<class T>(const T *, std::size_t size) {
        const std::span ret(reinterpret_cast<const T *>(begin), size);
        begin += ret.size_bytes();
        return ret;
    };
    const Header header = next(static_cast<const Header *>(nullptr), 1)[0];
    m_items = next(m_items.data(), header.items);
    m_parts = next(m_parts.data(), header.parts);
    m_properties = next(m_properties.data(), header.properties);
    m_points = next(m_points.data(), header.points);
    m_texts = {reinterpret_cast<const char *>(decoded), header.text_size};
    m_is_damaged = header.is_damaged != 0;
}
