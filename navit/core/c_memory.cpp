#include "core/c_memory.h"

#include <QStringDecoder>
#include <QStringEncoder>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

static void *checked(void *memory, std::size_t size) {
    if (!memory && size) qFatal("Out of memory: %zu bytes", size);
    return memory;
}

char *c_string(std::string_view text) {
    char *ret = static_cast<char *>(c_alloc(text.size() + 1));
    std::memcpy(ret, text.data(), text.size());
    ret[text.size()] = '\0';
    return ret;
}

void *c_alloc(std::size_t size) { return size ? checked(std::malloc(size), size) : nullptr; }

void *c_alloc0(std::size_t size) { return size ? checked(std::calloc(1, size), size) : nullptr; }

void *c_realloc(void *memory, std::size_t size) {
    if (size) return checked(std::realloc(memory, size), size);
    std::free(memory);
    return nullptr;
}

void c_free(void *memory) { std::free(memory); }

char *c_strdup(const char *text) { return text ? c_string(text) : nullptr; }

char *c_strdup_printf(const char *format, ...) {
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    const int size = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    char *ret = nullptr;
    if (size >= 0) {
        ret = static_cast<char *>(c_alloc(std::size_t(size) + 1));
        std::vsnprintf(ret, std::size_t(size) + 1, format, args);
    }
    va_end(args);
    return ret;
}

int c_strcasecmp(const char *a, const char *b) {
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : int(c); };
    for (;; a++, b++) {
        const int difference = lower(*a) - lower(*b);
        if (difference || !*a) return difference;
    }
}

char *c_convert(const char *text, const char *to, const char *from) {
    if (!text) return nullptr;
    QStringDecoder decoder(from);
    QStringEncoder encoder(to);
    if (!decoder.isValid() || !encoder.isValid()) return nullptr;
    const QString decoded = decoder(QByteArrayView(text));
    const QByteArray encoded = encoder(decoded);
    if (decoder.hasError() || encoder.hasError()) return nullptr;
    return c_string({encoded.constData(), std::size_t(encoded.size())});
}

void c_setenv(const char *name, const char *value, int overwrite) {
    if (overwrite || !qEnvironmentVariableIsSet(name)) qputenv(name, value);
}
