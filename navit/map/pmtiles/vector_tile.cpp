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

/** The attributes that are needed to draw the map */
enum class Key { Unknown, Type, Name, Ref, HouseNumber, Height, Levels, Oneway, Roundabout, Tunnel };

constexpr std::array<std::pair<std::string_view, Key>, 9> keys{{
    {"type", Key::Type},
    {"name", Key::Name},
    {"ref", Key::Ref},
    {"housenumber", Key::HouseNumber},
    {"height", Key::Height},
    {"levels", Key::Levels},
    {"oneway", Key::Oneway},
    {"roundabout", Key::Roundabout},
    {"tunnel", Key::Tunnel},
}};

constexpr double meters_per_level = 3;
/** Nothing is higher, so it must be a mistake in the map */
constexpr double max_height = 1000;

/** There has to be room for the overlap in 16 bits */
constexpr std::uint64_t max_extent = 16384;

/**
 * For the items of a tile, and for the lists that are needed to decode it, in bytes. The biggest tile of Wales needs
 * 4 MB. Without a limit a damaged file of a few kB could need gigabytes, because repeated points and values compress
 * very well.
 */
constexpr std::size_t max_memory = 64 << 20;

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

/** A value of a layer: a text or a number, or nothing if it is damaged */
struct LayerValue {
    std::optional<std::string_view> text;
    std::optional<double> number;
    std::optional<std::int32_t> text_offset; /**< In the texts of the result, once an item has used it */
    std::optional<enum item_type> type;      /**< The type with this name, once it was needed */
};

/* The result consists of this and then the lists, ordered by their alignment */
struct Header {
    std::uint32_t items = 0, parts = 0, properties = 0, points = 0, text_size = 0;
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
        const Header header{count(m_items), count(m_parts), count(m_properties), count(m_points), count(m_texts)};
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

    std::vector<Vertex> m_ring, m_cut_ring;
    std::vector<Vertex> m_line;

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
        text(Key::HouseNumber, attr_house_number);

        int flags = 0;
        if (const double oneway = number(Key::Oneway).value_or(0); oneway != 0)
            flags |= oneway > 0 ? AF_ONEWAY | AF_ROUNDABOUT_VALID : AF_ONEWAYREV | AF_ROUNDABOUT_VALID;
        if (number(Key::Roundabout).value_or(0) != 0) flags |= AF_ONEWAY | AF_ROUNDABOUT | AF_ROUNDABOUT_VALID;
        if (number(Key::Tunnel).value_or(0) != 0) flags |= AF_UNDERGROUND;
        if (flags && default_flags) m_properties.push_back({attr_flags, *default_flags | flags});

        std::optional<double> height = number(Key::Height);
        if (!height && number(Key::Levels)) height = *number(Key::Levels) * meters_per_level;
        if (height && *height > 0 && *height <= max_height)
            m_properties.push_back({attr_height, std::max(static_cast<int>(std::lround(*height)), 1)});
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
    Line line(std::size_t i) const {
        const std::size_t begin = m_starts[i], end = i + 1 < m_starts.size() ? m_starts[i + 1] : m_vertices.size();
        return Line(m_vertices).subspan(begin, end - begin);
    }

