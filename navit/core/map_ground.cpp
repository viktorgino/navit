#include "core/map_ground.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "core/region_package.h"

namespace {

/** Two outlines that are at most so far away from each other have the same border between them. In meters: they are
 * simplified, for the package of Wales by up to 33 m. */
constexpr double max_gap = 110;
/** How far a seam goes over the border on both sides, in meters. Two of them close a gap. */
constexpr double seam_width = 60;
/** The lines of an area are straight in degrees. On the map they are bent, a longer one is divided. */
constexpr double max_step = 0.2;
/** A bit less than the end of the map in the projection */
constexpr double max_latitude = 85;

long long cross(Point2i a, Point2i b, Point2i p) {
    return (static_cast<long long>(b.x) - a.x) * (static_cast<long long>(p.y) - a.y) -
           (static_cast<long long>(b.y) - a.y) * (static_cast<long long>(p.x) - a.x);
}

/** The part of a line that is in a rectangle, from 0 to 1 */
std::optional<std::pair<double, double>> part_inside(Point2i a, Point2i b, const CoordRect &area) {
    double from = 0, to = 1;
    for (const auto &[start, end, low, high] :
         {std::array{a.x, b.x, area.left, area.right}, {a.y, b.y, area.bottom, area.top}}) {
        const double length = static_cast<double>(end) - start;
        if (length == 0) {
            if (start < low || start > high) return std::nullopt;
            continue;
        }
        const double t0 = (static_cast<double>(low) - start) / length,
                     t1 = (static_cast<double>(high) - start) / length;
        from = std::max(from, std::min(t0, t1));
        to = std::min(to, std::max(t0, t1));
    }
    return from <= to ? std::make_optional(std::pair(from, to)) : std::nullopt;
}

CoordRect enlarged(const CoordRect &area, double distance) {
    constexpr double limit = 1 << 30;
    const auto add = [=](double value, double distance) {
        return static_cast<int>(std::clamp(value + distance, -limit, limit));
    };
    return {add(area.left, -distance), add(area.bottom, -distance), add(area.right, distance), add(area.top, distance)};
}

double units_per_meter(int y) { return mercator_scale(y); }

}  // namespace

/** @brief One part of the area of a package on the map, with an index of its lines */
class PackageOutline {
   public:
    explicit PackageOutline(const RegionPackage::Polygon &polygon) {
        auto rings = std::make_shared<GroundPart::Rings>();
        for (const std::vector<GeoCoord> &line : polygon) rings->push_back(toMap(line));
        std::erase_if(*rings, [](const PointList &ring) { return ring.size() < 4; });
        m_rings = std::move(rings);
        if (isEmpty()) return;
        m_bounds = CoordRect::at(m_rings->front().front());
        std::size_t count = 0;
        for (const PointList &ring : *m_rings) {
            for (const Point2i &p : ring) m_bounds.extend(p);
            count += ring.size() - 1;
        }
        m_rows.resize(std::clamp<std::size_t>(count / 4, 1, 1024));
        for (const PointList &ring : *m_rings) {
            for (std::size_t i = 1; i < ring.size(); i++) {
                const Line line{ring[i - 1], ring[i]};
                const auto [low, high] = std::minmax(line.a.y, line.b.y);
                for (std::size_t row = rowAt(low); row <= rowAt(high); row++) m_rows[row].push_back(line);
            }
        }
    }

    bool isEmpty() const { return m_rings->empty() || m_rings->front().size() < 4; }
    const CoordRect &bounds() const { return m_bounds; }
    const std::shared_ptr<const GroundPart::Rings> &rings() const { return m_rings; }

    struct Line {
        Point2i a, b;
    };

    /** Call a function with each line of the border that may be in an area. Some come more than once.
     * @param function Returns whether to stop
     * @return Whether it was stopped */
    template <class Function>
    bool anyLine(const CoordRect &area, Function function) const {
        if (!m_bounds.intersects(area)) return false;
        for (std::size_t row = rowAt(area.bottom); row <= rowAt(area.top); row++) {
            for (const Line &line : m_rows[row]) {
                if (function(line, row)) return true;
            }
        }
        return false;
    }

    bool contains(Point2i p) const {
        if (!m_bounds.contains(p)) return false;
        bool ret = false;
        for (const Line &line : m_rows[rowAt(p.y)]) {
            if ((line.a.y > p.y) == (line.b.y > p.y)) continue;
            /* whether the line is to the right of the point */
            if ((cross(line.a, line.b, p) > 0) == (line.b.y > line.a.y)) ret = !ret;
        }
        return ret;
    }

    /** Whether a whole rectangle is in the area, so that no border is in it */
    bool contains(const CoordRect &area) const {
        if (area.left < m_bounds.left || area.right > m_bounds.right || area.bottom < m_bounds.bottom ||
            area.top > m_bounds.top)
            return false;
        return contains(Point2i{area.left, area.bottom}) && !hasBorder(area);
    }

