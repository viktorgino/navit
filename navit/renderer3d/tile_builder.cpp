#include "tile_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <unordered_map>

#include "building_shape.h"
#include "map_camera.h"
#include "mesh_buffer.h"

/* not our code, so it is not held to our warnings */
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wzero-as-null-pointer-constant"
#endif
#include "third_party/earcut.hpp"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#include "core/attribute_type.h"
#include "core/logging.h"
#include "core/place_texts.h"
#include "core/route_signs.h"
#include "core/street_flags.h"
#include "coord.h"
#include "core/item_type.h"
#include "place_pins.h"
#include "projection.h"

namespace {

using Position = std::array<double, 2>; /**< Relative to the south west corner of the tile */
using Ring = std::vector<Position>;

/**
 * How often the triangulation may look at a point, for an area and for all areas of a tile. A damaged area with some
 * ten thousands of points could keep us busy for hours otherwise. This takes a few seconds at most. Real areas need
 * less than a million, and all of a tile in London 2.3 million.
 */
constexpr std::size_t max_area_steps = 20'000'000, max_tile_steps = 100'000'000;

struct BuildItem {
    bool is_below = false; /**< It belongs to a map that is drawn below the packages, see MapGround */
    int flags = 0;
    BuildingShape::Source building; /**< Its ground plan is only known here if the map has it in several parts */
    QString label;
    QString name;    /**< Of a point the whole #label, of a line what is written along it */
    QString numbers; /**< Of a road, see StreetLine */
    QString networks;
    QString icon;
    MapId map = MapId::None;
    Ring points;
    std::vector<Ring> holes;
    std::optional<std::vector<Ring>> border; /**< Where the border of an area is if this is only a part of it */

    /** What elements that are drawn along a line follow. There is no line where an area was cut. */
    std::span<const Ring> lines() const { return border ? std::span<const Ring>(*border) : std::span(&points, 1); }
};

using ItemMap = std::unordered_map<int, std::vector<BuildItem>>;

/** Descriptions of some objects are whole sentences, there is no space for them on the map */
QString shorten(const QString &text) {
    constexpr int max_length = 40;
    if (text.size() <= max_length) return text;
    return text.left(max_length - 1).trimmed() + QChar(0x2026);
}

double ring_extent(const Ring &ring) {
    double x0 = ring[0][0], x1 = x0, y0 = ring[0][1], y1 = y0;
    for (const Position &p : ring) {
        x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]);
        y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
    }
    return std::max(x1 - x0, y1 - y0);
}

/** The size of the area in a ring, in square units */
double ring_size(const Ring &ring) {
    double ret = 0;
    for (size_t i = 0; i < ring.size(); i++) {
        const Position &p = ring[i], &q = ring[(i + 1) % ring.size()];
        ret += p[0] * q[1] - q[0] * p[1];
    }
    return std::abs(ret) / 2;
}

/** Cut off everything of a line outside of the square from (0, 0) to (size, size). If it is on the border of two
 * squares, only the one that begins there has it. */
