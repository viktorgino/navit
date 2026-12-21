#include "core/c_memory.h"

#include <cstring>

#include <glib.h>

char *c_string(std::string_view text) {
    char *ret = static_cast<char *>(g_malloc(text.size() + 1));
    std::memcpy(ret, text.data(), text.size());
    ret[text.size()] = '\0';
    return ret;
}

void *c_alloc(std::size_t size) { return g_malloc(size); }

void c_free(void *memory) { g_free(memory); }