    bool hasBorder(const CoordRect &area) const {
        return anyLine(
            area, [&](const Line &line, std::size_t) { return part_inside(line.a, line.b, area).has_value(); });
    }

    /** Whether a large part of a square is in the area */
    bool hasMuchOf(const CoordRect &square) const {
        const auto at = [](int from, int to, int part) { return from + (to / 4 - from / 4) * part; };
        for (const int x : {1, 2, 3}) {
            for (const int y : {1, 2, 3}) {
                if (!contains(Point2i{at(square.left, square.right, x), at(square.bottom, square.top, y)}))
                    return false;
            }
        }
        return true;
    }

    /** Whether a point is in the area, or at most so far away from it */
    bool isAt(Point2i p, double distance) const {
        const auto is_near = [&](const Line &line, std::size_t) {
            const double x = static_cast<double>(line.b.x) - line.a.x, y = static_cast<double>(line.b.y) - line.a.y,
                         px = static_cast<double>(p.x) - line.a.x, py = static_cast<double>(p.y) - line.a.y;
            const double length = x * x + y * y;
            const double t = length > 0 ? std::clamp((px * x + py * y) / length, 0., 1.) : 0;
            return std::hypot(px - t * x, py - t * y) <= distance;
        };
        return contains(p) || anyLine(enlarged(CoordRect::at(p), distance), is_near);
    }

    std::size_t rowAt(int y) const {
        const double part = (static_cast<double>(y) - m_bounds.bottom) / (static_cast<double>(m_bounds.height()) + 1);
        const double row = part * static_cast<double>(m_rows.size());
        return static_cast<std::size_t>(std::clamp(row, 0., static_cast<double>(m_rows.size() - 1)));
    }

   private:
    std::shared_ptr<const GroundPart::Rings> m_rings;
    CoordRect m_bounds;
    std::vector<std::vector<Line>> m_rows; /**< The lines by their latitude, so that only a few have to be looked at */

    static PointList toMap(const std::vector<GeoCoord> &line) {
        PointList ret;
        const auto add = [&](GeoCoord geo) {
            geo.lat = std::clamp(geo.lat, -max_latitude, max_latitude);
            const std::optional<Point2i> p = from_geo(projection_mg, geo);
            if (p && (ret.empty() || ret.back() != *p)) ret.push_back(*p);
        };
        for (std::size_t i = 0; i < line.size(); i++) {
            if (i > 0) {
                const GeoCoord &a = line[i - 1], &b = line[i];
                const int count = static_cast<int>(std::ceil(std::abs(b.lat - a.lat) / max_step));
                for (int j = 1; j < count; j++) {
                    const double t = static_cast<double>(j) / count;
                    add({.lat = a.lat + (b.lat - a.lat) * t, .lng = a.lng + (b.lng - a.lng) * t});
                }
            }
            add(line[i]);
        }
        if (!ret.empty() && ret.front() != ret.back()) ret.push_back(ret.front());
        return ret;
    }
};

PackageOutlines outlines_of(const RegionPackage &package) {
    PackageOutlines ret;
    for (const RegionPackage::Polygon &polygon : package.area) {
        auto outline = std::make_shared<const PackageOutline>(polygon);
        if (!outline->isEmpty()) ret.push_back(std::move(outline));
    }
    return ret;
}

bool GroundPart::isBelow(MapId map) const { return m_below && std::ranges::count(*m_below, map) > 0; }

bool GroundPart::isHidden(MapId map, const CoordRect &bounds) const {
    if (m_outlines.empty() || !isBelow(map)) return false;
    return std::ranges::any_of(m_outlines, [&](const auto &outline) { return outline->contains(bounds); });
}

bool GroundPart::hasBorder(const CoordRect &rect) const {
    return std::ranges::any_of(m_outlines, [&](const auto &outline) { return outline->hasBorder(rect); });
}

MapGround::MapGround(std::span<const Map> maps) : m_has_maps(!maps.empty()) {
    std::vector<MapId> below;
    for (const Map &map : maps) {
        if (map.package())
            m_packages.push_back(map);
        else if (map.driver().hasGround())
            below.push_back(map.id());
    }
    m_below = std::make_shared<const std::vector<MapId>>(std::move(below));
}

/** Whether a package has all tiles in one part of its area. If one is missing the maps below are better than nothing.
 */
bool MapGround::hasTiles(const Map &map, const PackageOutline &outline, MapSelection selection) {
    /* at the border there are tiles with only a corner of the area, nothing may be there */
    selection.is_elsewhere = [&](std::uint64_t, const CoordRect &square) { return !outline.hasMuchOf(square); };
    return map.driver().hasTiles(selection);
}

