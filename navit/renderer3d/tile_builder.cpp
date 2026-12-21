#include "tile_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <ranges>
#include <unordered_map>

#include "map_camera.h"
#include "mesh_buffer.h"
#include "third_party/earcut.hpp"

extern "C" {
#include "attr.h"
#include "coord.h"
#include "item.h"
#include "map.h"
#include "mapset.h"
#include "projection.h"
#include "transform.h"
}

namespace {

using Position = std::array<double, 2>; /**< Relative to the south west corner of the tile */
using Ring = std::vector<Position>;

constexpr double default_building_height = 8; /**< In meters */

struct BuildItem {
    int flags = 0;
    int height = 0; /**< In meters, 0 if it isn't known */
    QString label;
    QString icon;
    Ring points;
    std::vector<Ring> holes;
};

using ItemMap = std::unordered_map<int, std::vector<BuildItem>>;

struct MapRectDeleter {
    void operator()(struct map_rect *mr) const { map_rect_destroy(mr); }
};

QString get_text(struct item *item, enum attr_type type) {
    struct attr attr;
    item_attr_rewind(item);
    if (!item_attr_get(item, type, &attr) || !attr.u.str) return {};
    if (!item->map || !map_requires_conversion(item->map)) return QString::fromUtf8(attr.u.str);
    char *text = map_convert_string(item->map, attr.u.str);
    const QString ret = QString::fromUtf8(text);
    map_convert_free(text);
    return ret;
}

/** Descriptions of some objects are whole sentences, there is no space for them on the map */
QString shorten(const QString &text) {
    constexpr int max_length = 40;
    if (text.size() <= max_length) return text;
    return text.left(max_length - 1).trimmed() + QChar(0x2026);
}

int get_number(struct item *item, enum attr_type type) {
    struct attr attr;
    item_attr_rewind(item);
    return item_attr_get(item, type, &attr) ? attr.u.num : 0;
}

/** Reads the coordinates of items into a buffer that grows as needed */
class CoordReader {
   public:
    std::span<struct coord> read(struct item *item, struct map_selection *selection) {
        const auto get = [&] {
            return item_coord_get_within_selection(
                item, m_coords.data(), item_is_point(*item) ? 1 : m_coords.size(), selection);
        };
        int count = get();
        while (count == static_cast<int>(m_coords.size())) {
            item_coord_rewind(item);
            m_coords.resize(m_coords.size() * 2);
            count = get();
        }
        return {m_coords.data(), static_cast<size_t>(std::max(count, 0))};
    }

   private:
    std::vector<struct coord> m_coords = std::vector<struct coord>(4096);
};

double ring_extent(const Ring &ring) {
    double x0 = ring[0][0], x1 = x0, y0 = ring[0][1], y1 = y0;
    for (const Position &p : ring) {
        x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]);
        y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
    }
    return std::max(x1 - x0, y1 - y0);
}

/** Cut off everything outside of the square from (0, 0) to (size, size), see Sutherland-Hodgman */
void clip_ring(Ring &ring, double size) {
    Ring result;
    for (int axis = 0; axis < 2; axis++) {
        for (int upper = 0; upper < 2; upper++) {
            const auto distance = [&](const Position &p) { return upper ? size - p[axis] : p[axis]; };
            if (std::ranges::all_of(ring, [&](const Position &p) { return distance(p) >= 0; })) continue;
            result.clear();
            for (size_t i = 0; i < ring.size(); i++) {
                const Position &p = ring[i], &q = ring[(i + 1) % ring.size()];
                const double dp = distance(p), dq = distance(q);
                if (dp >= 0) result.push_back(p);
                if ((dp >= 0) == (dq >= 0)) continue;
                const double t = dp / (dp - dq);
                Position cut{p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t};
                cut[axis] = upper ? size : 0;
                result.push_back(cut);
            }
            ring.swap(result);
        }
    }
}

QColor blend(const QColor &color, const QColor &background, int alpha) {
    if (alpha >= 255) return color;
    const float a = alpha / 255.0f;
    return QColor::fromRgbF(
        color.redF() * a + background.redF() * (1 - a), color.greenF() * a + background.greenF() * (1 - a),
        color.blueF() * a + background.blueF() * (1 - a));
}

