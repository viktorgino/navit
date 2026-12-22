/*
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

/** @file attr.c
 * @brief Attribute handling code
 *
 * Structures and functions for working with attributes.
 *
 * @author Navit Team
 * @date 2005-2014
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "core/c_collections.h"
#include "core/c_memory.h"
#include "debug.h"
#include "item.h"
#include "coord.h"
#include "transform.h"
#include "attr.h"
#include "map.h"
#include "config.h"
#include "endianess.h"
#include "util.h"
#include "types.h"
#include "navit_object.h"

struct attr_name {
    enum attr_type attr;
    char *name;
};

/** List of attr_types with their names as strings. */
static struct attr_name attr_names[] = {
#define ATTR2(x, y) ATTR(y)
#define ATTR(x) {attr_##x, #x},

#define ATTR_UNUSED /* Unused attr_types not needed here.*/

#include "attr_def.h"

#undef ATTR_UNUSED

#undef ATTR2
#undef ATTR
};

/**
 * @brief Converts a string to an attr_type
 *
 * This function reads a string and returns the corresponding attr_type.
 *
 * @param name The attribute name
 * @return The corresponding {@code attr_type}, or {@code attr_none} if the string specifies a nonexistent or invalid
 * attribute type.
 */
enum attr_type attr_from_name(const char *name) {
    int i;

    for (i = 0; i < sizeof(attr_names) / sizeof(struct attr_name); i++) {
        if (!strcmp(attr_names[i].name, name)) return attr_names[i].attr;
    }
    return attr_none;
}

static int attr_match(enum attr_type search, enum attr_type found);

/**
 * @brief Converts an attr_type to a string
 *
 * @param attr The attribute type to be converted.
 * @return The attribute name, or NULL if an invalid value was passed as {@code attr}.
 * The calling function should create a copy of the string if it needs to alter it or relies on the
 * string being available permanently.
 */
char *attr_to_name(enum attr_type attr) {
    int i;

    for (i = 0; i < sizeof(attr_names) / sizeof(struct attr_name); i++) {
        if (attr_names[i].attr == attr) return attr_names[i].name;
    }
    return NULL;
}

/**
 * @brief Converts access flags to a human-readable string.
 *
 * @param flags The flags as a number
 * @return The flags in human-readable form
 */
