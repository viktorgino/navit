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

#ifndef NAVIT_UTIL_H
#define NAVIT_UTIL_H

#include <ctype.h>
#include <time.h>
#ifdef _MSC_VER
#include <winsock.h>
#else
#include <sys/time.h>
#endif
#include "config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_MISMATCH 100

    /**
     * @brief Escape modes for function str_escape()
     */
    enum escape_mode {
        escape_mode_none = 0,
        escape_mode_string = 1,     /*!< Surround string by double quotes */
        escape_mode_quote = 2,      /*!< Escape double quotes and backslashes */
        escape_mode_html_amp = 4,   /*!< Use HTML-style escape sequences for ampersands */
        escape_mode_html_quote = 8, /*!< Use HTML-style escape sequences for double quotes */
        escape_mode_html_apos = 16, /*!< Use HTML-style escape sequences for single quotes (apostrophes) */
        escape_mode_html_lt = 32,   /*!< Use HTML-style escape sequences for lower than sign ('<') */
        escape_mode_html_gt = 64,   /*!< Use HTML-style escape sequences for greater than sign ('>') */
        escape_mode_html = escape_mode_html_amp | escape_mode_html_quote | escape_mode_html_apos | escape_mode_html_lt |
                           escape_mode_html_gt, /*!< Use all known HTML-style escape sequences */
    };

    /* The strings that the functions return have to be freed with g_free() */
    void strtolower(char *dest, const char *src);
    unsigned int uint_sqrt(unsigned int n);
    int navit_utf8_strcasecmp(const char *s1, const char *s2);
    char *str_escape(int mode, const char *in);
    char *strncpy_unescape(char *dest, const char *src, size_t n);
    int compare_name_systematic(const char *s1, const char *s2);
    char *g_strconcat_printf(char *buffer, const char *fmt, ...);
    void square_shape_str(char *s);

    unsigned int iso8601_to_secs(const char *iso8601);
    time_t iso8601_to_time(const char *iso8601);
    char *time_to_iso8601(time_t time);
    char *current_to_iso8601(void);

#ifdef _MSC_VER
    int gettimeofday(struct timeval *time, void *);
#endif

#ifdef __cplusplus
}
#endif

#endif