bool clip_line(Position &p, Position &q, double size) {
    for (int axis = 0; axis < 2; axis++) {
        if (std::max(p[axis], q[axis]) < 0 || std::min(p[axis], q[axis]) >= size) return false;
        const auto cut = [&, from = p, to = q](Position &end, double limit) {
            const double t = (limit - from[axis]) / (to[axis] - from[axis]);
            end = {from[0] + (to[0] - from[0]) * t, from[1] + (to[1] - from[1]) * t};
            end[axis] = limit;
        };
        for (Position *end : {&p, &q}) {
            if ((*end)[axis] < 0) cut(*end, 0);
            if ((*end)[axis] > size) cut(*end, size);
        }
    }
    return p != q;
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
          m_line_pixel(TileKey::resolution(tile.detail)),
          m_ground(m_size) {}

    void run(const ItemMap &items, const GroundPart &ground) {
        m_ground.setPaint(ground.has_gaps ? m_style.noMap : m_style.background);
        m_ground.addRectangle(0, 0, m_size, m_size);
        /* The sea of the other maps, and what is below it, comes before the packages. It would hide their land. */
        const std::size_t sea = ground.areas.empty() ? 0 : m_style.groupsUpToSea(m_tile.detail);
        const std::span<const MapStyle::Group> groups(m_style.groups);
        addGroups(items, groups.first(sea), [](const BuildItem &item) { return item.is_below; });
        addAreas(ground);
        addGroups(items, groups.first(sea), [](const BuildItem &item) { return !item.is_below; });
        addGroups(items, groups.subspan(sea), [](const BuildItem &) { return true; });
        if (m_canceled) return;
        if (m_tile.key.lod >= TileBuilder::min_building_lod) addBuildings(items);
        m_tile.ground = to_mesh_data(m_ground);
        m_tile.buildings = to_mesh_data(m_buildings);
        addLabels();
    }

   private:
    template <class Filter>
    void addGroups(const ItemMap &items, std::span<const MapStyle::Group> groups, Filter is_wanted) {
        const int item_detail = TileBuilder::itemDetail(m_tile.key, m_tile.detail);
        for (const MapStyle::Group &group : groups) {
            const bool draw = group.isVisible(m_tile.detail), label = group.isVisible(item_detail);
            if (!draw && !label) continue;
            for (const MapStyle::Element &element : group.elements) {
                /* what is on the ground has to be the same in all tiles, there are less labels far away */
                if (!(is_label(element) ? label : draw)) continue;
                for (item_type type : group.types) {
                    const auto it = items.find(type);
                    if (it == items.end()) continue;
                    /* the CPU renderer draws the last one first, too */
                    for (const BuildItem &item : std::views::reverse(it->second)) {
                        if (m_canceled) return;
                        if (is_wanted(item)) addElement(type, item, element);
                    }
                }
            }
        }
    }

    /** Fill the places that packages know with the colour of land */
    void addAreas(const GroundPart &ground) {
        const auto toTile = [&](const PointList &line) {
            const QPointF origin = m_tile.key.origin();
            Ring ret;
            ret.reserve(line.size());
            for (const Point2i &p : line) ret.push_back({p.x - origin.x(), p.y - origin.y()});
            /* what is outside is a lot more, most of the time */
            clip_ring(ret, m_size);
            return ret;
        };
        const auto fill = [&](const std::vector<Ring> &rings) {
            Ring points;
            for (const Ring &ring : rings) points.insert(points.end(), ring.begin(), ring.end());
            m_ground.addTriangles(points, cutIntoTriangles(rings));
        };
        m_ground.setPaint(m_style.background);
        for (const PointList &seam : ground.seams) {
            if (Ring ring = toTile(seam); ring.size() >= 3) fill({std::move(ring)});
        }
        for (const std::shared_ptr<const GroundPart::Rings> &area : ground.areas) {
            std::vector<Ring> rings;
            for (const PointList &line : *area) {
                Ring ring = toTile(line);
                if (ring.size() >= 3)
                    rings.push_back(std::move(ring));
                else if (rings.empty())
                    break;
            }
            if (!rings.empty()) fill(rings);
        }
    }

    TileMeshData &m_tile;
    const MapStyle &m_style;
    const std::atomic<bool> &m_canceled;
    const double m_size;
    const double m_pixel; /**< Size of a pixel at the scale the tile is made for */
    /** Size of a pixel at the order of the layout, which the widths of the layout are for. Lines are as wide in all
     * tiles, so that they don't change at the border. */
    const double m_line_pixel;
    MeshBuffer m_ground;
    MeshBuffer m_buildings;
    std::vector<QVector3D> m_corners; /**< Reused for all buildings */

    std::unordered_map<const BuildItem *, TileLabel> m_point_labels;
    struct LineLabel {
        TileLabel label;
        double length = 0;
    };
    std::map<QString, LineLabel> m_line_labels;
    std::vector<StreetLine> m_streets;

    struct Triangles {
        Ring points;
        std::vector<uint32_t> indices;
    };
    std::size_t m_steps = max_tile_steps; /**< What is left of them */
    /** Polygons may be drawn more than once, by different elements */
    std::unordered_map<const BuildItem *, Triangles> m_triangles;

    static bool is_label(const MapStyle::Element &element) {
        return element.type == LayoutElementType::Text || element.type == LayoutElementType::Circle ||
               element.type == LayoutElementType::Icon;
    }

    void addElement(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (element.oneway && (!(item.flags & AF_ONEWAY) || (item.flags & AF_ROUNDABOUT))) return;

        const bool is_text = element.type == LayoutElementType::Text;
        const int alpha = (item.flags & AF_UNDERGROUND) && !is_text ? m_style.undergroundAlpha : element.color.alpha();
        const QColor color = blend(element.color, m_style.background, alpha);
        switch (element.type) {
            case LayoutElementType::Polygon:
                if (type >= type_area) addPolygon(item, color);
                break;
            case LayoutElementType::Polyline:
                /* the outline of an area that is only a few pixels big would hide it */
                if (type < type_line || (type >= type_area && ring_extent(item.points) < 4 * m_pixel)) break;
                for (const Ring &line : item.lines()) addLine(line, element, color);
                break;
            case LayoutElementType::Arrows:
                if (type < type_line) break;
                for (const Ring &line : item.lines()) addArrows(line, element, color);
                break;
            case LayoutElementType::Text:
                if (type >= type_line && !item.label.isEmpty()) {
                    for (const Ring &line : item.lines()) addLineLabel(type, line, item.label, element);
                }
                if (type >= type_line && type < type_area) addStreet(type, item, element);
                [[fallthrough]];
            case LayoutElementType::Circle:
            case LayoutElementType::Icon:
                if (type < type_line) addPointLabel(type, item, element);
                break;
            default:
                break;
        }
    }

    /** @return Nothing if it would take too long */
    std::vector<uint32_t> cutIntoTriangles(const std::vector<Ring> &rings) {
        const std::size_t limit = std::min(max_area_steps, m_steps);
        std::size_t left = limit;
        std::vector<uint32_t> ret = mapbox::earcut<uint32_t>(rings, left);
        m_steps -= limit - left;
        if (!left) {
            static std::atomic<bool> reported = false;
            if (!reported.exchange(true)) qCWarning(lcGraphics, "An area of the map is too complex, it is not drawn");
        }
        return ret;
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
        ret.indices = cutIntoTriangles(rings);
        for (const Ring &ring : rings) ret.points.insert(ret.points.end(), ring.begin(), ring.end());
        return ret;
    }

    void addPolygon(const BuildItem &item, const QColor &color) {
        const Triangles &triangles = triangulate(item);
        if (triangles.indices.empty()) return;
        m_ground.setPaint(color);
        m_ground.addTriangles(triangles.points, triangles.indices);
    }

    void addLine(const Ring &points, const MapStyle::Element &element, const QColor &color) {
        RibbonBuilder::Pen pen;
        /* thin lines would flicker if they were thinner than a pixel far away */
        pen.width = std::max(element.width * m_line_pixel, m_pixel);
        /* too short to be seen, or hidden by the round ends of the lines that it connects */
        if (ring_extent(points) < std::max(m_pixel, pen.width / 2)) return;
        const bool dashed = element.dash > 0;
        if (dashed) {
            /* dashes that are smaller than a pixel would flicker, too */
            const double pattern_pixel = std::max(m_line_pixel, m_pixel);
            pen.patternLength = (element.dash + element.gap) * pattern_pixel;
            pen.patternOffset = element.dashOffset * pattern_pixel;
        }
        else if (const double pixels = pen.width / m_pixel; pixels >= 3)
            pen.roundSegments = std::clamp(static_cast<int>(pixels / 4) + 2, 3, 12);
        m_ground.setPaint(color, dashed ? element.dash / (element.dash + element.gap) : MeshBuffer::solid);
        RibbonBuilder(m_ground, pen).addLine(points, m_pixel);
    }

    void addArrows(const Ring &points, const MapStyle::Element &element, const QColor &color) {
        const double size = std::clamp(element.width * 0.3, 2.5, 8.0) * m_line_pixel;
        if (size < m_pixel) return; /* can't be seen */
        m_ground.setPaint(blend(color, Qt::white, 160));
        for (size_t i = 0; i + 1 < points.size(); i++) {
            const auto &[x, y] = points[i];
            const double dx = points[i + 1][0] - x, dy = points[i + 1][1] - y;
            const double length = std::hypot(dx, dy);
            if (length < size * 6) continue;
            const int count = std::max(1, static_cast<int>(length / (120 * m_line_pixel)));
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

    /** Places with a name come before the ones without, and important kinds before the others. What was there first
     * can't change that: the pins without a name often appear at a lower zoom level than the names. */
    static int priority(item_type type, PlaceRank rank, int text_size, bool has_name) {
        const int size = 100 - std::min(text_size, 99);
        constexpr int step = 150;
        static_assert(step > 100 + TileLabel::shown_bonus); /* whatever the size is */
        if (type >= type_town_label && type < type_district_label) return size;
        if (type >= type_district_label && type <= type_district_label_1e7) return 100 + size;
        if (type == type_house_number) return 600 + 6 * step + size;
        return 600 + size + step * (static_cast<int>(rank) + (has_name ? 0 : 3));
    }

    /** Layouts often have the same text size for towns of 100 000 and of 900 000 people */
    static int size_class(item_type type) {
        if (type >= type_town_label && type <= type_town_label_1e7) return type - type_town_label;
        if (type >= type_district_label && type <= type_district_label_1e7) return type - type_district_label;
        return 0;
    }

    void addPointLabel(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (!isInside(item.points.front())) return;
        TileLabel &label = m_point_labels[&item];
        label.coordinate = toMercator(item.points.front());
        /* a symbol without a name has to say what it is: nobody wants to go to a bollard or a tree */
        label.poi = type < type_line && !ItemType(type).isTown() && type != type_house_number &&
                    (!item.name.isEmpty() || !tag_of_type(type).isEmpty());
        const PlaceRank rank = PlaceIcons::instance().rank(type);
        if (label.poi) {
            label.type = type;
            label.rank = rank;
            label.name = item.name;
            label.map = item.map;
            label.customIcon = item.icon;
        }
        if (element.type == LayoutElementType::Icon) {
            if (element.icon.isEmpty() && !ItemType(type).isCustomPoi()) {
                /* a kind of place without a picture only has its name */
                const auto pin = m_style.pins.find(type);
                if (pin == m_style.pins.end()) return;
                label.icon = pin->second.url;
                label.iconSize = PlacePin::size(element.iconSize, pin->second.is_small);
            }
            else {
                QString icon = element.icon.isEmpty() ? QString("%s") : element.icon;
                label.icon = MapStyle::iconFile(icon.replace("%s", item.icon));
                label.iconSize = element.iconSize;
            }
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
        label.priority = priority(type, rank, label.textSize, !item.name.isEmpty());
        label.size_class = size_class(type);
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
    void addLineLabel(item_type type, const Ring &points, const QString &text, const MapStyle::Element &element) {
        if (element.textSize <= 0) return;
        const auto visible = [&](size_t i) {
            const Position &p = points[i], &q = points[i + 1];
            const auto [from, to] = insideRange(p, q);
            return std::hypot(q[0] - p[0], q[1] - p[1]) * (to - from);
        };
        double length = 0;
        for (size_t i = 0; i + 1 < points.size(); i++) length += visible(i);
        if (length < std::min<double>(text.size() * element.textSize * 0.3, 60) * m_pixel) return;
        LineLabel &best = m_line_labels[text];
        if (length <= best.length) return;

        /* the middle of what can be seen */
        double left = length / 2;
        size_t i = 0;
        while (i + 2 < points.size() && left > visible(i)) left -= visible(i++);
        const Position &p = points[i], &q = points[i + 1];
        const auto [from, to] = insideRange(p, q);
        const double t = from + (to - from) * std::clamp(left / std::max(visible(i), 1e-9), 0.0, 1.0);
        best.length = length;
        best.label = {
            .coordinate = toMercator({p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t}),
            .text = text,
            .textSize = element.textSize,
            .color = element.color,
            .halo = element.halo,
            .priority = type >= type_area ? 500 : 300 - static_cast<int>(std::min(length / m_pixel, 99.0)),
            .line = true,
            .along = type < type_area,
        };
    }

    /** Remember a line for the names and numbers that follow it */
    void addStreet(item_type type, const BuildItem &item, const MapStyle::Element &element) {
        if (element.textSize <= 0) return;
        const RoadClass road = road_class(type);
        const bool has_number = !item.numbers.isEmpty() && road != RoadClass::Unknown;
        if (item.name.isEmpty() && !has_number) return;
        const QRectF area(QPointF(0, 0), QSizeF(m_size, m_size));
        LinePoints points;
        points.reserve(item.points.size());
        for (const Position &p : item.points) points.emplace_back(p[0], p[1]);
        for (LinePoints &part : cut_line(points, area)) {
            StreetLine street{
                .road = road,
                /* the smallest texts of the layouts can't be read while driving */
                .textSize = std::max(element.textSize, 11),
                .color = element.color,
                .halo = element.halo,
                .points = std::move(part)};
            if (has_number) {
                StreetLine numbers = street;
                numbers.numbers = item.numbers;
                numbers.networks = item.networks;
                numbers.priority = numberPriority(road);
                m_streets.push_back(std::move(numbers));
            }
            if (item.name.isEmpty()) continue;
            street.name = item.name;
            street.priority = namePriority(type, road);
            m_streets.push_back(std::move(street));
        }
    }

    /* Both are between the names of towns and the ones of other places, see priority() */
    static int numberPriority(RoadClass road) {
        return road == RoadClass::Other ? 285 : 200 + 5 * static_cast<int>(road);
    }
    static int namePriority(item_type type, RoadClass road) {
        switch (type) {
            case type_street_3_city:
            case type_street_3_land:
                return 260;
            case type_street_2_city:
            case type_street_2_land:
                return 280;
            default:
                break;
        }
        if (road == RoadClass::Unknown) return 340; /* rivers, railways, footways */
        return road == RoadClass::Other ? 310 : 240;
    }

    void addStreets() {
        const QPointF origin = m_tile.key.origin();
        for (StreetLine &street : join_streets(std::move(m_streets), m_pixel)) {
            street.points = smooth_line(street.points, m_pixel);
            for (QPointF &point : street.points) point += origin;
            m_tile.streets.push_back(std::move(street));
        }
    }

    void addLabels() {
        for (auto &[item, label] : m_point_labels) {
            if (!label.text.isEmpty() || !label.icon.isEmpty() || label.radius) m_tile.labels.push_back(label);
        }
        for (auto &[text, line] : m_line_labels) m_tile.labels.push_back(line.label);
        addStreets();
        std::ranges::sort(m_tile.labels, {}, [](const TileLabel &label) {
            return std::make_tuple(
                label.priority, -label.size_class, label.text, label.coordinate.x(), label.coordinate.y());
        });
    }

    void addBuildings(const ItemMap &items) {
        const auto it = items.find(type_poly_building);
        if (it == items.end()) return;

        const double scale = mercator_scale(m_tile.key.center().y());
        for (const BuildItem &item : it->second) {
            if (m_canceled) return;
            if (item.points.size() < 3 || ring_extent(item.points) < 3 * m_pixel) continue;
            /* Each tile has its part, like of the ground. A tile can be smaller than a building, and the ones out of
             * view aren't there. */
            const Triangles &plan = triangulate(item);
            if (plan.indices.empty()) continue;

            BuildingShape::Source source = item.building;
            if (!item.border) source.ground = ring_size(item.points) / (scale * scale);
            const BuildingShape shape = BuildingShape::from(source);
            const float bottom = shape.bottom * scale, top = shape.top * scale;
            m_buildings.setShade(MeshBuffer::roof);
            addPlate(plan, top);
            addWalls(item.points, bottom, top);
            for (const Ring &hole : item.holes) {
                if (hole.size() >= 3 && ring_extent(hole) >= m_pixel) addWalls(hole, bottom, top);
            }
            /* the camera can be lower than a bridge between two houses */
            if (bottom > 0) {
                m_buildings.setShade(MeshBuffer::wall(0));
                addPlate(plan, bottom);
            }
        }
    }

    /** Add the roof or the floor of a building */
    void addPlate(const Triangles &plan, float height) {
        m_corners.clear();
        for (const Position &p : plan.points) m_corners.emplace_back(p[0], height, -p[1]);
        m_buildings.addTriangles(m_corners, plan.indices);
    }

    void addWalls(const Ring &ring, float bottom, float top) {
        for (size_t i = 0; i < ring.size(); i++) addWall(ring[i], ring[(i + 1) % ring.size()], bottom, top);
    }

    void addWall(Position p, Position q, float bottom, float top) {
        const double dx = q[0] - p[0], dy = q[1] - p[1];
        const double length = std::hypot(dx, dy);
        if (length <= 0 || !clip_line(p, q, m_size)) return;
        /* light from the north west, the same for both sides of a wall because rings can have any orientation */
        const double light = std::abs(dx * 0.5 + dy * 0.87) / length;
        m_buildings.setShade(MeshBuffer::wall(static_cast<float>(light)));
        const QVector3D corners[] = {
            QVector3D(p[0], bottom, -p[1]), QVector3D(q[0], bottom, -q[1]), QVector3D(q[0], top, -q[1]),
            QVector3D(p[0], top, -p[1])};
        static constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        m_buildings.addTriangles(corners, indices);
    }
};

/** A road can have a name and numbers, its label is only one of them */
void readNames(MapItem &item, BuildItem &build_item) {
    if (build_item.label.isEmpty()) return;
    if (road_class(item.type()) != RoadClass::Unknown) {
        build_item.numbers = item.text(attr_street_name_systematic);
        if (!build_item.numbers.isEmpty()) build_item.networks = item.text(attr_street_network);
        build_item.name = item.text(attr_street_name);
    }
    /* a ramp only has the number of the road that it leads to */
    if (build_item.name.isEmpty() && build_item.numbers.isEmpty() &&
        build_item.label != item.text(attr_street_name_systematic))
        build_item.name = build_item.label;
    build_item.name = shorten(build_item.name);
}

}  // namespace

std::unique_ptr<TileMeshData> TileBuilder::build(
    const TileKey &key, std::shared_ptr<const MapStyle> style, const std::atomic<bool> &canceled, int detail) const {
    auto tile = std::make_unique<TileMeshData>();
    tile->key = key;
    tile->style = style;
    tile->detail = std::min(detail < 0 ? key.lod : detail, TileKey::max_lod);
    const int item_detail = itemDetail(key, tile->detail);

    const std::unordered_set<int> types = style->visibleTypes(item_detail);
    const QPointF origin = key.origin();
    /* lines can reach into the tile although they are outside */
    const double max_width =
        std::max(style->maxWidth(tile->detail) * TileKey::resolution(tile->detail), key.resolution());
    const int margin = std::ceil(max_width / 2 + key.resolution());

    const CoordRect area{
        .left = static_cast<int>(origin.x()) - margin,
        .bottom = static_cast<int>(origin.y()) - margin,
        .right = static_cast<int>(origin.x() + key.size()) + margin,
        .top = static_cast<int>(origin.y() + key.size()) + margin,
    };
    const auto to_local = [&](std::span<const Point2i> coords) {
        Ring ret;
        ret.reserve(coords.size());
        for (const Point2i &c : coords) ret.push_back({c.x - origin.x(), c.y - origin.y()});
        return ret;
    };

    GroundPart ground;
    ItemMap items;
    const auto read = [&] {
        ground = m_ground.at(area, item_detail, key.resolution());
        items.clear();
        tile->items = 0;
        MapCursor cursor(m_maps, {.area = area, .order = item_detail, .merge_sea = true, .ground = &ground}, &canceled);
        while (MapItem *item = cursor.next()) {
            const ItemType type = item->type();
            if (!types.contains(type)) continue;
            const std::span<const Point2i> coords = item->coordsInArea();
            if (coords.empty()) continue;

            BuildItem &build_item = items[type].emplace_back();
            build_item.is_below = ground.isBelow(item->ref().map);
            build_item.points = to_local(coords);
            build_item.flags = item->number(attr_flags).value_or(0);
            build_item.label = item->label();
            build_item.map = item->ref().map;
            if (type.isPoint()) build_item.name = build_item.label;
            if (!type.isPoint() && !type.isArea()) readNames(*item, build_item);
            build_item.label = shorten(build_item.label);
            if (type.isCustomPoi()) build_item.icon = item->text(attr_icon_src);
            if (type == type_poly_building) {
                build_item.building = {
                    .height = item->number(attr_height),
                    .min_height = item->number(attr_min_height),
                    .kind = item->text(attr_building)};
                if (const std::optional<int> size = item->number(attr_ground_size))
                    build_item.building.ground = *size / std::pow(mercator_scale(key.center().y()), 2);
            }
            for (const PointList &hole : item->holes()) build_item.holes.push_back(to_local(hole));
            if (const std::optional<CutBorder> border = item->cutBorder()) {
                build_item.border.emplace();
                for (const PointList &line : border->outline) build_item.border->push_back(to_local(line));
            }
            tile->items++;
        }
    };
    do read();
    while (!canceled && m_ground.isOutdated(ground)); /* a tile was damaged, another map may have this place */
    if (canceled) return nullptr;

    TileMesher(*tile, canceled).run(items, ground);
    if (canceled) return nullptr;
    return tile;
}
