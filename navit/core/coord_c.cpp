/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

/**
 * @file
 * The coordinate functions for the parts of Navit that are written in C, see coord.h, projection.h and transform.h.
 */
#include <climits>
#include <cstdlib>

#include "core/c_memory.h"

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/map_transform.h"

extern "C" {
#include "attr.h"
#include "debug.h"
#include "transform.h"
}

/** The same as C structs, both are just two integers */
static std::span<const Point2i> to_span(const struct coord *c, int count) {
    static_assert(sizeof(struct coord) == sizeof(Point2i));
    return {reinterpret_cast<const Point2i *>(c), static_cast<size_t>(count)};
}

struct coord *coord_get(unsigned char **p) {
    struct coord *ret = reinterpret_cast<struct coord *>(*p);
    *p += sizeof(*ret);
    return ret;
}

struct coord *coord_new_from_attrs(struct attr *parent, struct attr **attrs) {
    const struct attr *x = attr_search(attrs, attr_x), *y = attr_search(attrs, attr_y);
    if (!x || !y) return nullptr;
    auto *c = static_cast<struct coord *>(c_alloc(sizeof(struct coord)));
    *c = {static_cast<int>(x->u.num), static_cast<int>(y->u.num)};
    return c;
}

unsigned int coord_hash(const void *key) {
    const auto *c = static_cast<const struct coord *>(key);
    return static_cast<unsigned int>(c->x ^ c->y);
}

int coord_equal(const void *a, const void *b) {
    return to_point2i(*static_cast<const struct coord *>(a)) == to_point2i(*static_cast<const struct coord *>(b));
}

int coord_parse(const char *text, enum projection pro, struct coord *result) {
    const std::optional<ParsedCoordinate> parsed = parse_coordinate(text);
    if (!parsed) return 0;
    *result = to_coord(parsed->toMap(pro));
    return parsed->length;
}

void coord_print(enum projection pro, struct coord *c, FILE *out) {
    const auto sign = [](int value) { return value < 0 ? "-" : ""; };
    const auto absolute = [](int value) { return value < 0 ? 0u - static_cast<unsigned>(value) : value; };
    fprintf(
        out, "%s: %s0x%x %s0x%x\n", projection_to_name(pro), sign(c->x), absolute(c->x), sign(c->y), absolute(c->y));
}

int coord_rect_overlap(struct coord_rect *a, struct coord_rect *b) {
    return CoordRect::fromMap(*a).intersects(CoordRect::fromMap(*b));
}

int coord_rect_contains(struct coord_rect *r, struct coord *c) {
    return CoordRect::fromMap(*r).contains(to_point2i(*c));
}

void coord_rect_extend(struct coord_rect *r, struct coord *c) {
    CoordRect rect = CoordRect::fromMap(*r);
    rect.extend(to_point2i(*c));
    *r = rect.toMap();
}

const char *projection_to_name(enum projection pro) { return projection_name(pro); }

void transform_to_geo(enum projection pro, const struct coord *c, struct coord_geo *g) {
    const GeoCoord geo = to_geo(pro, to_point2i(*c));
    g->lat = geo.lat;
    g->lng = geo.lng;
}

void transform_from_geo(enum projection pro, const struct coord_geo *g, struct coord *c) {
    if (const std::optional<Point2i> p = from_geo(pro, {.lat = g->lat, .lng = g->lng})) *c = to_coord(*p);
}

void transform_from_to(struct coord *cfrom, enum projection from, struct coord *cto, enum projection to) {
    *cto = to_coord(convert_projection(to_point2i(*cfrom), from, to));
}

double transform_scale(int y) { return mercator_scale(y); }

double transform_distance(enum projection pro, struct coord *c1, struct coord *c2) {
    return map_distance(pro, to_point2i(*c1), to_point2i(*c2));
}

double transform_polyline_length(enum projection pro, struct coord *c, int count) {
    return polyline_length(pro, to_span(c, count));
}

void transform_project(enum projection pro, struct coord *c, int distance, int angle, struct coord *res) {
    if (pro != projection_mg) {
        dbg(lvl_error, "Unsupported projection: %d", pro);
        return;
    }
    *res = to_coord(point_in_direction(to_point2i(*c), distance, angle));
}

int transform_distance_sq(struct coord *c1, struct coord *c2) {
    return distance_squared(to_point2i(*c1), to_point2i(*c2));
}

int transform_distance_polyline_sq(struct coord *c, int count, struct coord *ref, struct coord *lpnt, int *pos) {
    if (count >= 2 && pos) *pos = 0;
    const std::optional<ClosestPoint> closest = closest_point(to_span(c, count), to_point2i(*ref));
    if (!closest) return INT_MAX;
    if (lpnt) *lpnt = to_coord(closest->point);
    if (pos) *pos = closest->segment;
    return closest->distance_squared;
}

int transform_distance_line_sq(struct coord *l0, struct coord *l1, struct coord *ref, struct coord *lpnt) {
    struct coord line[] = {*l0, *l1};
    return transform_distance_polyline_sq(line, 2, ref, lpnt, nullptr);
}

int transform_get_angle_delta(struct coord *c1, struct coord *c2, int dir) {
    return dir == -1 ? bearing(to_point2i(*c2), to_point2i(*c1)) : bearing(to_point2i(*c1), to_point2i(*c2));
}

struct coord transform_get_center(const struct transformation *t) { return to_coord(t->center()); }

void transform_set_center(struct transformation *t, const struct coord *c) { t->setCenter(to_point2i(*c)); }

enum projection transform_get_projection(const struct transformation *t) { return t->pro(); }
