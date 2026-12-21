#include "tile_selection.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

/** End of the world in the Mercator projection */
static constexpr double world_limit = mercator_earth_radius * 3.14159265358979323846;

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

std::vector<TileKey> replace_missing_tiles(
    const std::vector<TileKey> &wanted, const std::function<bool(const TileKey &)> &available) {
    std::unordered_set<TileKey> shown;

    const std::function<void(const TileKey &, int)> add_children = [&](const TileKey &key, int levels) {
        if (!levels || key.lod >= TileKey::max_lod) return;
        for (int i = 0; i < 4; i++) {
            const TileKey child = key.child(i);
            if (available(child))
                shown.insert(child);
            else
                add_children(child, levels - 1);
        }
    };
    for (const TileKey &key : wanted) {
        if (available(key)) {
            shown.insert(key);
            continue;
        }
        TileKey parent = key;
        bool found = false;
        while (!found && parent.lod > 0) {
            parent = parent.parent();
            found = available(parent);
        }
        if (found)
            shown.insert(parent);
        else
            add_children(key, 3);
    }

    std::vector<TileKey> result;
    for (const TileKey &key : shown) {
        bool covered = false;
        for (TileKey parent = key; !covered && parent.lod > 0;) {
            parent = parent.parent();
            covered = shown.contains(parent);
        }
        if (!covered) result.push_back(key);
    }
    return result;
}
