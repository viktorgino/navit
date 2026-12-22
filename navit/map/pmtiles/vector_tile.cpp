#include "vector_tile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include "core/street_flags.h"
#include "protobuf_reader.h"

namespace {

using Bytes = ProtobufReader::Bytes;
using Point = VectorTile::Point;

/** The attributes of the map that Navit uses, see contrib/pmtiles/README.md */
enum class Key {
    Unknown,
    Type,
    Name,
    Ref,
    HouseNumber,
    Street,
    MaxSpeed,
    Height,
    Levels,
    Oneway,
    Roundabout,
    Tunnel,
    Toll,
};

constexpr std::array<std::pair<std::string_view, Key>, 12> keys{{
    {"type", Key::Type},
    {"name", Key::Name},
    {"ref", Key::Ref},
    {"housenumber", Key::HouseNumber},
    {"street", Key::Street},
    {"maxspeed", Key::MaxSpeed},
    {"height", Key::Height},
    {"levels", Key::Levels},
    {"oneway", Key::Oneway},
    {"roundabout", Key::Roundabout},
    {"tunnel", Key::Tunnel},
    {"toll", Key::Toll},
}};

constexpr double meters_per_level = 3;
/** Nothing is higher, so it must be a mistake in the map */
constexpr double max_height = 1000;

/** For the items of a tile, and for the lists of a layer, in bytes. The biggest tile of Wales needs 4 MB. Without a
 * limit a damaged file of a few kB could need gigabytes, because repeated points and values compress very well. */
constexpr std::size_t max_memory = 64 << 20;

std::string_view to_text(Bytes data) { return {reinterpret_cast<const char *>(data.data()), data.size()}; }

/** A value of a layer: a text or a number */
struct LayerValue {
    std::optional<VectorTile::TextPlace> text;
    std::optional<double> number;
    std::optional<enum item_type> type; /**< The type with this name, once it was needed */
};

int to_int(double value) { return static_cast<int>(std::clamp(std::round(value), -1e9, 1e9)); }

}  // namespace

class VectorTileDecoder {
   public:
    VectorTileDecoder() : m_tile(std::make_shared<VectorTile>()) {}

    std::shared_ptr<const VectorTile> run(Bytes data, const char *&error) {
        ProtobufReader tile(data);
        while (tile.next()) {
            if (tile.field() == 3)
                addLayer(tile.bytes());
            else
                tile.skip();
        }
        if (tile.failed()) fail("it ends too early");
        if (m_error) {
            error = m_error;
            return nullptr;
        }
        /* the ends of the last item */
        m_tile->m_items.push_back(nextItem(type_none));
        m_tile->m_parts.push_back(static_cast<std::uint32_t>(m_tile->m_points.size()));
        m_tile->m_items.shrink_to_fit();
        m_tile->m_parts.shrink_to_fit();
        m_tile->m_points.shrink_to_fit();
        m_tile->m_properties.shrink_to_fit();
        m_tile->m_texts.shrink_to_fit();
        return std::move(m_tile);
    }

   private:
    std::shared_ptr<VectorTile> m_tile;
    const char *m_error = nullptr;

    /* the current layer */
    int m_extent = 0;
    std::vector<Key> m_keys;
    std::vector<LayerValue> m_values;

    /* the current feature */
    std::vector<Point> m_line;
    std::uint32_t m_first_attribute = 0;

    void fail(const char *error) {
        if (!m_error) m_error = error;
    }

    void checkMemory(std::size_t bytes) {
        if (bytes > max_memory) fail("it is too big");
    }

    VectorTile::Item nextItem(enum item_type type) const {
        VectorTile::Item ret;
        ret.type = type;
        ret.part = static_cast<std::uint32_t>(m_tile->m_parts.size());
        ret.attribute = m_first_attribute;
        ret.attribute_end = static_cast<std::uint32_t>(m_tile->m_properties.size());
        ret.extent = static_cast<std::int16_t>(m_extent);
        return ret;
    }

    void addLayer(Bytes data) {
        /* the keys and values can be after the features that use them */
        std::vector<Bytes> features;
        std::uint64_t extent = 4096;
        m_keys.clear();
        m_values.clear();
        ProtobufReader layer(data);
        while (layer.next()) {
            switch (layer.field()) {
                case 2:
                    features.push_back(layer.bytes());
                    break;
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
                    extent = layer.varint();
                    break;
                default:
                    layer.skip();
            }
            checkMemory(
                features.size() * sizeof(Bytes) + m_keys.size() * sizeof(Key) + m_values.size() * sizeof(LayerValue));
            if (m_error) return;
        }
        if (layer.failed()) return fail("a layer is damaged");
        /* there has to be room for the overlap */
        if (!extent || extent > 16384) return fail("a layer has a wrong size");
        m_extent = static_cast<int>(extent);
        for (const Bytes feature : features) {
            addFeature(feature);
            if (m_error) return;
        }
    }

