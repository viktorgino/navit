#include "transform_2.h"

struct coord_3d {
    int x;
    int y;
    int z;
};

struct z_clip_result {
    struct coord_3d clipped_coord;
    int visible;
    int process_coord_again;
    int skip_coord;
};

#define POST_SHIFT 5

#ifdef ENABLE_ROLL
#define HOG(t) ((t).hog)
#else
#define HOG(t) 0
#endif

const navit_float gar2geo_units = 360.0 / (1 << 24);
const navit_float geo2gar_units = 1 / (360.0 / (1 << 24));

static point transform_project_onto_view_plane(const transformation *t, coord_3d c) {
    struct point result;
    result.x = (long long)c.x * t->xscale / c.z;
    result.y = (long long)c.y * t->yscale / c.z;
    return result;
}

static bool transform_points_too_close(Point2i p, Point2i p_old, int mindist) {
    if (!mindist) {
        return false;
    }
    // approximation of Euclidean distance
    return (abs(p.x - p_old.x) + abs(p.y - p_old.y)) < mindist;
}

static void transform_to_geo2(projection pro, Point2i coord, coord_geo *g) {
    int x, y, northern, zone;
    switch (pro) {
        case projection_mg:
            g->lng = coord.x / 6371000.0 / M_PI * 180;
            g->lat = navit_atan(exp(coord.y / 6371000.0)) / M_PI * 360 - 90;
            break;
        case projection_garmin:
            g->lng = coord.x * gar2geo_units;
            g->lat = coord.y * gar2geo_units;
            break;
        case projection_utm:
            x = coord.x;
            y = coord.y;
            northern = y >= 0;
            if (!northern) {
                y += 10000000;
            }
            zone = (x / 1000000);
            x = x % 1000000;
            transform_utm_to_geo(x, y, zone, northern, g);
            break;
        default:
            break;
    }
}

static Point2i transform_from_geo2(projection pro, const coord_geo &g) {
    switch (pro) {
        case projection_mg:
            return {
                static_cast<int>(g.lng * 6371000.0 * M_PI / 180),
                static_cast<int>(log(navit_tan(M_PI_4 + g.lat * M_PI / 360)) * 6371000.0)};
        case projection_garmin:
            return {static_cast<int>(g.lng * geo2gar_units), static_cast<int>(g.lat * geo2gar_units)};
        default:
            return {};
    }
}

static Point2i transform_correct_projection(const transformation *t, projection required_projection, Point2i coord) {
    if (required_projection == t->pro) return coord;

    struct coord_geo g{};
    transform_to_geo2(required_projection, coord, &g);
    return transform_from_geo2(t->pro, g);
}

static Point2i transform_shift_by_center_and_scale(const transformation *t, Point2i coord) {
    return {(coord.x - t->map_center.x) >> t->scale_shift, (coord.y - t->map_center.y) >> t->scale_shift};
}

static coord_3d transform_rotate(const transformation *t, Point2i coord) {
    struct coord_3d result;
    result.x = coord.x * t->m00 + coord.y * t->m01 + HOG(*t) * t->m02;
    result.y = coord.x * t->m10 + coord.y * t->m11 + HOG(*t) * t->m12;
    result.z = (coord.x * t->m20 + coord.y * t->m21 + HOG(*t) * t->m22);
    result.z += t->offz << POST_SHIFT;
    dbg(lvl_debug, "result: (%d,%d,%d)", result.x, result.y, result.z);
    return result;
}

static coord_3d transform_z_clip(coord_3d c, coord_3d c_old, int zlimit) {
    struct coord_3d result;
    float clip_factor = ((float)zlimit - c.z) / (c_old.z - c.z);
    dbg(lvl_debug, "in (%d,%d,%d) - (%d,%d,%d)", c.x, c.y, c.z, c_old.x, c_old.y, c_old.z);
    result.x = c.x + (c_old.x - c.x) * clip_factor;
    result.y = c.y + (c_old.y - c.y) * clip_factor;
    result.z = zlimit;
    dbg(lvl_debug, "clip result: (%d,%d,%d)", result.x, result.y, result.z);
    return result;
}

static z_clip_result transform_z_clip_if_necessary(coord_3d coord, int zlimit, z_clip_result clip_result_old) {
    int visibility_changed;
    struct z_clip_result clip_result = {{0, 0}, 0, 0, 0};
    clip_result.visible = (coord.z < zlimit ? 0 : 1);
    visibility_changed = (clip_result_old.visible != -1) && (clip_result.visible != clip_result_old.visible);
    if (visibility_changed) {
        clip_result.clipped_coord = transform_z_clip(coord, clip_result_old.clipped_coord, zlimit);
    }
    else {
        clip_result.clipped_coord = coord;
    }
    if (clip_result.visible && visibility_changed) {
        // line was clipped, but current point
        // is visible -> process it again
        clip_result.process_coord_again = 1;
    }
    else if (!clip_result.visible && !visibility_changed) {
        clip_result.skip_coord = 1;
    }
    return clip_result;
}

void transform_point_buf(
    const transformation *t, projection required_projection, std::span<const Point2i> coords, PointList &result,
    int mindist, int width, std::vector<int> *width_result) {
    const int zlimit = t->znear;
    const int count = static_cast<int>(coords.size());
    struct z_clip_result clip_result, clip_result_old = {{0, 0}, -1, 0, 0};

    result.clear();
    result.reserve(coords.size());
    if (width_result) {
        width_result->clear();
        width_result->reserve(coords.size());
    }

    dbg(lvl_debug, "count=%d", count);
    for (int i = 0; i < count; i++) {
        Point2i screen;
        dbg(lvl_debug, "input coord %d: (%d, %d)", i, coords[i].x, coords[i].y);

        const Point2i projected = transform_correct_projection(t, required_projection, coords[i]);
        const Point2i shifted = transform_shift_by_center_and_scale(t, projected);
        const coord_3d rotated = transform_rotate(t, shifted);

        if (t->ddd) {
            clip_result = transform_z_clip_if_necessary(rotated, zlimit, clip_result_old);
            clip_result_old = clip_result;
            if (clip_result.process_coord_again) {
                i--;
            }
            else if (clip_result.skip_coord) {
                continue;
            }
            screen = to_point2i(transform_project_onto_view_plane(t, clip_result.clipped_coord));
        }
        else {
            screen = {rotated.x >> POST_SHIFT, rotated.y >> POST_SHIFT};
        }
        screen.x += t->offx;
        screen.y += t->offy;
        dbg(lvl_debug, "result: (%d, %d)", screen.x, screen.y);

        if (i > 0 && i != count - 1 && coords[i + 1] != coords[0]) {
            if (!result.empty() && transform_points_too_close(screen, result.back(), mindist)) {
                continue;
            }
        }

        result.push_back(screen);

        if (width_result) {
            if (t->ddd) {
                dbg(lvl_debug, "width %d * %d / %d", width, t->wscale, clip_result.clipped_coord.z);
                width_result->push_back(width * t->wscale / clip_result.clipped_coord.z);
            }
            else {
                width_result->push_back(width);
            }
        }
    }
}

std::optional<Point2i> transform_point(const transformation *t, projection required_projection, Point2i coord) {
    PointList result;
    transform_point_buf(t, required_projection, {&coord, 1}, result, 0, 0);
    if (result.empty()) return std::nullopt;
    return result.front();
}
