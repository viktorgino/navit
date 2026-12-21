#ifndef NAVIT_DISPLAYLIST_GRAPHICS_H
#define NAVIT_DISPLAYLIST_GRAPHICS_H

#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <QElapsedTimer>
#include <QList>
#include "graphics.h"
#include "config_loader_layout.h"
#include "core/map_transform.h"

#include <glib.h>

extern "C" {
#include "coord.h"
#include "item.h"
#include "point.h"
#include "transform.h"
#include "callback.h"
#include "event.h"
#include "debug.h"
#include "map.h"
#include "mapset.h"
}

class GraphicsDisplayList {
   public:
    GraphicsDisplayList(Graphics &graphics);

    /**
     * @brief Forget all item types. Only items of types that are added afterwards are loaded from the map.
     */
    void clear_types();
    void add_type(enum item_type type);

    /**
     * @brief Get the loaded items of a type
     *
     * @return The items, `nullptr` if the type isn't part of the list
     */
    std::vector<displayitem> *get_items(enum item_type type);

    /**
     * @brief Returns selection structure based on displaylist transform, projection and order.
     * Use this function to get map selection if you are going to fetch complete item data from the map based on
     * displayitem reference.
     * @param displaylist
     * @returns Pointer to selection structure
     */
    map_selection *get_selection();
    /**
     * @brief Compare displayitems based on their zorder values.
     * Use to sort less shaded items to be before more shaded ones.
     */
    static bool cmp_zorder(const struct displayitem *a, const struct displayitem *b);

    /**
     * @brief Returns list of displayitems clicked at given coordinates. The deeper item is in current layout, the
     * deeper it will be in the list.
     * @param displaylist
     * @param p clicked point
     * @param radius radius of clicked area
     * @returns The displayitems, which are valid until the map is loaded again
     */
    std::vector<displayitem *> get_clicked_list(Point2i p, int radius);
    void draw(const Transform &trans, Layout *layout, int flags);
    void do_draw(int cancel, int flags);
    void load_mapset(
        struct mapset *mapset, const Transform &trans, Layout *layout, int async, struct callback *cb, int flags);

    static void static_do_draw(int cancel, int flags, void *context);
    void draw_graphics(
        struct mapset *mapset, const Transform &trans, Layout *layout, int async, struct callback *cb, int flags);
    void xdisplay_draw(Layout *layout, int order);
    int draw_cancel();
    void xdisplay_draw_layer(LayoutLayer *layer, int order, Layout *layout);
    void xdisplay_draw_elements(LayoutItemGraph *itemGraph, Layout *layout);
    void xdisplay_free();
    void display_add(std::vector<displayitem> &items, struct item *item, std::span<const struct coord> coords);

   private:
    Graphics &m_graphics;
    int busy = 0;
    int m_workload = 0;
    QElapsedTimer m_load_timer;
    struct callback *cb = nullptr;
    Layout *m_layout = nullptr;
    Layout *m_layout_hashed = nullptr;
    std::optional<Transform> m_trans;    /**< The view that the map was loaded or drawn for */
    enum projection m_map_projection {}; /**< Projection of the map that is being loaded */
    struct display_context m_display_context{};
    int m_order = 0;
    int m_order_hashed = 0;
    struct mapset *m_mapset = nullptr;
    struct mapset_handle *m_mapset_handle = nullptr;
    struct map *m = nullptr;
    struct map_selection *m_map_selection = nullptr;
    struct map_rect *m_map_rect = nullptr;
    struct callback *idle_cb = nullptr;
    struct event_idle *idle_ev = nullptr;
    unsigned int seq = 0;
    std::unordered_map<enum item_type, std::vector<displayitem>> m_items;
    std::vector<struct coord> m_coords; /**< Buffer for the coordinates of the item that is being loaded */

    void set_transform(const Transform &trans);
    void update_types();
    bool displayitem_within_dist(const displayitem &di, Point2i p, int dist);
    void display_add_holes(displayitem &di, struct item *item);
};
#endif