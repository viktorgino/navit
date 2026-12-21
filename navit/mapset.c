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

/** @file
 *
 * @brief Contains code used for loading more than one map
 *
 * The code in this file introduces "mapsets", which are collections of several maps.
 * This enables navit to operate on more than one map at once. See map.c / map.h to learn
 * how maps are handled.
 */

#include <string.h>
#include "core/c_collections.h"
#include "core/c_memory.h"
#include "debug.h"
#include "item.h"
#include "mapset.h"
#include "projection.h"
#include "map.h"
#include "navit_object.h"

struct mapset {
    NAVIT_OBJECT
    struct c_list *maps; /**< Linked list of all the maps in the mapset */
};

struct attr_iter {
    struct c_list *last;
};

/**
 * @brief Creates a new, empty mapset
 *
 * @return The new mapset
 */
struct mapset *mapset_new(struct attr *parent, struct attr **attrs) {
    struct mapset *ms;

    ms = c_new0(struct mapset, 1);
    ms->func = &mapset_func;
    navit_object_ref((struct navit_object *)ms);
    ms->attrs = attr_list_dup(attrs);

    return ms;
}

struct mapset *mapset_dup(struct mapset *ms) {
    struct mapset *ret = mapset_new(NULL, ms->attrs);
    ret->maps = c_list_copy(ms->maps);
    return ret;
}

struct attr_iter *mapset_attr_iter_new(void *unused) { return c_new0(struct attr_iter, 1); }

void mapset_attr_iter_destroy(struct attr_iter *iter) { c_free(iter); }

/**
 * @brief Adds a map to a mapset
 *
 * @param ms The mapset to add the map to
 * @param m The map to be added
 */
int mapset_add_attr(struct mapset *ms, struct attr *attr) {
    switch (attr->type) {
        case attr_map:
            ms->attrs = attr_generic_add_attr(ms->attrs, attr);
            ms->maps = c_list_append(ms->maps, attr->u.map);
            return 1;
        default:
            return 0;
    }
}

int mapset_remove_attr(struct mapset *ms, struct attr *attr) {
    switch (attr->type) {
        case attr_map:
            ms->attrs = attr_generic_remove_attr(ms->attrs, attr);
            ms->maps = c_list_remove(ms->maps, attr->u.map);
            return 1;
        default:
            return 0;
    }
}

int mapset_get_attr(struct mapset *ms, enum attr_type type, struct attr *attr, struct attr_iter *iter) {
    struct c_list *map;
    map = ms->maps;
    attr->type = type;
    switch (type) {
        case attr_map:
            while (map) {
                if (!iter || iter->last == map->prev) {
                    attr->u.map = map->data;
                    if (iter) iter->last = map;
                    return 1;
                }
                map = map->next;
            }
            break;
        default:
            break;
    }
    return 0;
}

/**
 * @brief Destroys a mapset.
 *
 * This destroys a mapset. Please note that it does not touch the contained maps
 * in any way.
 *
 * @param ms The mapset to be destroyed
 */
void mapset_destroy(struct mapset *ms) {
    c_list_free(ms->maps, NULL);
    attr_list_free(ms->attrs);
    c_free(ms);
}

/**
 * @brief Handle for a mapset in use
 *
 * This struct is used for a mapset that is in use. With this it is possible to iterate
 * all maps in a mapset.
 */
struct mapset_handle {
    struct c_list *l; /**< Pointer to the current (next) map */
};

/**
 * @brief Returns a new handle for a mapset
 *
 * This returns a new handle for an existing mapset. The new handle points to the first
 * map in the set.
 *
 * @param ms The mapset to get a handle of
 * @return The new mapset handle
 */
struct mapset_handle *mapset_open(struct mapset *ms) {
    struct mapset_handle *ret = NULL;
    if (ms) {
        ret = c_new(struct mapset_handle, 1);
        ret->l = ms->maps;
    }

    return ret;
}

/**
 * @brief Gets the next map from a mapset handle
 *
 * The `active` argument governs whether (and how) to limit the search to active maps:
 *
 * Passing 0 causes this function to cycle through all maps, whether active or not.
 *
 * Passing a value of 2 will return only maps which have the `attr_route_active` attribute set to true.
 *
 * Passing a value of 3 will return only maps which have the `attr_search_active` attribute set to true.
 *
 * Passing any other nonzero value will return only maps which have the `attr_active` attribute set to true,
 * or not set at all.
 *
 * @param msh The mapset handle to get the next map of
 * @param active Whether to cycle only through active maps (see description)
 * @return The next map
 */
struct map *mapset_next(struct mapset_handle *msh, int active) {
    struct map *ret;
    struct attr active_attr;

    for (;;) {
        if (!msh || !msh->l) return NULL;
        ret = msh->l->data;
        msh->l = msh->l->next;
        if (!active) return ret;
        if (active == 2 && map_get_attr(ret, attr_route_active, &active_attr, NULL)) {
            if (active_attr.u.num)
                return ret;
            else
                continue;
        }
        if (active == 3 && map_get_attr(ret, attr_search_active, &active_attr, NULL)) {
            if (active_attr.u.num)
                return ret;
            else
                continue;
        }
        if (!map_get_attr(ret, attr_active, &active_attr, NULL)) return ret;
        if (active_attr.u.num) return ret;
    }
}

/**
 * @brief Gets a map from the mapset by name
 *
 * @param ms The map
 * @param map_name the map name used by the search
 * @return The next map
 */
struct map *mapset_get_map_by_name(struct mapset *ms, const char *map_name) {
    struct mapset_handle *msh;
    struct map *curr_map;
    struct attr map_attr;
    if (!ms || !map_name) {
        return NULL;
    }
    msh = mapset_open(ms);
    while ((curr_map = mapset_next(msh, 1))) {
        // get map name
        if (map_get_attr(curr_map, attr_name, &map_attr, NULL)) {
            if (!strcmp(map_attr.u.str, map_name)) {
                break;
            }
        }
    }
    mapset_close(msh);
    return curr_map;
}

/**
 * @brief Closes a mapset handle after it is no longer used
 *
 * @param msh Mapset handle to be closed
 */
void mapset_close(struct mapset_handle *msh) { c_free(msh); }

struct object_func mapset_func = {
    attr_mapset,
    (object_func_new)mapset_new,
    (object_func_get_attr)mapset_get_attr,
    (object_func_iter_new)mapset_attr_iter_new,
    (object_func_iter_destroy)mapset_attr_iter_destroy,
    (object_func_set_attr)NULL,
    (object_func_add_attr)mapset_add_attr,
    (object_func_remove_attr)mapset_remove_attr,
    (object_func_init)NULL,
    (object_func_destroy)mapset_destroy,
    (object_func_dup)mapset_dup,
    (object_func_ref)navit_object_ref,
    (object_func_unref)navit_object_unref,
};
