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

#include "util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <QDateTime>
#include <QString>
#include <QTimeZone>

#include "core/c_memory.h"

void strtolower(char *dest, const char *src) {
    while (*src) *dest++ = std::tolower(static_cast<unsigned char>(*src++));
    *dest = '\0';
}

unsigned int uint_sqrt(unsigned int n) { return static_cast<unsigned int>(std::sqrt(double(n))); }

/** Compare two strings, upper and lower case letters of all languages are equal */
int navit_utf8_strcasecmp(const char *s1, const char *s2) {
    /* toUpper() makes "ß" and "ss" equal */
    const auto fold = [](const char *text) { return QString::fromUtf8(text).toUpper().toCaseFolded(); };
    return fold(s1).compare(fold(s2));
}

/**
 * @brief Escape special characters from a string
 *
 * @param mode The escape mode that needs to be enabled (see enum escape_mode)
 * @param in The string to escape
 *
 * @return The escaped string
 *
 * @note In html escape mode (escape_mode_html), we will only process HTML escape sequence, and string quoting, but we
 * won't escape backslashes or double quotes
 * @warning The returned string has been allocated and c_free() must thus be called on this string
 */
char *str_escape(int mode, const char *in) {
    std::string out;
    /* In string quoting mode (escape_mode_string), add double quotes to both ends */
    if (mode & escape_mode_string) out += '"';
    for (; *in; in++) {
        if (mode & escape_mode_html) { /* Only process HTML escape sequences, not backslashes */
            if (*in == '"' && (mode & escape_mode_html_quote))
                out += "&quot;";
            else if (*in == '\'' && (mode & escape_mode_html_apos))
                out += "&apos;";
            else if (*in == '&' && (mode & escape_mode_html_amp))
                out += "&amp;";
            else if (*in == '<' && (mode & escape_mode_html_lt))
                out += "&lt;";
            else if (*in == '>' && (mode & escape_mode_html_gt))
                out += "&gt;";
            else
                out += *in;
        }
        else {
            if ((*in == '"' || *in == '\\') && (mode & (escape_mode_string | escape_mode_quote))) out += '\\';
            out += *in;
        }
    }
    if (mode & escape_mode_string) out += '"';
    return c_string(out);
}

/**
 * @brief Copy a string from @p src to @p dest, unescaping characters
 *
 * @note Escaped characters are "\\\\" (double backslash) resulting in '\\' (single backslash)
 *       and "\\\"" (backslash followed by double quote), resulting in '"' (double quote)
 *       but we will escape any other character, for example "\\ " will result in ' ' (space)
 *       This is the reverse of function str_escape, except that we assume (and only support) unescaping mode
 * escape_mode_quote here
 *
 * @param[out] dest The location where to store the unescaped string
 * @param[in] src The source string to copy (and to unescape)
 * @param n The maximum amount of bytes copied into dest. Warning: If there is no null byte among the n bytes written to
 * dest, the string placed in dest will not be null-terminated.
 *
 * @return A pointer to the destination string @p dest
 */
char *strncpy_unescape(char *dest, const char *src, size_t n) {
    size_t length = 0;
    for (; length < n && *src; src++) {
        if (*src == '\\') src++;
        dest[length] = *src;
        /* A backslash at the end isn't really sane, but we will silently accept this case */
        if (!*src) return dest;
        length++;
    }
    if (length < n) dest[length] = '\0'; /* Add a trailing '\0' if any room is remaining */
    return dest;
}

