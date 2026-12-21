#pragma once

#include <cstddef>
#include <string_view>

/** Memory for the C code, which frees it with g_free(). This is the only place in the utilities that knows GLib. */
char *c_string(std::string_view text);
void *c_alloc(std::size_t size);
void c_free(void *memory);
