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

#ifndef NAVIT_COORD_H
#define NAVIT_COORD_H

#ifdef __cplusplus
extern "C" {
#endif
#include <stdio.h>
#include "config.h"
#include "projection.h"

#define coord_is_equal(a, b) ((a).x == (b).x && (a).y == (b).y)

    /*! A integer mercator coordinate */
    struct coord {
        int x; /*!< X-Value */
        int y; /*!< Y-Value */
    };

    /**
     * @brief An integer mercator coordinate packed with a text label
     *
     * This structure holds information about an item (coordinates & label) on a map. This can be
     * used in a list as group of points to display as search results on a map.
     * It is used to structure input data for function navit_populate_search_results_map()
     */
    struct lcoord {
        struct coord c; /*!< The coordinates for this item */
        char *label;    /*!< A label to associate to this item */
    };

    /*! A integer mercator coordinate carrying its projection */
    struct pcoord {
        enum projection pro;
        int x; /*!< X-Value */
        int y; /*!< Y-Value */
    };

    struct coord_rect {
        struct coord lu;
        struct coord rl;
    };

    typedef double navit_float;

    //! A double mercator coordinate
    struct coord_d {
        double x; /*!< X-Value */
        double y; /*!< Y-Value */
    };

    //! A WGS84 coordinate
    struct coord_geo {
        navit_float lng; /*!< Longitude */
        navit_float lat; /*!< Latitude */
    };

    //! A cartesian coordinate
    struct coord_geo_cart {
        navit_float x; /*!< X-Value */
        navit_float y; /*!< Y-Value */
        navit_float z; /*!< Z-Value */
    };

    /**
     * An enumeration of formats for printing geographic coordinates in.
     *
     */
    enum coord_format {
        /**
         * Degrees with absolute decimal places (positive or negative)
         * ie -20.500000 -110.500000
         */
        DEGREES_DECIMAL_ABSOLUTE,

        /**
         * Degrees with decimal places (positive with heading)
         * ie 20.500000°N 110.500000°E
         */
        DEGREES_DECIMAL,

        /**
         * Degrees and minutes.
         * ie 20°30.0000' N 110°30.0000' E
         */
        DEGREES_MINUTES,

        /**
         * Degrees, minutes and seconds.
         * ie 20°30'30.00" N 110°30'30.00" E
         */
        DEGREES_MINUTES_SECONDS,

        /**
         * Degrees, minutes and seconds, brief
         * ie 20°30'30"N 110°30'30"E
         */
        DEGREES_MINUTES_SECONDS_BRIEF
    };

    struct attr;

    struct coord *coord_get(unsigned char **p);
    struct coord *coord_new_from_attrs(struct attr *parent, struct attr **attrs);
    int coord_equal(const void *a, const void *b);

    /**
     * @brief Read a coordinate at the beginning of a text, see parse_coordinate() for the formats
     *
     * @return The length of the coordinate, or 0 if there is none. The result isn't changed then.
     */
    int coord_parse(const char *text, enum projection pro, struct coord *result);
    void coord_print(enum projection pro, struct coord *c, FILE *out);
    int coord_rect_overlap(struct coord_rect *r1, struct coord_rect *r2);
    int coord_rect_contains(struct coord_rect *r, struct coord *c);
    void coord_rect_extend(struct coord_rect *r, struct coord *c);
#ifdef __cplusplus
}
#endif
#endif
