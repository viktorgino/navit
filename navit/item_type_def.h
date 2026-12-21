#ifndef NAVIT_ITEM_TYPE_DEFH
#define NAVIT_ITEM_TYPE_DEFH

#ifdef __cplusplus
extern "C" {
#endif

/* The types of lines and areas don't fit into an int, which is what MSVC uses otherwise. It still does for C, where
 * they are negative: compare them with the macros of item.h there. */
#ifdef __cplusplus
    enum item_type : unsigned int {
#else
enum item_type {
#endif
#define ITEM2(x, y) type_##y = x,
#define ITEM(x) type_##x,
#include "item_def.h"
#undef ITEM2
#undef ITEM
    };

#ifdef __cplusplus
}
/* __cplusplus */
#endif

/* NAVIT_ITEM_TYPE_DEFH */
#endif