    /** Add a line, the border of an area or one of its holes to the last item. It must not be outside of the tile. */
    void addPart(Line line) {
        m_parts.push_back(static_cast<std::uint32_t>(m_points.size()));
        for (const Vertex p : line)
            m_points.push_back({static_cast<std::int16_t>(p.x), static_cast<std::int16_t>(p.y)});
        checkMemory(memory());
    }
    void addItem(enum item_type type, Line line, int cut = 0) {
        const VertexBox box = VertexBox::around(line);
        Item &item = m_items.emplace_back(nextItem(type));
        item.box = {
            static_cast<std::int16_t>(box.x0), static_cast<std::int16_t>(box.y0), static_cast<std::int16_t>(box.x1),
            static_cast<std::int16_t>(box.y1)};
        item.cut = static_cast<std::uint8_t>(cut);
        addPart(line);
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
        const VertexBox box = VertexBox::around(line(border));
        if (box.x0 >= m_extent || box.y0 >= m_extent || box.x1 <= 0 || box.y1 <= 0) return;
        const int cut = (box.x0 < 0 ? VectorTile::West : 0) | (box.y0 < 0 ? VectorTile::North : 0) |
                        (box.x1 > m_extent ? VectorTile::East : 0) | (box.y1 > m_extent ? VectorTile::South : 0);
        /* The next tile has the rest. It would be darker where both draw an area that is a bit transparent. But a real
         * border that is along the cut can only be told from it if the area goes further, see ItemReader::cutAt(). */
        const int margin = std::max(m_extent / 512, 1);
        int overlap = 0;
        for (std::size_t i = border; cut && !overlap && i < end; i++) {
            if (isAlongCut(line(i), cut, margin)) overlap = margin;
        }
        if (!cutRing(line(border), overlap)) return;
        addItem(type, m_ring, cut);
        for (std::size_t i = border + 1; i < end && !m_too_big; i++) {
            if (size(line(i)) != 0 && cutRing(line(i), overlap)) addPart(m_ring);
        }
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
     * Cut off what is outside of the tile, and close the ring. Two parts of the area can be connected by a line along
     * the side, which can't be seen.
     *
     * @param overlap How far it can go beyond the sides
     * @return Whether something is left, it is in #m_ring
     */
    bool cutRing(Line ring, int overlap) {
        m_ring.assign(ring.begin(), ring.end());
        for (const auto &[axis, side, sign] :
             {std::tuple(&Vertex::x, -overlap, 1),
              {&Vertex::y, -overlap, 1},
              {&Vertex::x, m_extent + overlap, -1},
              {&Vertex::y, m_extent + overlap, -1}})
            cutSide(axis, side, sign);
        if (m_ring.empty()) return false;
        const VertexBox box = VertexBox::around(m_ring);
        if (box.x0 == box.x1 || box.y0 == box.y1) return false;
        /* like the areas of other maps */
        if (m_ring.front() != m_ring.back()) m_ring.push_back(m_ring.front());
        return true;
    }

    /** @param sign 1 if everything below the side is cut off, -1 for everything above it */
    void cutSide(std::int32_t Vertex::*axis, int side, int sign) {
        const auto is_inside = [&](Vertex p) { return sign > 0 ? p.*axis >= side : p.*axis <= side; };
        if (std::ranges::all_of(m_ring, is_inside)) return;
        std::int32_t Vertex::*const along = axis == &Vertex::x ? &Vertex::y : &Vertex::x;
        m_cut_ring.clear();
        for (std::size_t i = 0; i < m_ring.size(); i++) {
            Vertex p = m_ring[i], q = m_ring[i + 1 < m_ring.size() ? i + 1 : 0];
            const bool p_inside = is_inside(p);
            if (p_inside) m_cut_ring.push_back(p);
            if (p_inside == is_inside(q)) continue;
            /* the next tile has to get the same point, also if its ring has the other direction */
            if (p.*axis > q.*axis) std::swap(p, q);
            const double part = (static_cast<double>(side) - p.*axis) / (static_cast<double>(q.*axis) - p.*axis);
            Vertex crossing;
            crossing.*axis = side;
            crossing.*along =
                static_cast<std::int32_t>(std::lround(p.*along + part * (static_cast<double>(q.*along) - p.*along)));
            if (m_cut_ring.empty() || m_cut_ring.back() != crossing) m_cut_ring.push_back(crossing);
        }
        m_ring.swap(m_cut_ring);
    }
};

}  // namespace

CachedFile::Made VectorTile::decode(std::span<const unsigned char> data, const char *&problem) {
    Decoder decoder;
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
}
