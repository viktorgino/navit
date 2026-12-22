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

#pragma once

#include "projection.h"

/*! A integer mercator coordinate */
struct coord {
    int x; /*!< X-Value */
    int y; /*!< Y-Value */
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

using navit_float = double;

//! A WGS84 coordinate
struct coord_geo {
    navit_float lng; /*!< Longitude */
    navit_float lat; /*!< Latitude */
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
