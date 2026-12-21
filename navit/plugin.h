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

#ifndef PLUGIN_H
#define PLUGIN_H

#include <string.h>
#include <glib.h>
#include "config.h"

#include "item.h"
#include "debug.h"
#include "file.h"
#include "navit_wrapper.h"

#ifdef __cplusplus
extern "C" {
#endif

    /* What C code needs of the plugins, see core/plugin_registry.h */

    struct attr;
    struct callback_list;
    struct map_methods;
    struct map_priv;
    struct speech_methods;
    struct speech_priv;
    struct traffic_methods;
    struct traffic_priv;

    typedef struct map_priv *(*map_type_function)(
        struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);

    /** Add a type of maps that is part of the core */
    void map_type_register(const char *type, map_type_function function);

    /*
     * Create an object of the core or of a plugin. They return NULL if there is no plugin for the type, or if it can't
     * be created.
     */
    struct map_priv *map_type_new(
        const char *type, struct map_methods *meth, struct attr **attrs, struct callback_list *cbl);
    struct speech_priv *speech_type_new(
        const char *type, struct speech_methods *meth, struct attr **attrs, struct attr *parent);
    struct traffic_priv *traffic_type_new(
        const char *type, NavitHandle navit, struct traffic_methods *meth, struct attr **attrs,
        struct callback_list *cbl);

#ifdef __cplusplus
}
#endif

#endif
