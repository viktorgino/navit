#include "core/water_areas.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include "core/geometry.h"

WaterAreas::WaterAreas(
    const std::vector<Map> &maps, const CoordRect &area, projection pro, const std::atomic<bool> *canceled)
    : m_pro(pro) {
    MapCursor cursor(maps, {.area = area, .pro = pro}, canceled);
    while (MapItem *item = cursor.next()) {
        /* the squares of sea (type_poly_water_tiled) are of no use, small islands are missing in them */
        const bool isCoast = item->type() == type_water_line;
        if (item->type() != type_poly_water && !isCoast) continue;
        const std::span<const Point2i> coords = item->coords();
        if (coords.size() < 2) continue;
        Area water{
            .isCoast = isCoast,
            .bounds = CoordRect::at(coords.front()),
            .lines = {PointList(coords.begin(), coords.end())}};
        for (const Point2i &p : coords) water.bounds.extend(p);
        if (!water.bounds.intersects(area)) continue;
        for (PointList &hole : item->holes()) water.lines.push_back(std::move(hole));
        m_areas.push_back(std::move(water));
    }
}

bool WaterAreas::isBetween(Point2i from, Point2i to) const {
    const double length = map_distance(m_pro, from, to);
    if (length <= min_width) return false;
    CoordRect bounds = CoordRect::at(from);
    bounds.extend(to);
    const int64_t dx = int64_t{to.x} - from.x, dy = int64_t{to.y} - from.y;

    /* the parts of the line that are in the water, in meters from its start */
    std::vector<std::pair<double, double>> parts;
    std::vector<double> shores;
    std::vector<std::pair<double, bool>> coasts; /* `true` if the sea begins there */
    for (const Area &water : m_areas) {
        if (!water.bounds.intersects(bounds)) continue;
        /* All places where the line would enter or leave the area if it had no ends. It begins outside of it then. */
        shores.clear();
        for (const PointList &line : water.lines) {
            for (std::size_t i = water.isCoast; i < line.size(); ++i) {
                const Point2i &a = line[i ? i - 1 : line.size() - 1], &b = line[i];
                /* on which side of the line they are */
                const int64_t sideA = dx * (int64_t{a.y} - from.y) - dy * (int64_t{a.x} - from.x);
                const int64_t sideB = dx * (int64_t{b.y} - from.y) - dy * (int64_t{b.x} - from.x);
                if ((sideA >= 0) == (sideB >= 0)) continue;
                const double part = static_cast<double>(sideA) / static_cast<double>(sideA - sideB);
                const double x = a.x + part * (static_cast<double>(b.x) - a.x) - from.x;
                const double y = a.y + part * (static_cast<double>(b.y) - a.y) - from.y;
                const auto fx = static_cast<double>(dx), fy = static_cast<double>(dy);
                const double distance = (x * fx + y * fy) / (fx * fx + fy * fy) * length;
                /* the land is on the left of a coast */
                if (!water.isCoast)
                    shores.push_back(distance);
                else if (distance >= 0 && distance <= length)
                    coasts.emplace_back(distance, sideA < 0);
            }
        }
        std::ranges::sort(shores);
        for (std::size_t i = 0; i + 1 < shores.size(); i += 2) {
            const double begin = std::max(shores[i], 0.0), end = std::min(shores[i + 1], length);
            if (begin < end) parts.emplace_back(begin, end);
        }
    }

    std::ranges::sort(coasts);
    std::optional<double> begin;
    if (!coasts.empty() && !coasts.front().second) begin = 0;
    for (const auto &[distance, isToSea] : coasts) {
        if (isToSea && !begin) begin = distance;
        if (!isToSea && begin) parts.emplace_back(*std::exchange(begin, std::nullopt), distance);
    }
    if (begin) parts.emplace_back(*begin, length);

    /* an area can go on in the next one, and a river in the sea */
    std::ranges::sort(parts);
    std::optional<std::pair<double, double>> water;
    const auto isEntered = [&] { return water && water->first > 0 && water->second - water->first > min_width; };
    for (const auto &[begin, end] : parts) {
        if (water && begin <= water->second + min_width) {
            water->second = std::max(water->second, end);
            continue;
        }
        if (isEntered()) return true;
        water = {begin, end};
    }
    return isEntered();
}