namespace {

/** A part of the name of a road, either a number or lower case text */
using NamePart = std::variant<int, std::string>;

/**
 * @brief Break a name down into numbers and text
 *
 * Whitespace and separators are discarded unless they are surrounded by text, in which case the whole unit is treated
 * as one text.
 */
std::vector<NamePart> split_name(std::string_view name) {
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto is_space = [](char c) { return static_cast<unsigned char>(c) <= 0x20; };
    const auto is_separator = [&](char c) { return is_space(c) || c == ',' || c == '-' || c == '.' || c == '/'; };
    std::vector<NamePart> parts;
    while (!name.empty()) {
        size_t length = 0;
        if (is_digit(name.front())) {
            while (length < name.size() && is_digit(name[length])) length++;
            parts.emplace_back(std::atoi(std::string(name.substr(0, length)).c_str()));
        }
        else {
            while (length < name.size() && !is_digit(name[length])) length++;
            std::string_view text = name.substr(0, length);
            /* separators after a number, or without anything else */
            if (!parts.empty() || std::all_of(text.begin(), text.end(), is_separator))
                while (!text.empty() && is_separator(text.front())) text.remove_prefix(1);
            if (length < name.size()) /* and the ones before a number */
                while (!text.empty() && is_separator(text.back())) text.remove_suffix(1);
            while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
            while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
            if (!text.empty()) {
                std::string lower(text);
                for (char &c : lower) c = std::tolower(static_cast<unsigned char>(c));
                parts.emplace_back(std::move(lower));
            }
        }
        name.remove_prefix(length);
    }
    return parts;
}

std::vector<std::string_view> split_list(std::string_view names) {
    std::vector<std::string_view> ret;
    while (!names.empty()) {
        const std::string_view name = names.substr(0, names.find(';'));
        if (!name.empty()) ret.push_back(name);
        names.remove_prefix(std::min(name.size() + 1, names.size()));
    }
    return ret;
}

int compare_names(std::string_view name1, std::string_view name2) {
    const std::vector<NamePart> parts1 = split_name(name1), parts2 = split_name(name2);
    const auto count_matches = [](const std::vector<NamePart> &parts, const std::vector<NamePart> &others) {
        return std::count_if(parts.begin(), parts.end(), [&](const NamePart &part) {
            return std::find(others.begin(), others.end(), part) != others.end();
        });
    };
    const int elements = parts1.size() + parts2.size();
    if (!elements) return 0;
    const int matches = count_matches(parts1, parts2) + count_matches(parts2, parts1);
    return (elements - matches) * MAX_MISMATCH / elements;
}

/** Get the numbers of a time like "2024-06-20T03:43:10" or "2024-06-20T03:43:10+02:00" */
QDateTime parse_time(const char *text) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, length = 0;
    if (!text || std::sscanf(text, "%d-%d-%dT%d:%d:%d%n", &year, &month, &day, &hour, &minute, &second, &length) < 6)
        return {};
    const QDateTime time(QDate(year, month, day), QTime(hour, minute, std::min(second, 59)), QTimeZone::UTC);
    const char *zone = text + length;
    while (*zone == '.' || (*zone >= '0' && *zone <= '9')) zone++; /* fractions of a second */
    if (*zone != '+' && *zone != '-') return time;
    int offset_hour = 0, offset_minute = 0;
    if (std::sscanf(zone + 1, "%2d:%2d", &offset_hour, &offset_minute) < 2)
        std::sscanf(zone + 1, "%2d%2d", &offset_hour, &offset_minute);
    const int offset = (offset_hour * 60 + offset_minute) * 60;
    return time.addSecs(*zone == '+' ? -offset : offset);
}

}  // namespace

/**
 * @brief Compares two name_systematic strings.
 *
 * A name_systematic string is typically used for road reference numbers (A 4, I-51, SP526). This
 * function performs a fuzzy comparison: Each string is broken down into numeric and non-numeric parts.
 * Then both strings are compared part by part. The following rules apply:
 *
 * \li Semicolons denote sequences of strings, and the best match between any pair of strings from `s1` and `s2` is
 * returned.
 * \li Whitespace bordering on a number is discarded.
 * \li Whitespace surrounded by string characters is treated as one string with the surrounding characters.
 * \li If one string has more parts than the other, the shorter string is padded with null parts.
 * \li null equals null.
 * \li null does not equal non-null.
 * \li Numeric parts are compared as integers, hence `'042'` equals `'42'`.
 * \li Comparison of string parts is case-insensitive.
 *
 * Partial matches are currently determined by determining each part of one string with each part of the other. Each
 * part of one string that is matched by at least one part of the other increases the score. Order is currently not
 * taken into account, i.e. `'42A'` and `'A-42A'` are both considered full (not partial) matches for `'A42'`. Future
 * versions may change this.
 *
 * @param s1 The first string
 * @param s2 The second string
 *
 * @return 0 if both strings match, nonzero if they do not. `MAX_MISMATCH` indicates a complete mismatch; values in
 * between indicate partial matches (lower values correspond to better matches).
 */
int compare_name_systematic(const char *s1, const char *s2) {
    const std::string_view names1 = s1 ? s1 : "", names2 = s2 ? s2 : "";
    if (names1.empty() || names2.empty()) return names1.empty() && names2.empty() ? 0 : MAX_MISMATCH;
    int ret = MAX_MISMATCH;
    for (const std::string_view name1 : split_list(names1))
        for (const std::string_view name2 : split_list(names2)) ret = std::min(ret, compare_names(name1, name2));
    return ret;
}

