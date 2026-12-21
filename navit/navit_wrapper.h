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

#ifndef NAVIT_NAVITWRAPPER_H
#define NAVIT_NAVITWRAPPER_H

#include "attr.h"

/*
 * The functions of Navit that the C code of the navigation and the traffic still needs. They go away together with
 * that code (Phase 6), new code uses NavitInterface.
 */

#ifdef __cplusplus
extern "C" {
#endif

    typedef void *NavitHandle;

    char *navit_get_user_data_directory(int create);
    void navit_draw_async(NavitHandle navit, int async);
    int navit_get_ready(NavitHandle navit);
    int navit_get_attr(NavitHandle navit, enum attr_type type, struct attr *attr, struct attr_iter *iter);
    struct attr_iter *navit_attr_iter_new(void);
    void navit_attr_iter_destroy(struct attr_iter *iter);
#ifdef __cplusplus
}
#endif
#endif
