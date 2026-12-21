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

#ifndef NAVIT_DEBUG_H
#define NAVIT_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

    /** Possible debug levels (inspired by SLF4J). */
    typedef enum {
        /** Internal use only, do not use for logging. */
        lvl_unset = -1,
        /** Error: something did not work. */
        lvl_error,
        /** Warning: something may not have worked. */
        lvl_warning,
        /** Informational message. Should make sense to non-programmers. */
        lvl_info,
        /** Debug output: (almost) anything goes. */
        lvl_debug
    } dbg_level;

    /** The most detailed level that is enabled for any of the categories. Can only be read. */
    extern dbg_level max_debug_level;

/**
 * Log a message. This is the interface for C, use qCDebug() and the categories in core/logging.h for C++.
 *
 * The category depends on the source file.
 */
#define dbg(level, ...)                                                                                   \
    do {                                                                                                  \
        if (max_debug_level >= (level)) debug_printf((level), __FILE__, __LINE__, __func__, __VA_ARGS__); \
    } while (0)

/** Stop the program if something isn't true. The expression is always evaluated. */
#define dbg_assert(expr) ((expr) ? (void)0 : debug_assert_fail(__FILE__, __LINE__, __func__, #expr))

#if defined(__MINGW_PRINTF_FORMAT)
#define DEBUG_FORMAT(text, args) __attribute__((format(__MINGW_PRINTF_FORMAT, text, args)))
#elif defined(__GNUC__)
#define DEBUG_FORMAT(text, args) __attribute__((format(printf, text, args)))
#else
#define DEBUG_FORMAT(text, args)
#endif

    void debug_vprintf(
        dbg_level level, const char *file, int line, const char *function, const char *format, va_list args);
    void debug_printf(dbg_level level, const char *file, int line, const char *function, const char *format, ...)
        DEBUG_FORMAT(5, 6);
    void debug_assert_fail(const char *file, int line, const char *function, const char *expression);

#ifdef __cplusplus
}
#endif

#endif