static char *flags_to_text(int flags) {
    char *ret = c_strdup_printf("0x%x:", flags);
    if (flags & AF_ONEWAY) ret = g_strconcat_printf(ret, "%sAF_ONEWAY", ret ? "|" : "");
    if (flags & AF_ONEWAYREV) ret = g_strconcat_printf(ret, "%sAF_ONEWAYREV", ret ? "|" : "");
    if (flags & AF_SEGMENTED) ret = g_strconcat_printf(ret, "%sAF_SEGMENTED", ret ? "|" : "");
    if (flags & AF_ROUNDABOUT) ret = g_strconcat_printf(ret, "%sAF_ROUNDABOUT", ret ? "|" : "");
    if (flags & AF_ROUNDABOUT_VALID) ret = g_strconcat_printf(ret, "%sAF_ROUNDABOUT_VALID", ret ? "|" : "");
    if (flags & AF_ONEWAY_EXCEPTION) ret = g_strconcat_printf(ret, "%sAF_ONEWAY_EXCEPTION", ret ? "|" : "");
    if (flags & AF_SPEED_LIMIT) ret = g_strconcat_printf(ret, "%sAF_SPEED_LIMIT", ret ? "|" : "");
    if (flags & AF_RESERVED1) ret = g_strconcat_printf(ret, "%sAF_RESERVED1", ret ? "|" : "");
    if (flags & AF_SIZE_OR_WEIGHT_LIMIT) ret = g_strconcat_printf(ret, "%sAF_SIZE_OR_WEIGHT_LIMIT", ret ? "|" : "");
    if (flags & AF_THROUGH_TRAFFIC_LIMIT) ret = g_strconcat_printf(ret, "%sAF_THROUGH_TRAFFIC_LIMIT", ret ? "|" : "");
    if (flags & AF_TOLL) ret = g_strconcat_printf(ret, "%sAF_TOLL", ret ? "|" : "");
    if (flags & AF_SEASONAL) ret = g_strconcat_printf(ret, "%sAF_SEASONAL", ret ? "|" : "");
    if (flags & AF_UNPAVED) ret = g_strconcat_printf(ret, "%sAF_UNPAVED", ret ? "|" : "");
    if (flags & AF_FORD) ret = g_strconcat_printf(ret, "%sAF_FORD", ret ? "|" : "");
    if (flags & AF_UNDERGROUND) ret = g_strconcat_printf(ret, "%sAF_UNDERGROUND", ret ? "|" : "");
    if (flags & AF_DANGEROUS_GOODS) ret = g_strconcat_printf(ret, "%sAF_DANGEROUS_GOODS", ret ? "|" : "");
    if ((flags & AF_ALL) == AF_ALL) return g_strconcat_printf(ret, "%sAF_ALL", ret ? "|" : "");
    if ((flags & AF_ALL) == AF_MOTORIZED_FAST) return g_strconcat_printf(ret, "%sAF_MOTORIZED_FAST", ret ? "|" : "");
    if (flags & AF_EMERGENCY_VEHICLES) ret = g_strconcat_printf(ret, "%sAF_EMERGENCY_VEHICLES", ret ? "|" : "");
    if (flags & AF_TRANSPORT_TRUCK) ret = g_strconcat_printf(ret, "%sAF_TRANSPORT_TRUCK", ret ? "|" : "");
    if (flags & AF_DELIVERY_TRUCK) ret = g_strconcat_printf(ret, "%sAF_DELIVERY_TRUCK", ret ? "|" : "");
    if (flags & AF_PUBLIC_BUS) ret = g_strconcat_printf(ret, "%sAF_PUBLIC_BUS", ret ? "|" : "");
    if (flags & AF_TAXI) ret = g_strconcat_printf(ret, "%sAF_TAXI", ret ? "|" : "");
    if (flags & AF_HIGH_OCCUPANCY_CAR) ret = g_strconcat_printf(ret, "%sAF_HIGH_OCCUPANCY_CAR", ret ? "|" : "");
    if (flags & AF_CAR) ret = g_strconcat_printf(ret, "%sAF_CAR", ret ? "|" : "");
    if (flags & AF_MOTORCYCLE) ret = g_strconcat_printf(ret, "%sAF_MOTORCYCLE", ret ? "|" : "");
    if (flags & AF_MOPED) ret = g_strconcat_printf(ret, "%sAF_MOPED", ret ? "|" : "");
    if (flags & AF_HORSE) ret = g_strconcat_printf(ret, "%sAF_HORSE", ret ? "|" : "");
    if (flags & AF_BIKE) ret = g_strconcat_printf(ret, "%sAF_BIKE", ret ? "|" : "");
    if (flags & AF_PEDESTRIAN) ret = g_strconcat_printf(ret, "%sAF_PEDESTRIAN", ret ? "|" : "");
    return ret;
}

/**
 * @brief Converts attribute data to human-readable text
 *
 * @param attr The attribute to be formatted
 * @param sep The separator to insert between a numeric value and its unit. If NULL, nothing will be inserted.
 * @param fmt Set to {@code attr_format_with_units} if {@code attr} is of type {@code attr_destination_length}
 * or {@code attr_destination_time} or a group type which might contain attributes of those types. Ignored for
 * all other attribute types.
 * @param def_fmt Not used
 * @param map The translation map. This is only needed for string type attributes or group type
 * attributes which might contain strings. It can be NULL for other attribute types. If a string
 * type attribute is encountered and {@code map} is NULL, the string will be returned unchanged.
 *
 * @return The attribute data in human-readable form. The caller is responsible for calling {@code c_free()} on
 * the result when it is no longer needed.
 */