    LayerValue readValue(Bytes data) {
        LayerValue ret;
        ProtobufReader value(data);
        while (value.next()) {
            switch (value.field()) {
                case 1: {
                    const std::string_view text = to_text(value.bytes());
                    ret.text = {
                        static_cast<std::uint32_t>(m_tile->m_texts.size()), static_cast<std::uint32_t>(text.size())};
                    m_tile->m_texts += text;
                    break;
                }
                case 2:
                    ret.number = value.fixed32();
                    break;
                case 3:
                    ret.number = value.fixed64();
                    break;
                case 4:
                    ret.number = static_cast<double>(static_cast<std::int64_t>(value.varint()));
                    break;
                case 5:
                    ret.number = static_cast<double>(value.varint());
                    break;
                case 6:
                    ret.number = static_cast<double>(value.zigzag());
                    break;
                case 7:
                    ret.number = value.varint() ? 1 : 0;
                    break;
                default:
                    value.skip();
            }
        }
        if (value.failed()) fail("a value is damaged");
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
                    kind = feature.varint();
                    break;
                case 4:
                    geometry = feature.bytes();
                    break;
                default:
                    feature.skip();
            }
        }
        if (feature.failed()) return fail("a feature is damaged");

        enum item_type type = type_none;
        std::array<LayerValue *, keys.size() + 1> values{};
        ProtobufReader indices(tags);
        while (!indices.atEnd()) {
            const std::uint64_t key = indices.varint(), value = indices.varint();
            if (indices.failed() || key >= m_keys.size() || value >= m_values.size())
                return fail("a feature has a wrong attribute");
            values[static_cast<std::size_t>(m_keys[key])] = &m_values[value];
        }
        if (LayerValue *value = values[static_cast<std::size_t>(Key::Type)]; value && value->text) {
            if (!value->type) value->type = ItemType::fromName(m_tile->text(*value->text));
            type = *value->type;
        }
        const std::uint64_t expected = ItemType(type).isPoint() ? 1 : ItemType(type).isArea() ? 3 : 2;
        /* it is from a newer map, or from one that isn't made for Navit */
        if (type == type_none || kind != expected) return;

        const std::size_t first_item = m_tile->m_items.size();
        m_first_attribute = static_cast<std::uint32_t>(m_tile->m_properties.size());
        addProperties(type, values);
        if (kind == 1)
            addPoints(type, geometry);
        else
            addLines(type, geometry);
        if (m_tile->m_items.size() == first_item) m_tile->m_properties.resize(m_first_attribute);
    }

    void addProperties(ItemType type, const std::array<LayerValue *, keys.size() + 1> &values) {
        const auto value = [&](Key key) { return values[static_cast<std::size_t>(key)]; };
        const auto text = [&](Key key, enum attr_type attribute) {
            if (const LayerValue *found = value(key); found && found->text)
                m_tile->m_properties.push_back({attribute, *found->text});
        };
        const auto number = [&](Key key) {
            const LayerValue *found = value(key);
            return found ? found->number : std::nullopt;
        };
        const std::optional<int> default_flags = type.defaultFlags();
        text(
            Key::Name, default_flags       ? attr_street_name
                       : type.isDistrict() ? attr_district_name
                       : type.isTown()     ? attr_town_name
                                           : attr_label);
        text(Key::Ref, attr_street_name_systematic);
        text(Key::HouseNumber, attr_house_number);
        text(Key::Street, attr_street_name);

        int flags = 0;
        if (const double oneway = number(Key::Oneway).value_or(0); oneway != 0)
            flags |= oneway > 0 ? AF_ONEWAY | AF_ROUNDABOUT_VALID : AF_ONEWAYREV | AF_ROUNDABOUT_VALID;
        if (number(Key::Roundabout).value_or(0) != 0) flags |= AF_ONEWAY | AF_ROUNDABOUT | AF_ROUNDABOUT_VALID;
        if (number(Key::Tunnel).value_or(0) != 0) flags |= AF_UNDERGROUND;
        if (number(Key::Toll).value_or(0) != 0) flags |= AF_TOLL;
        if (const std::optional<double> speed = number(Key::MaxSpeed); speed && *speed > 0) {
            flags |= AF_SPEED_LIMIT;
            m_tile->m_properties.push_back({attr_maxspeed, to_int(*speed)});
        }
        if (flags && default_flags) m_tile->m_properties.push_back({attr_flags, *default_flags | flags});

        std::optional<double> height = number(Key::Height);
        if (!height && number(Key::Levels)) height = *number(Key::Levels) * meters_per_level;
        if (height && *height > 0 && *height <= max_height)
            m_tile->m_properties.push_back({attr_height, std::max(to_int(*height), 1)});
    }

    /** Add the points of #m_line to the last item */
    void addPart() {
        VectorTile::Item &item = m_tile->m_items.back();
        const bool first = item.part == m_tile->m_parts.size();
        m_tile->m_parts.push_back(static_cast<std::uint32_t>(m_tile->m_points.size()));
        m_tile->m_points.insert(m_tile->m_points.end(), m_line.begin(), m_line.end());
        checkMemory(
            m_tile->m_items.size() * sizeof(VectorTile::Item) + m_tile->m_parts.size() * sizeof(std::uint32_t) +
            m_tile->m_points.size() * sizeof(Point) + m_tile->m_properties.size() * sizeof(VectorTile::Property));
        if (!first) return;
        item.box = {m_line[0].x, m_line[0].y, m_line[0].x, m_line[0].y};
        for (const Point p : m_line) {
            item.box.x0 = std::min(item.box.x0, p.x), item.box.x1 = std::max(item.box.x1, p.x);
            item.box.y0 = std::min(item.box.y0, p.y), item.box.y1 = std::max(item.box.y1, p.y);
        }
    }

    /** Reads the commands of a geometry: go to a point, a line to a point, close the line */
    class Commands {
       public:
        enum Command { Move = 1, Line = 2, Close = 7 };

        explicit Commands(Bytes data) : m_data(data) {}

        /** @return `false` at the end or if there is a mistake */
        bool next() {
            while (!m_count) {
                if (m_data.atEnd()) return false;
                const std::uint64_t value = m_data.varint();
                m_command = static_cast<int>(value & 7);
                m_count = value >> 3;
                if (m_command != Move && m_command != Line && m_command != Close) m_valid = false;
                if (m_data.failed() || !m_valid) return false;
                /* otherwise a few bytes could keep us busy for a long time */
                if (m_command == Close) m_count = std::min<std::uint64_t>(m_count, 1);
            }
            m_count--;
            if (m_command == Close) return true;
            m_x += m_data.zigzag();
            m_y += m_data.zigzag();
            constexpr std::int64_t limit = std::numeric_limits<std::int32_t>::max();
            if (std::abs(m_x) > limit || std::abs(m_y) > limit) m_valid = false;
            return m_valid && !m_data.failed();
        }
        int command() const { return m_command; }
        /** What is far outside of the tile is moved closer. The center of a large area can be there. */
        Point point() const {
            using Limits = std::numeric_limits<std::int16_t>;
            const auto clamp = [](std::int64_t value) {
                return static_cast<std::int16_t>(std::clamp<std::int64_t>(value, Limits::min(), Limits::max()));
            };
            return {clamp(m_x), clamp(m_y)};
        }
        bool failed() const { return m_data.failed() || !m_valid; }

       private:
        ProtobufReader m_data;
        int m_command = 0;
        std::uint64_t m_count = 0;
        std::int64_t m_x = 0, m_y = 0;
        bool m_valid = true;
    };

    void addPoints(enum item_type type, Bytes geometry) {
        Commands commands(geometry);
        while (!m_error && commands.next()) {
            const Point p = commands.point();
            /* the other ones are in the tiles beside this one, too */
            if (p.x < 0 || p.y < 0 || p.x >= m_extent || p.y >= m_extent) continue;
            m_tile->m_items.push_back(nextItem(type));
            m_line.assign(1, p);
            addPart();
        }
        if (commands.failed()) fail("a point is damaged");
    }

    void addLines(enum item_type type, Bytes geometry) {
        const bool area = ItemType(type).isArea();
        m_line.clear();
        m_ring_of_area = false;
        m_direction = 0;
        Commands commands(geometry);
        while (!m_error && commands.next()) {
            if (commands.command() == Commands::Close) continue;
            if (commands.command() == Commands::Move) finishLine(type, area);
            m_line.push_back(commands.point());
        }
        if (commands.failed()) return fail("a line is damaged");
        finishLine(type, area);
    }

    void finishLine(enum item_type type, bool area) {
        if (area)
            addRing(type);
        else if (m_line.size() >= 2)
            addLine(type);
        m_line.clear();
    }

    bool m_ring_of_area = false; /**< Whether there is an area that a hole can belong to */
    int m_direction = 0;         /**< 1 or -1 for the direction of the borders of the areas, 0 before the first one */

    void addRing(enum item_type type) {
        if (m_line.size() < 3) return;
        /* The borders of areas and the ones of holes have opposite directions. Which is which should be the same in all
         * tiles, but some programs turn simplified areas around. The first ring is never a hole. */
        std::int64_t size = 0;
        for (std::size_t i = 0; i < m_line.size(); i++) {
            const Point p = m_line[i], q = m_line[(i + 1) % m_line.size()];
            size += std::int64_t(p.x) * q.y - std::int64_t(q.x) * p.y;
        }
        if (!size) return;
        const int direction = size < 0 ? -1 : 1;
        if (!m_direction) m_direction = direction;
        const bool hole = direction != m_direction;
        if (hole && !m_ring_of_area) return;
        if (!hole) m_ring_of_area = false;
        cutRing();
        if (m_line.size() < 3) return;
        /* like the areas of other maps */
        if (m_line.front() != m_line.back()) m_line.push_back(m_line.front());
        if (!hole) {
            m_ring_of_area = true;
            m_tile->m_items.push_back(nextItem(type));
        }
        addPart();
    }

    /**
     * Cut off what is outside of the tile. The tiles beside this one have it, too: what is a bit transparent would be
     * darker there. Two parts of the area can be connected by a line along the border, which can't be seen.
     */
    void cutRing() {
        const auto cut = [this](std::int16_t Point::*axis, int border, int sign) {
            const auto inside = [&](Point p) { return (p.*axis - border) * sign >= 0; };
            if (std::ranges::all_of(m_line, inside)) return;
            std::vector<Point> ring;
            for (std::size_t i = 0; i < m_line.size(); i++) {
                const Point p = m_line[i], q = m_line[(i + 1) % m_line.size()];
                if (inside(p)) ring.push_back(p);
                if (inside(p) == inside(q)) continue;
                const double part = static_cast<double>(border - p.*axis) / (q.*axis - p.*axis);
                Point crossing{
                    static_cast<std::int16_t>(std::lround(p.x + part * (q.x - p.x))),
                    static_cast<std::int16_t>(std::lround(p.y + part * (q.y - p.y)))};
                if (ring.empty() || ring.back() != crossing) ring.push_back(crossing);
            }
            /* only its border touches the tile */
            if (std::ranges::all_of(ring, [&](Point p) { return p.*axis == border; })) ring.clear();
            m_line = std::move(ring);
        };
        cut(&Point::x, 0, 1);
        cut(&Point::y, 0, 1);
        cut(&Point::x, m_extent, -1);
        cut(&Point::y, m_extent, -1);
    }

    /** Add the parts of a line that are in the tile */
    void addLine(enum item_type type) {
        const auto inside = [this](Point p) { return p.x >= 0 && p.y >= 0 && p.x <= m_extent && p.y <= m_extent; };
        const auto add = [&] {
            if (m_line.size() >= 2) {
                m_tile->m_items.push_back(nextItem(type));
                addPart();
            }
            m_line.clear();
        };
        if (std::ranges::all_of(m_line, inside)) return add();

        const std::vector<Point> line = std::exchange(m_line, {});
        for (std::size_t i = 0; i + 1 < line.size(); i++) {
            Point p = line[i], q = line[i + 1];
            const bool continued = inside(q);
            if (!clip(p, q)) {
                add();
                continue;
            }
            if (m_line.empty()) m_line.push_back(p);
            if (q != m_line.back()) m_line.push_back(q);
            if (!continued) add();
        }
        add();
    }

    /** Cut off the parts of a segment that are outside of the tile. @return Whether something is left. */
    bool clip(Point &p, Point &q) const {
        double from = 0, to = 1;
        for (const auto &[begin, end] : {std::pair(p.x, q.x), {p.y, q.y}}) {
            const double delta = end - begin;
            if (delta == 0) {
                if (begin < 0 || begin > m_extent) return false;
                continue;
            }
            const double a = -begin / delta, b = (m_extent - begin) / delta;
            from = std::max(from, std::min(a, b));
            to = std::min(to, std::max(a, b));
        }
        if (from > to) return false;
        const auto at = [p, q](double t) {
            return Point{
                static_cast<std::int16_t>(std::lround(p.x + t * (q.x - p.x))),
                static_cast<std::int16_t>(std::lround(p.y + t * (q.y - p.y)))};
        };
        const Point first = at(from), last = at(to);
        p = first;
        q = last;
        return true;
    }
};

std::shared_ptr<const VectorTile> VectorTile::decode(std::span<const unsigned char> data, const char *&error) {
    return VectorTileDecoder().run(data, error);
}

std::size_t VectorTile::bytes() const {
    const auto size = [](const auto &list) { return list.capacity() * sizeof(list[0]); };
    return sizeof(*this) + size(m_items) + size(m_parts) + size(m_points) + size(m_properties) + m_texts.capacity();
}
