#include "tile_selection.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <unordered_set>

/** End of the world in the Mercator projection */
static constexpr double world_limit = earth_radius * 3.14159265358979323846;

/** Whether a tile intersects a convex area, which is either clockwise or counterclockwise */
static bool intersects(const TileKey &key, const std::array<QPointF, 4> &area) {
    const QPointF p = key.origin();
    const double size = key.size();
    const QPointF corners[] = {p, p + QPointF(size, 0), p + QPointF(size, size), p + QPointF(0, size)};

    const auto separated = [&](double nx, double ny) {
        double min0 = HUGE_VAL, max0 = -HUGE_VAL, min1 = HUGE_VAL, max1 = -HUGE_VAL;
        for (int i = 0; i < 4; i++) {
            const double a = corners[i].x() * nx + corners[i].y() * ny, b = area[i].x() * nx + area[i].y() * ny;
            min0 = std::min(min0, a), max0 = std::max(max0, a);
            min1 = std::min(min1, b), max1 = std::max(max1, b);
        }
        return max0 <= min1 || max1 <= min0;
    };
    if (separated(1, 0) || separated(0, 1)) return false;
    for (int i = 0; i < 4; i++) {
        const QPointF edge = area[(i + 1) % 4] - area[i];
        if (separated(-edge.y(), edge.x())) return false;
    }
    return true;
}

static void select(
    const MapCamera &camera, const TileKey &key, const std::array<QPointF, 4> &area, double min_depth,
    std::vector<TileKey> &result) {
    if (!intersects(key, area)) return;
    if (key.lod < TileKey::max_lod) {
        /* scale of the closest corner */
        double depth = HUGE_VAL;
        for (int i = 0; i < 4; i++) {
            const QPointF corner = key.origin() + QPointF((i & 1) * key.size(), (i >> 1) * key.size());
            depth = std::min(depth, camera.depth(corner));
        }
        /* only what can be seen matters, and halfway to the center is a better estimation for a tilted tile */
        depth = (std::max(depth, min_depth) + std::max(camera.depth(key.center()), min_depth)) / 2;
        const double zoom = camera.zoom - std::log2(depth / camera.distance());
        if (key.lod < std::floor(zoom + 0.5)) {
            for (int i = 0; i < 4; i++) select(camera, key.child(i), area, min_depth, result);
            return;
        }
    }
    result.push_back(key);
}

std::vector<TileKey> select_tiles(const MapCamera &camera) {
    std::vector<TileKey> result;
    const std::array<QPointF, 4> area = camera.visibleGround();
    double min_depth = HUGE_VAL;
    for (const QPointF &corner : area) min_depth = std::min(min_depth, camera.depth(corner));

    const TileKey first = TileKey::at({-world_limit, -world_limit}, 0),
                  last = TileKey::at({world_limit, world_limit}, 0);
    for (int x = first.x; x <= last.x; x++) {
        for (int y = first.y; y <= last.y; y++) select(camera, {0, x, y}, area, min_depth, result);
    }
    std::erase_if(result, [](const TileKey &key) {
        const QPointF p = key.origin();
        return p.x() >= world_limit || p.y() >= world_limit || p.x() + key.size() <= -world_limit ||
               p.y() + key.size() <= -world_limit;
    });
    /* distance on the screen would favour what is at the horizon */
    std::ranges::sort(result, {}, [&](const TileKey &key) {
        const QPointF p = key.origin(), offset = key.center() - camera.center;
        const double x = std::clamp(camera.center.x(), p.x(), p.x() + key.size()) - camera.center.x();
        const double y = std::clamp(camera.center.y(), p.y(), p.y() + key.size()) - camera.center.y();
        return std::pair(std::hypot(x, y), std::hypot(offset.x(), offset.y()));
    });
    return result;
}

std::vector<TileKey> select_tiles_ahead(const MapCamera &camera, QPointF velocity, const std::vector<TileKey> &wanted) {
    constexpr double seconds = 0.5; /* building a tile takes less */
    QPointF offset = velocity * seconds;
    const double length = std::hypot(offset.x(), offset.y());
    const double view = camera.resolution() * std::max(camera.viewport.width(), camera.viewport.height());
    if (length < 8 * camera.resolution()) return {};
    /* not more than what is needed if it stops */
    if (length > view / 2) offset *= view / 2 / length;

    MapCamera next = camera;
    next.center += offset;
    std::vector<TileKey> result = select_tiles(next);
    const std::unordered_set<TileKey> in_view(wanted.begin(), wanted.end());
    std::erase_if(result, [&](const TileKey &key) { return in_view.contains(key); });
    return result;
}

std::vector<TileKey> replace_missing_tiles(
    const std::vector<TileKey> &wanted, const std::function<bool(const TileKey &)> &available) {
    std::unordered_set<TileKey> shown;

    /* returns whether they cover all of the tile */
    const std::function<bool(const TileKey &, int)> add_children = [&](const TileKey &key, int levels) {
        if (!levels || key.lod >= TileKey::max_lod) return false;
        bool complete = true;
        for (int i = 0; i < 4; i++) {
            const TileKey child = key.child(i);
            if (available(child))
                shown.insert(child);
            else if (!add_children(child, levels - 1))
                complete = false;
        }
        return complete;
    };
    for (const TileKey &key : wanted) {
        if (available(key)) {
            shown.insert(key);
            continue;
        }
        /* they were made for a view that is closer to the current one than the one of a tile with less details */
        if (add_children(key, 3)) continue;
        for (TileKey parent = key; parent.lod > 0;) {
            parent = parent.parent();
            if (!available(parent)) continue;
            shown.insert(parent);
            break;
        }
    }

    std::vector<TileKey> result(shown.begin(), shown.end());
    std::ranges::sort(result, {}, [](const TileKey &key) { return std::tuple(key.lod, key.x, key.y); });
    return result;
}
