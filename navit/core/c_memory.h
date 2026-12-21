#pragma once

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
#include <memory>
#include <string_view>

/** A copy for the C code, which frees it with c_free() */
char *c_string(std::string_view text);

extern "C" {
#endif

    /**
     * Memory and strings of the C code. The functions that allocate never return NULL, except for NULL as text and a
     * size of 0: without memory, the program is aborted. The memory is from malloc(), so that free() can be used, too.
     */
    void *c_alloc(size_t size);
    void *c_alloc0(size_t size);
    void *c_realloc(void *memory, size_t size);
    void c_free(void *memory);

    char *c_strdup(const char *text);
#if defined(__MINGW32__)
    __attribute__((format(__MINGW_PRINTF_FORMAT, 1, 2)))
#elif defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
    char *
    c_strdup_printf(const char *format, ...);

    /** Like strcasecmp(), but doesn't depend on the language: only the case of A-Z is ignored */
    int c_strcasecmp(const char *a, const char *b);

    /** @return The text in another character set, or NULL if that isn't known or the text isn't valid */
    char *c_convert(const char *text, const char *to, const char *from);

    void c_setenv(const char *name, const char *value, int overwrite);

#ifdef __cplusplus
}

struct CFree {
    void operator()(void *memory) const { c_free(memory); }
};

/** Memory of the C code that is freed with c_free() when it isn't needed any more */
template <class T>
using CPtr = std::unique_ptr<T, CFree>;
/** A text that a function of the C code has allocated, for example with c_strdup() */
using CString = CPtr<char>;
#endif

#define c_new(type, count) ((type *)c_alloc(sizeof(type) * (count)))
#define c_new0(type, count) ((type *)c_alloc0(sizeof(type) * (count)))

/* Memory on the stack, for the functions of the C code that have a small and variable number of elements */
#if defined(_MSC_VER)
#include <malloc.h>
#define c_alloca(size) _alloca(size)
#else
#define c_alloca(size) __builtin_alloca(size)
#endif