char *attr_to_text_ext(struct attr *attr, char *sep, enum attr_format fmt, enum attr_format def_fmt, struct map *map) {
    char *ret;
    enum attr_type type = attr->type;

    if (!sep) sep = "";

    if (type >= attr_type_item_begin && type <= attr_type_item_end) {
        struct item *item = attr->u.item;
        struct attr type, data;
        if (!item) return c_strdup("(nil)");
        if (!item->map || !map_get_attr(item->map, attr_type, &type, NULL)) type.u.str = "";
        if (!item->map || !map_get_attr(item->map, attr_data, &data, NULL)) data.u.str = "";
        return c_strdup_printf(
            "type=0x%x id=0x%x,0x%x map=%p (%s:%s)", item->type, item->id_hi, item->id_lo, item->map, type.u.str,
            data.u.str);
    }
    if (type >= attr_type_string_begin && type <= attr_type_string_end) {
        if (map) {
            char *mstr;
            if (attr->u.str) {
                mstr = map_convert_string(map, attr->u.str);
                ret = c_strdup(mstr);
                map_convert_free(mstr);
            }
            else
                ret = c_strdup("(null)");
        }
        else
            ret = c_strdup(attr->u.str);
        return ret;
    }
    if (type == attr_flags || type == attr_through_traffic_flags) return flags_to_text(attr->u.num);
    if (type == attr_destination_length) {
        if (fmt == attr_format_with_units) {
            double distance = attr->u.num;
            if (distance > 10000) return c_strdup_printf("%.0f%skm", distance / 1000, sep);
            return c_strdup_printf("%.1f%skm", distance / 1000, sep);
        }
    }
    if (type == attr_destination_time) {
        if (fmt == attr_format_with_units) {
            int seconds = (attr->u.num + 5) / 10;
            int minutes = seconds / 60;
            int hours = minutes / 60;
            int days = hours / 24;
            hours %= 24;
            minutes %= 60;
            seconds %= 60;
            if (days) return c_strdup_printf("%d:%02d:%02d:%02d", days, hours, minutes, seconds);
            if (hours) return c_strdup_printf("%02d:%02d:%02d", hours, minutes, seconds);
            return c_strdup_printf("%02d:%02d", minutes, seconds);
        }
    }
    if (type >= attr_type_int_begin && type <= attr_type_int_end) return c_strdup_printf("%ld", attr->u.num);
    /* the ones of maps are only aligned to 4 bytes, so don't use the pointers to their types */
    if (type >= attr_type_int64_begin && type <= attr_type_int64_end) {
        long long number;
        memcpy(&number, attr->u.data, sizeof(number));
        return c_strdup_printf(LONGLONG_FMT, number);
    }
    if (type >= attr_type_double_begin && type <= attr_type_double_end) {
        double number;
        memcpy(&number, attr->u.data, sizeof(number));
        return c_strdup_printf("%f", number);
    }
    if (type >= attr_type_object_begin && type <= attr_type_object_end)
        return c_strdup_printf("(object[%s])", attr_to_name(type));
    if (type >= attr_type_color_begin && type <= attr_type_color_end) {
        if (attr->u.color->a != 65535)
            return c_strdup_printf(
                "#%02x%02x%02x%02x", attr->u.color->r >> 8, attr->u.color->g >> 8, attr->u.color->b >> 8,
                attr->u.color->a >> 8);
        else
            return c_strdup_printf(
                "#%02x%02x%02x", attr->u.color->r >> 8, attr->u.color->g >> 8, attr->u.color->b >> 8);
    }
    if (type >= attr_type_coord_geo_begin && type <= attr_type_coord_geo_end)
        return c_strdup_printf("%f %f", attr->u.coord_geo->lng, attr->u.coord_geo->lat);
    if (type == attr_zipfile_ref_block) {
        int *data = attr->u.data;
        return c_strdup_printf("0x%x,0x%x,0x%x", data[0], data[1], data[2]);
    }
    if (type == attr_item_id) {
        int *data = attr->u.data;
        return c_strdup_printf("0x%x,0x%x", data[0], data[1]);
    }
    if (type == attr_item_types) {
        enum item_type *item_types = attr->u.item_types;
        char *sep = "", *ret = NULL;
        while (item_types && *item_types) {
            ret = g_strconcat_printf(ret, "%s%s", sep, item_to_name(*item_types++));
            sep = ",";
        }
        return ret;
    }
    if (type >= attr_type_group_begin && type <= attr_type_group_end) {
        int i = 0;
        char *ret = c_strdup("");
        char *sep = "";
        while (attr->u.attrs[i].type) {
            char *val = attr_to_text_ext(&attr->u.attrs[i], sep, fmt, def_fmt, map);
            ret = g_strconcat_printf(ret, "%s%s=%s", sep, attr_to_name(attr->u.attrs[i].type), val);
            c_free(val);
            sep = " ";
            i++;
        }
        return ret;
    }
    if (type >= attr_type_item_type_begin && type <= attr_type_item_type_end) {
        return c_strdup_printf("0x%ld[%s]", attr->u.num, item_to_name(attr->u.num));
    }
    if (type == attr_nav_status) {
        switch (attr->u.num) {
            case -2:
                return c_strdup("Invalid");
            case -1:
                return c_strdup("No Route");
            case 0:
                return c_strdup("No Destination");
            case 1:
                return c_strdup("Position Wait");
            case 2:
                return c_strdup("Calculating");
            case 3:
                return c_strdup("Recalculating");
            case 4:
                return c_strdup("Routing");
            default:
                return c_strdup("Unknown");
        }
    }
    if (type == attr_poly_hole) {
        return c_strdup_printf("count=%d", attr->u.poly_hole->coord_count);
    }
    return c_strdup_printf("(no text[%s])", attr_to_name(type));
}