MeshData to_mesh_data(const MeshBuffer &mesh) {
    MeshData ret;
    if (mesh.isEmpty()) return ret;
    ret.vertices = mesh.vertexData();
    ret.indices = mesh.indexData();
    const MeshBuffer::Vertex &first = mesh.vertices().front();
    ret.min = ret.max = {first.x, first.y, first.z};
    for (const MeshBuffer::Vertex &v : mesh.vertices()) {
        ret.min = {std::min(ret.min.x(), v.x), std::min(ret.min.y(), v.y), std::min(ret.min.z(), v.z)};
        ret.max = {std::max(ret.max.x(), v.x), std::max(ret.max.y(), v.y), std::max(ret.max.z(), v.z)};
    }
    return ret;
}

/** Builds the meshes and labels of a tile once the items are loaded */
class TileMesher {
   public:
    TileMesher(TileMeshData &tile, const std::atomic<bool> &canceled)
        : m_tile(tile),
          m_style(*tile.style),
          m_canceled(canceled),
          m_size(tile.key.size()),
          m_pixel(tile.key.resolution()),
          m_ground(m_size) {}

    void run(const ItemMap &items) {
        const int lod = m_tile.key.lod;
        m_ground.setPaint(m_style.background);
        m_ground.addRectangle(0, 0, m_size, m_size);
        for (const MapStyle::Group &group : m_style.groups) {
            if (lod < group.orderMin || lod > group.orderMax) continue;
            for (const MapStyle::Element &element : group.elements) {
                for (item_type type : group.types) {
                    const auto it = items.find(type);
                    if (it == items.end()) continue;
                    /* the CPU renderer draws the last one first, too */
                    for (const BuildItem &item : std::views::reverse(it->second)) {
                        if (m_canceled) return;
                        addElement(type, item, element);
                    }
                }
            }
        }
        if (lod >= TileBuilder::min_building_lod) addBuildings(items);
        m_tile.ground = to_mesh_data(m_ground);
        m_tile.buildings = to_mesh_data(m_buildings);
        addLabels();
    }

   private:
    TileMeshData &m_tile;
    const MapStyle &m_style;
    const std::atomic<bool> &m_canceled;
    const double m_size;
    const double m_pixel; /**< Size of a pixel at the scale the tile is made for */
    MeshBuffer m_ground;
    MeshBuffer m_buildings;

    std::unordered_map<const BuildItem *, TileLabel> m_point_labels;
    struct LineLabel {
        TileLabel label;
        double length = 0;
    };
    std::map<QString, LineLabel> m_line_labels;

    struct Triangles {
        Ring points;
        std::vector<uint32_t> indices;
    };
    /** Polygons may be drawn more than once, by different elements */
    std::unordered_map<const BuildItem *, Triangles> m_triangles;

    void addElement(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (element.oneway && (!(item.flags & AF_ONEWAY) || (item.flags & AF_ROUNDABOUT))) return;

        const bool is_text = element.type == LayoutElementText;
        const int alpha = (item.flags & AF_UNDERGROUND) && !is_text ? m_style.undergroundAlpha : element.color.alpha();
        const QColor color = blend(element.color, m_style.background, alpha);
        switch (element.type) {
            case LayoutElementPolygon:
                if (type >= type_area) addPolygon(item, color);
                break;
            case LayoutElementPolyline:
                if (type >= type_line) addLine(type, item.points, element, color);
                break;
            case LayoutElementArrows:
                if (type >= type_line) addArrows(item.points, element, color);
                break;
            case LayoutElementText:
                if (type >= type_line && !item.label.isEmpty()) addLineLabel(type, item, element);
                [[fallthrough]];
            case LayoutElementCircle:
            case LayoutElementIcon:
                if (type < type_line) addPointLabel(type, item, element);
                break;
            default:
                break;
        }
    }

