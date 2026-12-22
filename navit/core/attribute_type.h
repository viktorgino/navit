#pragma once

#include <string_view>

/**
 * What an attribute says about an item, see attr_def.h. The numbers are part of the binfile maps, and the range that a
 * type belongs to tells how its value is stored.
 */
enum attr_type {
#define ATTR2(x, y) attr_##y = x,
#define ATTR(x) attr_##x,
/* a placeholder, so that the numbers of the types after it don't change */
#define ATTR_UNUSED ATTR_UNUSED_L(__LINE__)
#define ATTR_UNUSED_L(x) ATTR_UNUSED_WITH_LINE_NUMBER(x)
#define ATTR_UNUSED_WITH_LINE_NUMBER(x) ATTR_UNUSED_##x,
#include "attr_def.h"
#undef ATTR_UNUSED_WITH_LINE_NUMBER
#undef ATTR_UNUSED_L
#undef ATTR_UNUSED
#undef ATTR2
#undef ATTR
};

/** @return `nullptr` for an unknown type */
const char *attribute_name(enum attr_type type);
/** @return attr_none if there is no such type */
enum attr_type attribute_type_from_name(std::string_view name);

constexpr bool is_int_attribute(enum attr_type type) {
    return type >= attr_type_int_begin && type <= attr_type_int_end;
}
constexpr bool is_double_attribute(enum attr_type type) {
    return type >= attr_type_double_begin && type <= attr_type_double_end;
}
constexpr bool is_string_attribute(enum attr_type type) {
    return type >= attr_type_string_begin && type <= attr_type_string_end;
}
constexpr bool is_item_attribute(enum attr_type type) {
    return type >= attr_type_item_begin && type <= attr_type_item_end;
}
constexpr bool is_coord_geo_attribute(enum attr_type type) {
    return type >= attr_type_coord_geo_begin && type <= attr_type_coord_geo_end;
}