/**
 * @brief Converts an attribute to a string that can be displayed
 *
 * This function is just a wrapper around {@code attr_to_text_ext()}.
 *
 * @param attr The attribute to convert
 * @param map The translation map, see {@code attr_to_text_ext()}
 * @param pretty Not used
 */
char *attr_to_text(struct attr *attr, struct map *map, int pretty) {
    return attr_to_text_ext(attr, NULL, attr_format_default, attr_format_default, map);
}

/**
 * @brief Searches for an attribute of a given type
 *
 * This function searches an array of pointers to attributes for a given
 * attribute type and returns the first match.
 *
 * @param attrs Points to the array of attribute pointers to be searched
 * @param attr_type The attribute type to search for. Generic types (such as
 * attr_any or attr_any_xml) are NOT supported.
 * @return Pointer to the first matching attribute, or NULL if no match was found.
 */
struct attr *attr_search(struct attr **attrs, enum attr_type attr) {
    dbg(lvl_info, "enter attrs=%p", attrs);
    while (*attrs) {
        dbg(lvl_debug, "*attrs=%p", *attrs);
        if ((*attrs)->type == attr) {
            return *attrs;
        }
        attrs++;
    }
    return NULL;
}

static int attr_match(enum attr_type search, enum attr_type found) {
    switch (search) {
        case attr_any:
            return 1;
        case attr_any_xml:
            switch (found) {
                case attr_callback:
                    return 0;
                default:
                    return 1;
            }
        default:
            return search == found;
    }
}

/**
 * @brief Generic get function
 *
 * This function searches an attribute list for an attribute of a given type and
 * stores it in the attr parameter. If no match is found in attrs and the
 * def_attrs argument is supplied, def_attrs is searched for the attribute type
 * and the first match (if any) is returned.
 * <p>
 * Searching for attr_any or attr_any_xml is supported, but def_attrs will not
 * be searched in that case.
 * <p>
 * An iterator can be specified to get multiple attributes of the same type:
 * The first call will return the first match from attr; each subsequent call
 * with the same iterator will return the next match. After obtaining the last
 * match from attr, def_attrs is searched in the same manner. If no more matching
 * attributes are found in either of them, false is returned.
 *
 * @param attrs Points to the array of attribute pointers to be searched
 * @param def_attrs Points to a list of pointers to default attributes.
 * If an attribute is not found in attrs, the function will return the first
 * match from def_attrs. This parameter may be NULL.
 * @param type The attribute type to search for
 * @param attr Points to a {@code struct attr} which will receive the attribute
 * @param iter An iterator. This parameter may be NULL.
 * @return True if a matching attribute was found, false if not.
 */
int attr_generic_get_attr(
    struct attr **attrs, struct attr **def_attrs, enum attr_type type, struct attr *attr, struct attr_iter *iter) {
    while (attrs && *attrs) {
        if (attr_match(type, (*attrs)->type)) {
            *attr = **attrs;
            if (!iter) return 1;
            if (*((void **)iter) < (void *)attrs) {
                *((void **)iter) = (void *)attrs;
                return 1;
            }
        }
        attrs++;
    }
    if (type == attr_any || type == attr_any_xml) return 0;
    while (def_attrs && *def_attrs) {
        if ((*def_attrs)->type == type) {
            *attr = **def_attrs;
            return 1;
        }
        def_attrs++;
    }
    return 0;
}

/**
 * @brief Generic set function
 *
 * This function will search the list for the first attribute of the same type
 * as the supplied new one and replace it with that. If the list does not
 * contain an attribute whose type matches that of the new one, the new
 * attribute is inserted into the list.
 *
 * @param attrs Points to the array of attribute pointers to be updated (if NULL, this function will
 * create a new list containing only the new attribute)
 * @param attr The new attribute.
 * @return Pointer to the updated attribute list
 */
