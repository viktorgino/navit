/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2009 Navit Team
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

#include "navit_object.h"

#include "debug.h"

struct navit_object *navit_object_ref(struct navit_object *obj) {
    obj->refcount++;
    dbg(lvl_debug, "refcount %s %p %d", attr_to_name(obj->func->type), obj, obj->refcount);
    return obj;
}

void *navit_object_unref(struct navit_object *obj) {
    if (obj) {
        obj->refcount--;
        dbg(lvl_debug, "refcount %s %p %d", attr_to_name(obj->func->type), obj, obj->refcount);
        if (obj->refcount <= 0 && obj->func && obj->func->destroy) obj->func->destroy(obj);
    }
    return NULL;
}
