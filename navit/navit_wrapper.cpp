#include "navit.h"

#include "navit_wrapper.h"

char *navit_get_user_data_directory(int create) { return Navit::get_user_data_directory(create); }
void navit_draw_async(NavitHandle navit, int async) { static_cast<Navit *>(navit)->draw_async(async); }
int navit_get_ready(NavitHandle navit) { return static_cast<Navit *>(navit)->get_ready(); }
int navit_get_attr(NavitHandle navit, enum attr_type type, struct attr *attr, struct attr_iter *iter) {
    if (!navit) return 0;
    return static_cast<Navit *>(navit)->get_attr(type, attr, iter);
}
struct attr_iter *navit_attr_iter_new() { return Navit::attr_iter_new(); }
void navit_attr_iter_destroy(struct attr_iter *iter) { Navit::attr_iter_destroy(iter); }