    const Triangles &triangulate(const BuildItem &item) {
        const auto [it, inserted] = m_triangles.try_emplace(&item);
        Triangles &ret = it->second;
        if (!inserted) return ret;

        std::vector<Ring> rings;
        const auto add = [&](Ring ring) {
            /* there can be ten thousands of buildings that are too small to be seen */
            if (ring.size() < 3 || ring_extent(ring) < m_pixel) return false;
            clip_ring(ring, m_size);
            if (ring.size() < 3) return false;
            rings.push_back(std::move(ring));
            return true;
        };
        if (!add(item.points)) return ret;
        for (const Ring &hole : item.holes) add(hole);
        ret.indices = mapbox::earcut<uint32_t>(rings);
        for (const Ring &ring : rings) ret.points.insert(ret.points.end(), ring.begin(), ring.end());
        return ret;
    }

    void addPolygon(const BuildItem &item, const QColor &color) {
        const Triangles &triangles = triangulate(item);
        if (triangles.indices.empty()) return;
        m_ground.setPaint(color);
        m_ground.addTriangles(triangles.points, triangles.indices);
    }

    void addLine(item_type type, const Ring &points, const MapStyle::Element &element, const QColor &color) {
        /* the outline of an area that is only a few pixels big would hide it */
        if (type >= type_area && ring_extent(points) < 4 * m_pixel) return;
        if (ring_extent(points) < std::max(1.0f, element.width / 2) * m_pixel) return;
        RibbonBuilder::Pen pen;
        pen.width = std::max(element.width, 1.0f) * m_pixel;
        const bool dashed = element.dash > 0;
        if (dashed) {
            pen.patternLength = (element.dash + element.gap) * m_pixel;
            pen.patternOffset = element.dashOffset * m_pixel;
        }
        else if (element.width >= 3)
            pen.roundSegments = std::clamp(static_cast<int>(element.width / 4) + 2, 3, 12);
        m_ground.setPaint(color, dashed ? element.dash / (element.dash + element.gap) : MeshBuffer::solid);
        RibbonBuilder(m_ground, pen).addLine(points, m_pixel);
    }

    void addArrows(const Ring &points, const MapStyle::Element &element, const QColor &color) {
        const double size = std::clamp(element.width * 0.3, 2.5, 8.0) * m_pixel;
        m_ground.setPaint(blend(color, Qt::white, 160));
        for (size_t i = 0; i + 1 < points.size(); i++) {
            const auto &[x, y] = points[i];
            const double dx = points[i + 1][0] - x, dy = points[i + 1][1] - y;
            const double length = std::hypot(dx, dy);
            if (length < size * 6) continue;
            const int count = std::max(1, static_cast<int>(length / (120 * m_pixel)));
            const double ux = dx / length * size, uy = dy / length * size;
            for (int j = 0; j < count; j++) {
                const double t = (j + 0.5) / count;
                const double cx = x + dx * t, cy = y + dy * t;
                m_ground.addTriangle(
                    {cx + ux, cy + uy}, {cx - ux - uy * 0.7, cy - uy + ux * 0.7},
                    {cx - ux + uy * 0.7, cy - uy - ux * 0.7});
            }
        }
    }

    bool isInside(const Position &p) const { return p[0] >= 0 && p[0] < m_size && p[1] >= 0 && p[1] < m_size; }

    QPointF toMercator(const Position &p) const { return m_tile.key.origin() + QPointF(p[0], p[1]); }

    static int priority(item_type type, int text_size) {
        const int size = 100 - std::min(text_size, 99);
        if (type >= type_town_label && type < type_district_label) return size;
        if (type >= type_district_label && type <= type_district_label_1e7) return 100 + size;
        if (type == type_house_number) return 900 + size;
        return 600 + size;
    }

    void addPointLabel(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (!isInside(item.points.front())) return;
        TileLabel &label = m_point_labels[&item];
        label.coordinate = toMercator(item.points.front());
        label.poi = type < type_line && !(type >= type_town_label && type <= type_district_label_1e7) &&
                    type != type_house_number;
        if (element.type == LayoutElementIcon) {
            QString icon = element.icon.isEmpty() ? QString("%s") : element.icon;
            label.icon = MapStyle::iconFile(icon.replace("%s", item.icon));
            label.iconSize = element.iconSize;
        }
        else {
            if (element.radius > 0) label.radius = element.radius;
            label.color = element.color;
            label.halo = element.halo;
            if (element.textSize && !item.label.isEmpty()) {
                label.text = item.label;
                label.textSize = element.textSize;
            }
        }
        label.priority = priority(type, label.textSize);
    }

