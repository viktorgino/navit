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
 * The coordinate functions for the parts of Navit that are written in C, see coord.h and transform.h.
 */
#include "core/coordinates.h"
#include "core/geometry.h"

extern "C" {
#include "transform.h"
}

int coord_parse(const char *text, enum projection pro, struct coord *result) {
    const std::optional<ParsedCoordinate> parsed = parse_coordinate(text);
    if (!parsed) return 0;
    *result = to_coord(parsed->toMap(pro));
    return parsed->length;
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

void transform_to_geo(enum projection pro, const struct coord *c, struct coord_geo *g) {
    const GeoCoord geo = to_geo(pro, to_point2i(*c));
    g->lat = geo.lat;
    g->lng = geo.lng;
}

void transform_from_geo(enum projection pro, const struct coord_geo *g, struct coord *c) {
    if (const std::optional<Point2i> p = from_geo(pro, {.lat = g->lat, .lng = g->lng})) *c = to_coord(*p);
}

double transform_distance(enum projection pro, struct coord *c1, struct coord *c2) {
    return map_distance(pro, to_point2i(*c1), to_point2i(*c2));
}

int transform_get_angle_delta(struct coord *c1, struct coord *c2, int dir) {
    return dir == -1 ? bearing(to_point2i(*c2), to_point2i(*c1)) : bearing(to_point2i(*c1), to_point2i(*c2));
}