struct attr **attr_generic_set_attr(struct attr **attrs, struct attr *attr) {
    struct attr **curr = attrs;
    int i, count = 0;
    dbg(lvl_debug, "enter, attrs=%p, attr=%p (%s)", attrs, attr, attr_to_name(attr->type));
    while (curr && *curr) {
        if ((*curr)->type == attr->type) {
            /* the old attribute can have the only reference to the object of the new one */
            struct attr *dup = attr_dup(attr);
            attr_free(*curr);
            *curr = dup;
            return attrs;
        }
        curr++;
        count++;
    }
    curr = c_new0(struct attr *, count + 2);
    for (i = 0; i < count; i++) curr[i] = attrs[i];
    curr[count] = attr_dup(attr);
    curr[count + 1] = NULL;
    c_free(attrs);
    return curr;
}

/**
 * @brief Generic add function
 *
 * This function will insert a new attribute into the list.
 *
 * @param attrs Points to the array of attribute pointers to be updated
 * @param attr The new attribute.
 * @return Pointer to the updated attribute list
 */
struct attr **attr_generic_add_attr(struct attr **attrs, struct attr *attr) {
    struct attr **curr = attrs;
    int i, count = 0;
    dbg(lvl_debug, "enter, attrs=%p, attr=%p (%s)", attrs, attr, attr_to_name(attr->type));
    while (curr && *curr) {
        curr++;
        count++;
    }
    curr = c_new0(struct attr *, count + 2);
    for (i = 0; i < count; i++) curr[i] = attrs[i];
    curr[count] = attr_dup(attr);
    curr[count + 1] = NULL;
    c_free(attrs);
    return curr;
}

/**
 * @brief Removes an attribute from an attribute list.
 *
 * If `attrs` contains `attr`, a new attribute list is created (which contains all attributes, except
 * for `attr`) and both `attrs` (the original attribute list) and `attr` are freed.
 *
 * If `attrs` does not contain `attr`, this function is a no-op.
 *
 * Attributes are matched based on their `type` and `u.data` members, thus `attr` can be a shallow copy
 * of the attribute, and can match multiple attributes in the list. The `attr` argument itself is not
 * changed.
 *
 * @param attrs The attribute list
 * @param attr The attribute to remove from the list
 *
 * @return The new attribute list
 */
struct attr **attr_generic_remove_attr(struct attr **attrs, struct attr *attr) {
    struct attr **curr = attrs;
    int i, j, count = 0, found = 0;
    while (curr && *curr) {
        if ((*curr)->type == attr->type && (*curr)->u.data == attr->u.data) found = 1;
        curr++;
        count++;
    }
    if (!found) return attrs;
    curr = c_new0(struct attr *, count);
    j = 0;
    for (i = 0; i < count; i++) {
        if (attrs[i]->type != attr->type || attrs[i]->u.data != attr->u.data)
            curr[j++] = attrs[i];
        else
            attr_free(attrs[i]);
    }
    curr[j] = NULL;
    c_free(attrs);
    return curr;
}

/** Whether the value is in attr->u.range, attr->u.data is no pointer then */
static int attr_type_is_range(enum attr_type type) {
    return type == attr_order || type == attr_sequence_range || type == attr_angle_range || type == attr_speed_range;
}

int attr_data_size(struct attr *attr) {
    if (attr->type == attr_none) return 0;
    if (attr->type >= attr_type_string_begin && attr->type <= attr_type_string_end)
        return attr->u.str ? strlen(attr->u.str) + 1 : 0;
    if (attr->type >= attr_type_int_begin && attr->type <= attr_type_int_end) return sizeof(attr->u.num);
    if (attr->type >= attr_type_coord_geo_begin && attr->type <= attr_type_coord_geo_end)
        return sizeof(*attr->u.coord_geo);
    if (attr->type >= attr_type_color_begin && attr->type <= attr_type_color_end) return sizeof(*attr->u.color);
    if (attr->type >= attr_type_object_begin && attr->type <= attr_type_object_end) return sizeof(void *);
    if (attr->type >= attr_type_item_begin && attr->type <= attr_type_item_end) return sizeof(struct item);
    if (attr->type >= attr_type_int64_begin && attr->type <= attr_type_int64_end) return sizeof(*attr->u.num64);
    if (attr_type_is_range(attr->type)) return sizeof(attr->u.range);
    if (attr->type >= attr_type_double_begin && attr->type <= attr_type_double_end) return sizeof(*attr->u.numd);
    if (attr->type == attr_item_types) {
        int i = 0;
        while (attr->u.item_types[i++] != type_none);
        return i * sizeof(enum item_type);
    }
    if (attr->type >= attr_type_item_type_begin && attr->type <= attr_type_item_type_end) return sizeof(enum item_type);
    if (attr->type == attr_attr_types) {
        int i = 0;
        while (attr->u.attr_types[i++] != attr_none);
        return i * sizeof(enum attr_type);
    }
    if (attr->type == attr_poly_hole) {
        return (
            sizeof(attr->u.poly_hole->coord_count) +
            (attr->u.poly_hole->coord_count * sizeof(*attr->u.poly_hole->coord)));
    }
    dbg(lvl_debug, "size for %s unknown", attr_to_name(attr->type));
    return 0;
}