bool MapGround::isOutdated(const GroundPart &part) const {
    return !std::ranges::all_of(part.m_used, [&](const GroundPart::Used &used) {
        return hasTiles(m_packages[used.package], *used.outline, part.m_selection);
    });
}

GroundPart MapGround::at(const CoordRect &area, int order, double pixel) const {
    GroundPart ret;
    ret.m_below = m_below;
    ret.has_gaps = !m_has_maps;
    if (m_packages.empty() || area.isEmpty()) return ret;
    const bool has_below = !m_below->empty();
    const double meter = units_per_meter(area.bottom / 2 + area.top / 2);

    const CoordRect around = enlarged(area, max_gap * meter);
    ret.m_selection = {.area = area, .order = order};
    for (std::size_t i = 0; i < m_packages.size(); i++) {
        for (const auto &outline : m_packages[i].outlines()) {
            if (!outline->bounds().intersects(around)) continue;
            if (has_below) {
                if (!hasTiles(m_packages[i], *outline, ret.m_selection)) continue;
                ret.m_used.push_back({i, outline});
            }
            ret.m_outlines.push_back(outline);
        }
    }
    if (std::ranges::any_of(ret.m_outlines, [&](const auto &outline) { return outline->contains(area); })) {
        ret.is_complete = true;
        ret.m_outlines.clear();
        return ret;
    }
    ret.is_complete = addSeams(ret, area, pixel, meter);
    if (ret.is_complete) {
        ret.seams.clear();
        ret.m_outlines.clear();
        return ret;
    }
    ret.has_gaps = !has_below;
    for (const auto &outline : ret.m_outlines) ret.areas.push_back(outline->rings());
    return ret;
}

/**
 * Look for the borders between two packages, and cover the gaps there
 *
 * @return Whether the packages have everything together: there is no other border in the area, and its corners are
 * known
 */
bool MapGround::addSeams(GroundPart &part, const CoordRect &area, double pixel, double meter) {
    const auto &outlines = part.m_outlines;
    if (outlines.size() < 2) return false;
    const double gap = max_gap * meter, width = seam_width * meter, step = std::max(2 * gap, 4 * pixel);
    const CoordRect around = enlarged(area, gap);
    bool is_complete = true;
    for (const auto &outline : outlines) {
        const auto has_neighbour = [&](Point2i p) {
            return std::ranges::any_of(
                outlines, [&](const auto &other) { return other != outline && other->isAt(p, gap); });
        };
        const auto add = [&](const PackageOutline::Line &line, std::size_t row) {
            /* it is in several rows */
            if (row != std::max(outline->rowAt(std::min(line.a.y, line.b.y)), outline->rowAt(around.bottom)))
                return false;
            const auto inside = part_inside(line.a, line.b, around);
            if (!inside) return false;
            const double x = static_cast<double>(line.b.x) - line.a.x, y = static_cast<double>(line.b.y) - line.a.y;
            const double length = std::hypot(x, y);
            if (length == 0) return false;
            const auto at = [&](double t) {
                return Point2i{
                    static_cast<int>(std::lround(line.a.x + t * x)), static_cast<int>(std::lround(line.a.y + t * y))};
            };
            const auto [from, to] = *inside;
            const int count = std::max(1, static_cast<int>(std::ceil((to - from) * length / step)));
            const auto border = [&](int i) { return from + (to - from) * i / count; };
            for (int first = 0, i = 0; i <= count; i++) {
                const bool has_piece = i < count;
                const Point2i middle = has_piece ? at((border(i) + border(i + 1)) / 2) : Point2i{};
                if (has_piece && has_neighbour(middle)) continue;
                if (has_piece && area.contains(middle)) is_complete = false;
                if (first < i) {
                    /* a bit longer, so that there is no corner missing between two of them */
                    const double t0 = border(first) - width / length, t1 = border(i) + width / length;
                    const double dx = -y / length * width, dy = x / length * width;
                    const auto corner = [&](double t, int side) {
                        return Point2i{
                            static_cast<int>(std::lround(line.a.x + t * x + side * dx)),
                            static_cast<int>(std::lround(line.a.y + t * y + side * dy))};
                    };
                    part.seams.push_back({corner(t0, 1), corner(t1, 1), corner(t1, -1), corner(t0, -1), corner(t0, 1)});
                }
                first = i + 1;
            }
            return false;
        };
        outline->anyLine(around, add);
    }
    const auto is_known = [&](Point2i p) {
        return std::ranges::any_of(outlines, [&](const auto &outline) { return outline->contains(p); }) ||
               std::ranges::count_if(outlines, [&](const auto &outline) { return outline->isAt(p, gap); }) > 1;
    };
    return is_complete && is_known({area.left, area.bottom}) && is_known({area.right, area.bottom}) &&
           is_known({area.right, area.top}) && is_known({area.left, area.top});
}
