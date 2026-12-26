#pragma once

#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <QElapsedTimer>
#include <QList>
#include "graphics.h"
#include "config_loader_layout.h"
#include "core/core_thread.h"
#include "core/map_ground.h"
#include "core/map_set.h"
#include "core/map_transform.h"
#include "core/route.h"

#include "coord.h"
#include "core/item_type.h"
#include "point.h"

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
     * @brief Compare displayitems based on their zorder values.
     * Use to sort less shaded items to be before more shaded ones.
     */
    static bool cmp_zorder(const displayitem *a, const displayitem *b);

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
    /** The view that is drawn, only while Graphics::predraw() is emitted or later */
    const Transform &view() const { return *m_trans; }
    void do_draw(int cancel, int flags);
    /**
     * @brief Load the items of the maps and draw them
     *
     * @param async Return right away, and load the map while there is nothing else to do
     */
    void load_mapset(const MapCollection &mapset, const Transform &trans, Layout *layout, int async, int flags);
    /** Set the route to draw directly without a virtual route map layer */
    void set_route(const std::shared_ptr<const RouteResult> &route);
    /** Only the part of the route that is ahead of the vehicle is drawn */
    void set_route_progress(const RouteProgress &progress);
    /** Routes that can be chosen instead, each one is drawn from the place where it turns off */
    void set_other_routes(std::vector<std::shared_ptr<const RouteResult>> routes);
    /** The route is for another destination until the next one is there */
    void set_route_outdated(bool outdated) { m_route_outdated = outdated; }
    void xdisplay_draw(Layout *layout, int order);
    int draw_cancel();
    void xdisplay_free();
    void display_add(std::vector<displayitem> &items, MapItem &item, std::span<const Point2i> coords);

   private:
    Graphics &m_graphics;
    int busy = 0;
    int m_workload = 0;
    QElapsedTimer m_load_timer;
    /* The layouts are not owned. They belong to Navit and its plugins, which exist longer than this. */
    Layout *m_layout = nullptr;
    Layout *m_layout_hashed = nullptr;
    std::optional<Transform> m_trans; /**< The view that the map was loaded or drawn for */
    display_context m_display_context{};
    int m_order = 0;
    int m_order_hashed = 0;
    MapCollection m_mapset; /**< Only until there is a cursor, it isn't kept open by this then */
    GroundPart m_ground;    /**< Of the view, for the cursor and to draw it */
    /** Only while the map is being loaded */
    struct Loading {
        std::vector<Map> maps;
        MapGround ground;
        MapQuery query;
        std::optional<MapCursor> cursor;
    };
    std::optional<Loading> m_loading;
    int m_flags = 0; /**< For drawing the map when it is loaded */
    CoreTimer m_load_step{[this] { do_draw(0, m_flags); }};
    unsigned int seq = 0;
    std::unordered_map<enum item_type, std::vector<displayitem>> m_items;

    // Direct route geometry overlay (rendered without a virtual map layer)
    std::shared_ptr<const RouteResult> m_route; /**< `nullptr` before the first route */
    RouteProgress m_route_progress;
    std::vector<std::shared_ptr<const RouteResult>> m_other_routes;
    bool m_route_outdated = false;

    /** Which items are drawn */
    enum class Items {
        All,
        Below,    /**< The ones of maps that are below the packages, see MapGround */
        NotBelow, /**< All others */
    };
    void set_transform(const Transform &trans);
    void find_pins(std::span<LayoutItemGraph *const> visible, Layout &layout);
    void xdisplay_draw_elements(LayoutItemGraph *itemGraph, Layout *layout, Items which);
    void update_types();
    void start_reading();
    void append_route_items();
    bool displayitem_within_dist(const displayitem &di, Point2i p, int dist);
};
