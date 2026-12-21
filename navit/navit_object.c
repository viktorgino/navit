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

#include "core/c_memory.h"

#include "navit_object.h"

#include "callback.h"
#include "debug.h"

struct navit_object *navit_object_new(struct attr **attrs, struct object_func *func, int size) {
    struct navit_object *ret = c_alloc0(size);
    ret->func = func;
    ret->attrs = attr_list_dup(attrs);
    navit_object_ref(ret);
    return ret;
}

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

struct attr_iter {
    void *last;
};

struct attr_iter *navit_object_attr_iter_new(void *unused) { return c_new0(struct attr_iter, 1); }

void navit_object_attr_iter_destroy(struct attr_iter *iter) { c_free(iter); }

/**
 * @brief Generic get function
 *
 * This function searches an attribute list for an attribute of a given type and stores it in the {@code attr}
 * parameter. Internally it calls
 * {@link attr_generic_get_attr(struct attr **, struct attr **, enum attr_type, struct attr *, struct attr_iter *)}
 * to retrieve the attribute; see its documentation for details.
 * <p>
 * Searching for attr_any or attr_any_xml is supported.
 * <p>
 * An iterator can be specified to get multiple attributes of the same type:
 * The first call will return the first match; each subsequent call
 * with the same iterator will return the next match. If no more matching
 * attributes are found in either of them, false is returned.
 *
 * @param obj The object to return an attribute for. This can be any Navit object type, but the parameter should
 * be cast to {@code struct navit_object *} to avoid compiler warnings.
 * @param type The attribute type to search for. Searching for {@code attr_any} or {@code attr_any_xml} is
 * possible.
 * @param attr Points to a {@code struct attr} which will receive the attribute
 * @param iter An iterator to receive multiple attributes of the same type with subsequent calls. If {@code NULL},
 * the first matching attribute will be retrieved.
 *
 * @return True if a matching attribute was found, false if not.
 */
int navit_object_get_attr(struct navit_object *obj, enum attr_type type, struct attr *attr, struct attr_iter *iter) {
    return attr_generic_get_attr(obj->attrs, NULL, type, attr, iter);
}

void navit_object_callbacks(struct navit_object *obj, struct attr *attr) {
    if (obj->attrs && obj->attrs[0] && obj->attrs[0]->type == attr_callback_list)
        callback_list_call_attr_2(obj->attrs[0]->u.callback_list, attr->type, attr->u.data, 0);
}

int navit_object_set_attr(struct navit_object *obj, struct attr *attr) {
    dbg(lvl_debug, "enter, obj=%p, attr=%p (%s)", obj, attr, attr_to_name(attr->type));
    obj->attrs = attr_generic_set_attr(obj->attrs, attr);
    navit_object_callbacks(obj, attr);
    return 1;
}

int navit_object_add_attr(struct navit_object *obj, struct attr *attr) {
    dbg(lvl_debug, "enter, obj=%p, attr=%p (%s)", obj, attr, attr_to_name(attr->type));
    if (attr->type == attr_callback) {
        struct callback_list *cbl;
        if (obj->attrs && obj->attrs[0] && obj->attrs[0]->type == attr_callback_list)
            cbl = obj->attrs[0]->u.callback_list;
        else {
            struct attr attr;
            cbl = callback_list_new();
            attr.type = attr_callback_list;
            attr.u.callback_list = cbl;
            obj->attrs = attr_generic_prepend_attr(obj->attrs, &attr);
        }
        callback_list_add(cbl, attr->u.callback);
        return 1;
    }
    obj->attrs = attr_generic_add_attr(obj->attrs, attr);
    if (obj->attrs && obj->attrs[0] && obj->attrs[0]->type == attr_callback_list)
        callback_list_call_attr_2(obj->attrs[0]->u.callback_list, attr->type, attr->u.data, 1);
    return 1;
}

int navit_object_remove_attr(struct navit_object *obj, struct attr *attr) {
    if (attr->type == attr_callback) {
        if (obj->attrs && obj->attrs[0] && obj->attrs[0]->type == attr_callback_list) {
            callback_list_remove(obj->attrs[0]->u.callback_list, attr->u.callback);
            return 1;
        }
        else
            return 0;
    }
    obj->attrs = attr_generic_remove_attr(obj->attrs, attr);
    if (obj->attrs && obj->attrs[0] && obj->attrs[0]->type == attr_callback_list)
        callback_list_call_attr_2(obj->attrs[0]->u.callback_list, attr->type, attr->u.data, -1);
    return 1;
}

void navit_object_destroy(struct navit_object *obj) {
    attr_list_free(obj->attrs);
    c_free(obj);
}
