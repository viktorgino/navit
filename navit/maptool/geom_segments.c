/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2011 Navit Team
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

#include <glib.h>
#include "geom_segments.h"

GList *geom_poly_segments_insert(
    GList *list, struct geom_poly_segment *first, struct geom_poly_segment *second, struct geom_poly_segment *third) {
    int count;
    struct geom_poly_segment *ret;
    struct coord *pos;

    if (!second) return NULL;
    ret = g_new(struct geom_poly_segment, 1);
    ret->type = second->type;
    count = (second->last - second->first) + 1;
    if (first) count += (first->last - first->first);
    if (third) count += (third->last - third->first);
    ret->first = g_new(struct coord, count);
    pos = ret->first;
    if (first) {
        count = (first->last - first->first) + 1;
        geom_coord_copy(first->first, pos, count, coord_is_equal(*first->first, *second->first));
        pos += count - 1;
    }
    count = (second->last - second->first) + 1;
    geom_coord_copy(second->first, pos, count, 0);
    pos += count;
    if (third) {
        pos--;
        count = (third->last - third->first) + 1;
        geom_coord_copy(third->first, pos, count, coord_is_equal(*third->last, *second->last));
        pos += count;
    }
    ret->last = pos - 1;
    list = g_list_prepend(list, ret);
    return list;
}

GList *geom_poly_segments_remove(GList *list, struct geom_poly_segment *seg) {
    if (seg) {
        list = g_list_remove(list, seg);
        geom_poly_segment_destroy(seg, NULL);
    }
    return list;
}

GList *geom_poly_segments_sort(GList *in, enum geom_poly_segment_type type) {
    GList *ret = NULL;
    while (in) {
        struct geom_poly_segment *seg = in->data;
        GList *tmp = ret;
        struct geom_poly_segment *merge_first = NULL, *merge_last = NULL;
        while (tmp) {
            struct geom_poly_segment *cseg = tmp->data;
            if (geom_poly_segment_compatible(seg, cseg, -1)) merge_first = cseg;
            if (geom_poly_segment_compatible(seg, cseg, 1)) merge_last = cseg;
            tmp = g_list_next(tmp);
        }
        if (merge_first == merge_last) merge_last = NULL;
        ret = geom_poly_segments_insert(ret, merge_first, seg, merge_last);
        ret = geom_poly_segments_remove(ret, merge_first);
        ret = geom_poly_segments_remove(ret, merge_last);
        in = g_list_next(in);
    }
    in = ret;
    while (in) {
        struct geom_poly_segment *seg = in->data;
        if (coord_is_equal(*seg->first, *seg->last)) {
            long long area = geom_poly_area(seg->first, seg->last - seg->first + 1);
            if (type == geom_poly_segment_type_way_right_side && seg->type == geom_poly_segment_type_way_right_side) {
                seg->type = area > 0 ? geom_poly_segment_type_way_outer : geom_poly_segment_type_way_inner;
            }
        }
        in = g_list_next(in);
    }
    return ret;
}

int geom_poly_segments_point_inside(GList *in, struct coord *c) {
    int open_matches = 0, closed_matches = 0;
    while (in) {
        struct geom_poly_segment *seg = in->data;
        if (geom_poly_point_inside(seg->first, seg->last - seg->first + 1, c)) {
            if (coord_is_equal(*seg->first, *seg->last))
                closed_matches++;
            else
                open_matches++;
        }
        else {
        }
        in = g_list_next(in);
    }
    if (closed_matches) {
        if (closed_matches & 1)
            return 1;
        else
            return 0;
    }
    if (open_matches) {
        if (open_matches & 1)
            return -1;
        else
            return 0;
    }
    return 0;
}
