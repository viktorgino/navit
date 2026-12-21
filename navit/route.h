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

/**
 * @file route.h
 * @brief Minimal C bridge for legacy navigation.c (scheduled for removal in Chunk 6.4)
 *
 * New C++ code should use core/router.h directly.
 */

#ifndef NAVIT_ROUTE_H
#define NAVIT_ROUTE_H

#include "coord.h"
#include "item.h"

#ifdef __cplusplus
extern "C" {
#endif

    enum attr_type;
    enum projection;
    struct attr;
    struct attr_iter;
    struct map;
    struct map_selection;
    struct route;
    struct vehicleprofile;

    enum route_path_flags {
        route_path_flag_none = 0,
        route_path_flag_cancel = 1,
        route_path_flag_async = 2,
        route_path_flag_no_rebuild = 4,
    };

    enum route_status {
        route_status_no_destination = 0,
        route_status_destination_set = 1,
        route_status_not_found = 1 | 2,
        route_status_building_path = 1 | 4,
        route_status_building_graph = 1 | 4 | 8,
        route_status_path_done_new = 1 | 16,
        route_status_path_done_incremental = 1 | 32,
    };

    int route_has_graph(struct route *this_);
    const struct vehicleprofile *route_get_profile(struct route *this_);
    enum route_path_flags route_get_flags(struct route *this_);
    int route_get_attr(struct route *this_, enum attr_type type, struct attr *attr, struct attr_iter *iter);
    int route_add_attr(struct route *this_, struct attr *attr);
    int route_remove_attr(struct route *this_, struct attr *attr);
    struct map *route_get_map(struct route *this_);
    struct map *route_get_graph_map(struct route *this_);
    struct map_selection *route_rect(int order, struct coord *c1, struct coord *c2, int rel, int abs);
    void route_init(void);

#ifdef __cplusplus
}
#endif

#endif