void *attr_data_get(struct attr *attr) {
    if ((attr->type >= attr_type_int_begin && attr->type <= attr_type_int_end) ||
        (attr->type >= attr_type_item_type_begin && attr->type <= attr_type_item_type_end))
        return &attr->u.num;
    if (attr_type_is_range(attr->type)) return &attr->u.range;
    return attr->u.data;
}

void attr_data_set_le(struct attr *attr, void *data) {
    if ((attr->type >= attr_type_int_begin && attr->type <= attr_type_int_end) ||
        (attr->type >= attr_type_item_type_begin && attr->type <= attr_type_item_type_end))
        attr->u.num = le32_to_cpu(*((int *)data));
    else if (attr_type_is_range(attr->type)) {
        attr->u.num = le32_to_cpu(*((int *)data));
        attr->u.range.min = le16_to_cpu(attr->u.range.min);
        attr->u.range.max = le16_to_cpu(attr->u.range.max);
    }
    else
        /* Fixme: Handle long long */
        attr->u.data = data;
}

static void attr_free_content_do(struct attr *attr) {
    if (!attr) return;
    if (HAS_OBJECT_FUNC(attr->type)) {
        struct navit_object *obj = attr->u.data;
        if (obj && obj->func && obj->func->unref) obj->func->unref(obj);
    }
    if (!(attr->type >= attr_type_int_begin && attr->type <= attr_type_int_end) &&
        !(attr->type >= attr_type_object_begin && attr->type <= attr_type_object_end) && attr->type != attr_item_type &&
        !attr_type_is_range(attr->type))
        c_free(attr->u.data);
}

void attr_free_content(struct attr *attr) {
    attr_free_content_do(attr);
    memset(attr, 0, sizeof(*attr));
}

void attr_free(struct attr *attr) {
    attr_free_content_do(attr);
    c_free(attr);
}

void attr_dup_content(struct attr *src, struct attr *dst) {
    int size;
    dst->type = src->type;
    if (src->type >= attr_type_int_begin && src->type <= attr_type_int_end)
        dst->u.num = src->u.num;
    else if (src->type == attr_item_type)
        dst->u.item_type = src->u.item_type;
    else if (attr_type_is_range(src->type))
        dst->u.range = src->u.range;
    else if (src->type >= attr_type_object_begin && src->type <= attr_type_object_end) {
        if (HAS_OBJECT_FUNC(src->type)) {
            struct navit_object *obj = src->u.data;
            if (obj && obj->func && obj->func->ref) {
                dst->u.data = obj->func->ref(obj);
            }
            else
                dst->u.data = obj;
        }
        else
            dst->u.data = src->u.data;
    }
    else {
        size = attr_data_size(src);
        if (size) {
            dst->u.data = c_alloc(size);
            memcpy(dst->u.data, src->u.data, size);
        }
    }
}

struct attr *attr_dup(struct attr *attr) {
    struct attr *ret = c_new0(struct attr, 1);
    attr_dup_content(attr, ret);
    return ret;
}

/**
 * @brief Frees a list of attributes.
 *
 * This frees the pointer array as well as the attributes referenced by the pointers.
 *
 * It is safe to call this function with a NULL argument; doing so is a no-op.
 *
 * @param attrs The attribute list to free
 */
void attr_list_free(struct attr **attrs) {
    int count = 0;
    while (attrs && attrs[count]) {
        attr_free(attrs[count++]);
    }
    c_free(attrs);
}

/**
 * @brief Duplicates a list of attributes.
 *
 * This creates a deep copy, i.e. the attributes in the list are copied as well.
 *
 * It is safe to call this function with a NULL argument; in this case, NULL will be returned.
 *
 * @param attrs The attribute list to copy
 *
 * @return The copy of the attribute list
 */
struct attr **attr_list_dup(struct attr **attrs) {
    struct attr **ret;
    int i, count = 0;

    if (!attrs) return NULL;

    while (attrs[count]) count++;
    ret = c_new0(struct attr *, count + 1);
    for (i = 0; i < count; i++) ret[i] = attr_dup(attrs[i]);
    return ret;
}