    /** The part of a segment that is in the tile, as a range from 0 to 1. It is empty if the segment is outside. */
    std::pair<double, double> insideRange(const Position &p, const Position &q) const {
        const double size = m_tile.key.size();
        double from = 0, to = 1;
        for (int axis = 0; axis < 2; axis++) {
            const double delta = q[axis] - p[axis];
            if (delta == 0) {
                if (p[axis] < 0 || p[axis] >= size) return {0, 0};
                continue;
            }
            const double a = -p[axis] / delta, b = (size - p[axis]) / delta;
            from = std::max(from, std::min(a, b));
            to = std::min(to, std::max(a, b));
        }
        return from < to ? std::pair(from, to) : std::pair(0.0, 0.0);
    }

    /** Streets consist of many items, only the longest one in the tile gets a label */
    void addLineLabel(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (element.textSize <= 0) return;
        const auto visible = [&](size_t i) {
            const Position &p = item.points[i], &q = item.points[i + 1];
            const auto [from, to] = insideRange(p, q);
            return std::hypot(q[0] - p[0], q[1] - p[1]) * (to - from);
        };
        double length = 0;
        for (size_t i = 0; i + 1 < item.points.size(); i++) length += visible(i);
        if (length < std::min<double>(item.label.size() * element.textSize * 0.3, 60) * m_pixel) return;
        LineLabel &best = m_line_labels[item.label];
        if (length <= best.length) return;

        /* the middle of what can be seen */
        double left = length / 2;
        size_t i = 0;
        while (i + 2 < item.points.size() && left > visible(i)) left -= visible(i++);
        const Position &p = item.points[i], &q = item.points[i + 1];
        const auto [from, to] = insideRange(p, q);
        const double t = from + (to - from) * std::clamp(left / std::max(visible(i), 1e-9), 0.0, 1.0);
        best.length = length;
        best.label = {
            .coordinate = toMercator({p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t}),
            .text = item.label,
            .textSize = element.textSize,
            .color = element.color,
            .halo = element.halo,
            .priority = type >= type_area ? 500 : 300 - static_cast<int>(std::min(length / m_pixel, 99.0)),
            .line = true,
        };
    }

    void addLabels() {
        for (auto &[item, label] : m_point_labels) {
            if (!label.text.isEmpty() || !label.icon.isEmpty() || label.radius) m_tile.labels.push_back(label);
        }
        for (auto &[text, line] : m_line_labels) m_tile.labels.push_back(line.label);
        std::ranges::sort(m_tile.labels, {}, [](const TileLabel &label) {
            return std::make_tuple(label.priority, label.text, label.coordinate.x(), label.coordinate.y());
        });
    }

    void addBuildings(const ItemMap &items) {
        const auto it = items.find(type_poly_building);
        if (it == items.end()) return;

        const double scale = mercator_scale(m_tile.key.center().y());
        const QColor base = m_style.isDark() ? QColor(0x4a, 0x50, 0x5c) : QColor(0xe8, 0xe6, 0xe1);
        for (const BuildItem &item : it->second) {
            if (m_canceled) return;
            /* every building belongs to a single tile, so that it doesn't have to be cut */
            if (item.points.size() < 3 || !isInside(item.points.front())) continue;
            if (ring_extent(item.points) < 3 * m_pixel) continue;

            const float height = (item.height > 0 ? item.height : default_building_height) * scale;
            std::vector<Ring> rings{item.points};
            for (const Ring &hole : item.holes) {
                if (hole.size() >= 3) rings.push_back(hole);
            }
            const std::vector<uint32_t> indices = mapbox::earcut<uint32_t>(rings);
            if (indices.empty()) continue;

            Ring points;
            for (const Ring &ring : rings) points.insert(points.end(), ring.begin(), ring.end());
            m_buildings.setPaint(base);
            for (uint32_t index : indices)
                m_buildings.addVertex(QVector3D(points[index][0], height, -points[index][1]));

            for (const Ring &ring : rings) {
                for (size_t i = 0; i < ring.size(); i++) addWall(ring[i], ring[(i + 1) % ring.size()], height, base);
            }
        }
    }