/**
 * @brief Appends a formatted string and appends it to an existing one.
 *
 * Usage is similar to the familiar C functions that take a format string and a variable argument list.
 *
 * Return value is a concatenation of `buffer` (unless it is nullptr) and `fmt`, with the remaining arguments
 * inserted into `fmt`.
 *
 * @param buffer An existing string, can be null and will be freed by this function
 * @param fmt A format string (will not be altered)
 *
 * @return A newly allocated string, see description. The caller is responsible for freeing the returned string.
 */
char *g_strconcat_printf(char *buffer, const char *fmt, ...) {
    va_list arguments, copy;
    va_start(arguments, fmt);
    va_copy(copy, arguments);
    std::string text(std::max(std::vsnprintf(nullptr, 0, fmt, copy), 0), '\0');
    va_end(copy);
    std::vsnprintf(text.data(), text.size() + 1, fmt, arguments);
    va_end(arguments);
    if (buffer) text.insert(0, buffer);
    c_free(buffer);
    return c_string(text);
}

/**
 * @brief Optimizes the format of a string, replacing spaces by line breaks so that when displayed, the result text zone
 * is roughly as wide as high
 *
 * @param[in,out] s The string to process (will be modified by this function, but length will be unchanged)
 */
void square_shape_str(char *s) {
    char *c;
    char *last_break;
    unsigned int max_cols = 0;
    unsigned int cur_cols = 0;
    unsigned int max_rows = 0;
    unsigned int surface;
    unsigned int target_cols;

    if (!s) return;
    for (c = s; *c != '\0'; c++) {
        if (*c == ' ') {
            if (max_cols < cur_cols) max_cols = cur_cols;
            cur_cols = 0;
            max_rows++;
        }
        else
            cur_cols++;
    }
    if (max_cols < cur_cols) max_cols = cur_cols;
    if (cur_cols) /* If last line does not end with CR, add it to line numbers anyway */
        max_rows++;
    /* Give twice more room for rows (hence the factor 2 below)
     * This will render as a rectangular shape, taking more horizontal space than vertical */
    surface = max_rows * 2 * max_cols;
    target_cols = uint_sqrt(surface);

    if (target_cols < max_cols) target_cols = max_cols;

    target_cols = target_cols + target_cols / 10; /* Allow 10% extra on columns */

    cur_cols = 0;
    last_break = nullptr;
    for (c = s; *c != '\0'; c++) {
        if (*c == ' ') {
            if (cur_cols >= target_cols) { /* This line is too long, break at the previous non alnum character */
                if (last_break) {
                    *last_break = '\n'; /* Replace the previous non alnum character with a line break, this creates a
                                           new line and prevents the previous line from being too long */
                    cur_cols = c - last_break;
                }
            }
            last_break = c; /* Record this position as a candidate to insert a line break */
        }
        cur_cols++;
    }
    if (cur_cols >= target_cols && last_break) {
        *last_break = '\n'; /* Replace the previous non alnum character with a line break, this creates a new line and
                               prevents the previous line from being too long */
    }
}

#ifdef _MSC_VER
#include <windows.h>

/** Only useful for measuring time spans */
int gettimeofday(struct timeval *time, void *) {
    const unsigned long long milliseconds = GetTickCount64();
    time->tv_sec = long(milliseconds / 1000);
    time->tv_usec = long(milliseconds % 1000 * 1000);
    return 0;
}
#endif

/** @return The number of seconds since 1970-01-01, 0:00 UTC. 0 if the time isn't valid */
unsigned int iso8601_to_secs(const char *iso8601) { return static_cast<unsigned int>(iso8601_to_time(iso8601)); }

/** @return The number of seconds since 1970-01-01, 0:00 UTC. 0 if the time isn't valid */
time_t iso8601_to_time(const char *iso8601) {
    const QDateTime time = parse_time(iso8601);
    return time.isValid() ? time.toSecsSinceEpoch() : 0;
}

/** @return The time in UTC, like "2024-06-20T03:43:10Z". It has to be freed with c_free() */
char *time_to_iso8601(time_t time) {
    const QDateTime date_time = QDateTime::fromSecsSinceEpoch(time, QTimeZone::UTC);
    return date_time.isValid() ? c_string(date_time.toString(Qt::ISODate).toStdString()) : nullptr;
}

/** @return The current time, see time_to_iso8601() */
char *current_to_iso8601(void) { return time_to_iso8601(std::time(nullptr)); }
