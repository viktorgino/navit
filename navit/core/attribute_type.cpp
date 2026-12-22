#include "core/attribute_type.h"

namespace {

struct AttributeName {
    enum attr_type type;
    const char *name;
};

constexpr AttributeName attribute_names[] = {
#define ATTR2(x, y) ATTR(y)
#define ATTR(x) {attr_##x, #x},
#define ATTR_UNUSED
#include "attr_def.h"
#undef ATTR_UNUSED
#undef ATTR2
#undef ATTR
};

}  // namespace

const char *attribute_name(enum attr_type type) {
    for (const AttributeName &attribute : attribute_names) {
        if (attribute.type == type) return attribute.name;
    }
    return nullptr;
}

enum attr_type attribute_type_from_name(std::string_view name) {
    for (const AttributeName &attribute : attribute_names) {
        if (name == attribute.name) return attribute.type;
    }
    return attr_none;
}