    void addWall(const Position &p, const Position &q, float height, const QColor &color) {
        const double dx = q[0] - p[0], dy = q[1] - p[1];
        const double length = std::hypot(dx, dy);
        if (length <= 0) return;
        /* light from the north west, the same for both sides of a wall because rings can have any orientation */
        const double light = std::abs(dx * 0.5 + dy * 0.87) / length;
        m_buildings.setPaint(QColor::fromRgbF(
            color.redF() * (0.72 + 0.18 * light), color.greenF() * (0.72 + 0.18 * light),
            color.blueF() * (0.74 + 0.18 * light)));
        const QVector3D a(p[0], 0, -p[1]), b(q[0], 0, -q[1]), up(0, height, 0);
        for (const QVector3D &v : {a, b, b + up, a, b + up, a + up}) m_buildings.addVertex(v);
    }
};

}  // namespace

std::vector<struct map *> TileBuilder::staticMaps(struct mapset *mapset) {
    std::vector<struct map *> ret;
    if (!mapset) return ret;
    struct mapset_handle *handle = mapset_open(mapset);
    while (struct map *map = mapset_next(handle, 1)) {
        struct attr type;
        if (map_get_attr(map, attr_type, &type, nullptr) &&
            (!strcmp(type.u.str, "binfile") || !strcmp(type.u.str, "textfile")))
            ret.push_back(map);
    }
    mapset_close(handle);
    return ret;
}

std::unique_ptr<TileMeshData> TileBuilder::build(
    const TileKey &key, std::shared_ptr<const MapStyle> style, const std::atomic<bool> &canceled) const {
    auto tile = std::make_unique<TileMeshData>();
    tile->key = key;
    tile->style = style;

    const std::unordered_set<int> types = style->visibleTypes(key.lod);
    const QPointF origin = key.origin();
    /* lines can reach into the tile although they are outside */
    const int margin = std::ceil((style->maxWidth(key.lod) / 2 + 1) * key.resolution());

    struct coord_rect bounds;
    bounds.lu = {static_cast<int>(origin.x()) - margin, static_cast<int>(origin.y() + key.size()) + margin};
    bounds.rl = {static_cast<int>(origin.x() + key.size()) + margin, static_cast<int>(origin.y()) - margin};

    ItemMap items;
    CoordReader reader;
    for (struct map *map : m_maps) {
        const enum projection projection = map_projection(map);
        struct map_selection selection{};
        selection.u.c_rect = bounds;
        selection.order = key.lod;
        selection.range = item_range_all;
        if (projection != projection_mg) {
            transform_from_to(&bounds.lu, projection_mg, &selection.u.c_rect.lu, projection);
            transform_from_to(&bounds.rl, projection_mg, &selection.u.c_rect.rl, projection);
        }
        const auto to_local = [&](struct coord c) {
            if (projection != projection_mg) transform_from_to(&c, projection, &c, projection_mg);
            return Position{c.x - origin.x(), c.y - origin.y()};
        };

        const std::unique_ptr<struct map_rect, MapRectDeleter> mr(map_rect_new(map, &selection));
        while (struct item *item = mr ? map_rect_get_item(mr.get()) : nullptr) {
            if (canceled) return nullptr;
            if (item == &busy_item || !types.contains(item->type)) continue;
            const std::span<struct coord> coords = reader.read(item, &selection);
            if (coords.empty()) continue;

            BuildItem &build_item = items[item->type].emplace_back();
            build_item.points.reserve(coords.size());
            for (const struct coord &c : coords) build_item.points.push_back(to_local(c));
            build_item.flags = get_number(item, attr_flags);
            build_item.label = shorten(get_text(item, attr_label));
            if (item_is_custom_poi(*item)) build_item.icon = get_text(item, attr_icon_src);
            if (item->type == type_poly_building) build_item.height = get_number(item, attr_height);
            if (item->type >= type_area) {
                struct attr attr;
                item_attr_rewind(item);
                while (item_attr_get(item, attr_poly_hole, &attr)) {
                    Ring &hole = build_item.holes.emplace_back();
                    for (int i = 0; i < attr.u.poly_hole->coord_count; i++)
                        hole.push_back(to_local(attr.u.poly_hole->coord[i]));
                }
            }
            tile->items++;
        }
    }

    TileMesher(*tile, canceled).run(items);
    if (canceled) return nullptr;
    return tile;
}
