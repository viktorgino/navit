#ifndef NAVIT_MAPTOOL_GEOM_SEGMENTS_H
#define NAVIT_MAPTOOL_GEOM_SEGMENTS_H

#include <glib.h>
#include "geom.h"

/* Lists of struct geom_poly_segment */
GList *geom_poly_segments_insert(
    GList *list, struct geom_poly_segment *first, struct geom_poly_segment *second, struct geom_poly_segment *third);
GList *geom_poly_segments_remove(GList *list, struct geom_poly_segment *seg);
GList *geom_poly_segments_sort(GList *in, enum geom_poly_segment_type type);
int geom_poly_segments_point_inside(GList *in, struct coord *c);

#endif
