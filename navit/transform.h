/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#ifndef NAVIT_TRANSFORM_H
#define NAVIT_TRANSFORM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <math.h>
#include "coord.h"
#include "attr.h"
#include "point.h"

    /** See core/map_transform.h, there is no access to it from C */
    struct transformation;

    void transform_to_geo(enum projection pro, const struct coord *c, struct coord_geo *g);
    void transform_from_geo(enum projection pro, const struct coord_geo *g, struct coord *c);
    void transform_from_to(struct coord *cfrom, enum projection from, struct coord *cto, enum projection to);
    /** Mercator units per meter */
    double transform_scale(int y);
    /** Distance in meters */
    double transform_distance(enum projection pro, struct coord *c1, struct coord *c2);
    double transform_polyline_length(enum projection pro, struct coord *c, int count);
    /** Get the point in a distance in meters and a direction in degrees */
    void transform_project(enum projection pro, struct coord *c, int distance, int angle, struct coord *res);
    /** Square of the distance in units of the map, `INT_MAX` if it doesn't fit */
    int transform_distance_sq(struct coord *c1, struct coord *c2);

    /**
     * @brief Get the point of a line segment that is closest to another point
     *
     * @param[out] lpnt Receives the point, can be `NULL`
     * @return The square of the distance, `INT_MAX` without a point if it doesn't fit
     */
    int transform_distance_line_sq(struct coord *l0, struct coord *l1, struct coord *ref, struct coord *lpnt);
    /** The same for several segments, `pos` receives the index of the closest one and can be `NULL` */
    int transform_distance_polyline_sq(struct coord *c, int count, struct coord *ref, struct coord *lpnt, int *pos);

    /** Direction from one point to another in degrees, or the other way around if `dir` is -1 */
    int transform_get_angle_delta(struct coord *c1, struct coord *c2, int dir);

    struct coord transform_get_center(const struct transformation *t);
    void transform_set_center(struct transformation *t, const struct coord *c);
    enum projection transform_get_projection(const struct transformation *t);
#ifdef __cplusplus
}
#endif

#endif
