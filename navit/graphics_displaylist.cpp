#include "graphics_displaylist.h"
#include "core/logging.h"

#include <algorithm>

extern void *route_selection;

/**
 * @brief number of coordinates that is enough for almost every item
 */
static constexpr size_t DEFAULT_COORD_COUNT = 16384;

#pragma region Init

GraphicsDisplayList::GraphicsDisplayList(Graphics &graphics) : m_graphics(graphics) {}

/** All coordinates are converted to the projection of the view when they are loaded */
void GraphicsDisplayList::set_transform(const Transform &trans) {
    m_trans = trans;
    m_display_context.trans = &*m_trans;
    m_display_context.pro = m_trans->pro();
}

void GraphicsDisplayList::load_mapset(
    struct mapset *mapset, const Transform &trans, Layout *layout, int async, struct callback *cb, int flags) {
    const int order = trans.order();

    dbg(lvl_debug, "enter");
    if (busy) {
        if (async == 1) return;
        do_draw(1, flags);
    }
    xdisplay_free();
    dbg(lvl_debug, "order=%d", order);

    m_display_context.gra = &m_graphics;
    m_mapset = mapset;
    set_transform(trans);
    m_workload = async ? 100 : 0;
    this->cb = cb;
    seq++;
    m_order = order > 0 ? order : 0;
    busy = 1;
    m_load_timer.start();
    m_layout = layout;
    if (async) {
        if (!idle_cb) idle_cb = callback_new_3(callback_cast(GraphicsDisplayList::static_do_draw), 0, flags, this);
        idle_ev = event_add_idle(50, idle_cb);
    }
    else
        do_draw(0, flags);
}

#pragma endregion
#pragma region Types

void GraphicsDisplayList::clear_types() { m_items.clear(); }

void GraphicsDisplayList::add_type(enum item_type type) { m_items.try_emplace(type); }

std::vector<displayitem> *GraphicsDisplayList::get_items(enum item_type type) {
    const auto it = m_items.find(type);
    return it != m_items.end() ? &it->second : nullptr;
}

/**
 * @brief Set the types to the ones that are visible with the current layout and order
 */
void GraphicsDisplayList::update_types() {
    clear_types();
    for (LayoutLayer *layer : m_layout->getLayers()) {
        if (!layer->getActive()) continue;
        for (LayoutItemGraph *itemgra : layer->getItemgraphs()) {
            if (itemgra->getOrder()->getMin() > m_order || itemgra->getOrder()->getMax() < m_order) continue;
            for (item_type type : itemgra->getItemTypes()) add_type(type);
        }
    }
}

#pragma endregion
#pragma region XDisplay

/**
 * @brief Remove all items, but keep the types
 */
void GraphicsDisplayList::xdisplay_free() {
    for (auto &[type, items] : m_items) items.clear();
}

void GraphicsDisplayList::xdisplay_draw_elements(LayoutItemGraph *itemGraph, Layout *layout) {
    for (LayoutItemGraphElement *element : itemGraph->getElements()) {
        m_display_context.element = element;
        for (item_type type : itemGraph->getItemTypes()) {
            std::vector<displayitem> *items = get_items(type);
            if (!items || items->empty()) continue;
            m_display_context.type = type;
            m_graphics.displayitems_draw(*items, layout, &m_display_context);
        }
    }
}

void GraphicsDisplayList::xdisplay_draw_layer(LayoutLayer *layer, int order, Layout *layout) {
    for (LayoutItemGraph *itemGraph : layer->getItemgraphs()) {
        if (order >= itemGraph->getOrder()->getMin() && order <= itemGraph->getOrder()->getMax())
            xdisplay_draw_elements(itemGraph, layout);
    }
}

/**
 * FIXME
 * @param <>
 * @returns <>
 * @author Martin Schaller (04/2008)
 */
void GraphicsDisplayList::xdisplay_draw(Layout *layout, int order) {
    m_graphics.set_z_order(0);
    for (LayoutLayer *layer : layout->getLayers()) {
        if (layer->getActive()) {
            // TODO: fix layer references
            // if (lay->ref)
            // lay = lay->ref;
            xdisplay_draw_layer(layer, order, layout);
        }
    }
}

#pragma endregion
#pragma region Draw

void GraphicsDisplayList::static_do_draw(int cancel, int flags, void *context) {
    GraphicsDisplayList *graphics = static_cast<GraphicsDisplayList *>(context);
    if (graphics == nullptr) return;
    graphics->do_draw(cancel, flags);
}

void GraphicsDisplayList::do_draw(int cancel, int flags) {
    struct item *item;
    int workload = 0;
    enum projection pro = projection_none;

    /* grows if an item has more coordinates */
    if (m_coords.empty()) m_coords.resize(DEFAULT_COORD_COUNT);

    if (m_order != m_order_hashed || m_layout != m_layout_hashed) {
        update_types();
        m_order_hashed = m_order;
        m_layout_hashed = m_layout;
    }
    if (m_trans) pro = m_trans->pro();
    while (!cancel) {
        if (!m_mapset_handle) m_mapset_handle = mapset_open(m_mapset);
        if (!m) {
            m = mapset_next(m_mapset_handle, 1);
            if (!m) {
                mapset_close(m_mapset_handle);
                m_mapset_handle = NULL;
                break;
            }
            m_map_projection = map_projection(m);
            if (route_selection)
                m_map_selection = (map_selection *)route_selection;
            else
                m_map_selection = get_selection();
            m_map_rect = map_rect_new(m, m_map_selection);
        }
        if (m_map_rect) {
            while ((item = map_rect_get_item(m_map_rect))) {
                if (item == &busy_item) {
                    if (m_workload) return;
                    continue;
                }
                std::vector<displayitem> *items = get_items(item->type);
                if (!items) continue;

                const auto get_coords = [&] {
                    return item_coord_get_within_selection(
                        item, m_coords.data(), item->type < type_line ? 1 : m_coords.size(), m_map_selection);
                };
                int count = get_coords();
                /* abort if no coordinates within selection at all */
                if (!count) continue;
                if (count == static_cast<int>(m_coords.size())) {
                    /* There may be more, increase to required space, or double space if it isn't known */
                    item_coord_rewind(item);
                    const int coords_left = item_coords_left(item);
                    m_coords.resize(coords_left > 0 ? coords_left + 2 : m_coords.size() * 2);
                    dbg(lvl_debug, "point count overflow %d for %s " ITEM_ID_FMT ". Increase to %d", count,
                        item_to_name(item->type), ITEM_ID_ARGS(*item), (int)m_coords.size());
                    item_coord_rewind(item);
                    count = get_coords();
                    if (count <= 0) continue;
                }
                if (m_map_projection != pro) {
                    for (struct coord &c : std::span(m_coords).first(count))
                        c = to_coord(convert_projection(to_point2i(c), m_map_projection, pro));
                }

                display_add(*items, item, {m_coords.data(), static_cast<size_t>(count)});
                if (++workload == m_workload) return;
            }
            map_rect_destroy(m_map_rect);
        }
        if (!route_selection) map_selection_destroy(m_map_selection);
        m_map_rect = NULL;
        m_map_selection = NULL;
        m = NULL;
    }
    if (idle_ev) event_remove_idle(idle_ev);
    idle_ev = NULL;
    callback_destroy(idle_cb);
    idle_cb = NULL;
    busy = 0;
    if (!cancel) qCDebug(lcProfile, "loaded the map after %lld ms", m_load_timer.elapsed());
    if (!cancel && m_trans) draw(*m_trans, m_layout, flags);
    map_rect_destroy(m_map_rect);
    if (!route_selection) map_selection_destroy(m_map_selection);
    mapset_close(m_mapset_handle);
    m_map_rect = NULL;
    m_map_selection = NULL;
    m = NULL;
    m_mapset_handle = NULL;
    callback_call_1(cb, cancel);
    /* don't keep a huge buffer because of a single item */
    if (m_coords.size() > DEFAULT_COORD_COUNT) std::vector<struct coord>().swap(m_coords);
}

void GraphicsDisplayList::draw(const Transform &trans, Layout *layout, int flags) {
    const ScopedTimer timer("draw the map");
    const int order = trans.order();
    set_transform(trans);
    m_display_context.gra = &m_graphics;
    m_display_context.mindist = flags & 512 ? 15 : 2;
    // FIXME find a better place to set the background color
    m_graphics.set_layout(layout);
    m_graphics.draw_mode((flags & 8) ? draw_mode_begin_clear : draw_mode_begin, flags & 1);
    if (!(flags & 2)) {
        m_graphics.draw_background();
    }
    if (layout) {
        xdisplay_draw(layout, order > 0 ? order : 0);
    }
    if (!(flags & 4)) m_graphics.draw_mode(draw_mode_end, flags & 1);
}

void GraphicsDisplayList::draw_graphics(
    struct mapset *mapset, const Transform &trans, Layout *layout, int async, struct callback *cb, int flags) {
    load_mapset(mapset, trans, layout, async, cb, flags);
}

int GraphicsDisplayList::draw_cancel() {
    if (!busy) return 0;
    do_draw(1, 0);
    return 1;
}

#pragma endregion
#pragma region Display Add

/**
 * @brief Add the holes of a polygon to a displayitem
 *
 * @param di displayitem to add the holes to
 * @param item to extract holes from
 */
void GraphicsDisplayList::display_add_holes(displayitem &di, struct item *item) {
    struct attr attr;
    item_attr_rewind(item);
    while (item_attr_get(item, attr_poly_hole, &attr)) {
        PointList &hole = di.holes.emplace_back();
        hole.reserve(attr.u.poly_hole->coord_count);
        for (int i = 0; i < attr.u.poly_hole->coord_count; i++) hole.push_back(to_point2i(attr.u.poly_hole->coord[i]));
    }
}

/**
 * @brief Get a text attribute of an item, converted from the character set of its map
 */
static QString get_item_text(struct item *item, enum attr_type type) {
    struct attr attr;
    item_attr_rewind(item);
    if (!item_attr_get(item, type, &attr) || !attr.u.str) return {};
    if (!item->map || !map_requires_conversion(item->map)) return QString::fromUtf8(attr.u.str);
    char *text = map_convert_string(item->map, attr.u.str);
    const QString ret = QString::fromUtf8(text);
    map_convert_free(text);
    return ret;
}

void GraphicsDisplayList::display_add(
    std::vector<displayitem> &items, struct item *item, std::span<const struct coord> coords) {
    displayitem &di = items.emplace_back();
    struct attr attr;

    if (item_is_custom_poi(*item)) di.icon_src = get_item_text(item, attr_icon_src);
    di.label = get_item_text(item, attr_label);

    /* check for and remember flags (for underground drawing) */
    item_attr_rewind(item);
    if (item_attr_get(item, attr_flags, &attr)) di.flags = attr.u.num;
    display_add_holes(di, item);

    di.item = *item;
    di.coords.reserve(coords.size());
    for (const struct coord &c : coords) di.coords.push_back(to_point2i(c));
}
#pragma endregion
#pragma region Selection

struct map_selection *GraphicsDisplayList::get_selection() {
    if (!m_trans) return nullptr;
    const CoordRect area = m_trans->visibleArea();
    struct map_selection *selection = g_new0(struct map_selection, 1);
    selection->u.c_rect = convert_area(area, m_trans->pro(), m_map_projection).toMap();
    selection->order = m_order;
    selection->range = item_range_all;
    return selection;
}

#pragma endregion
#pragma region Distance

static bool within_dist_point(Point2i p0, Point2i p1, int dist) {
    if (p0.x == 32767 || p0.y == 32767 || p1.x == 32767 || p1.y == 32767) return false;
    if (p0.x == -32768 || p0.y == -32768 || p1.x == -32768 || p1.y == -32768) return false;
    return (p0.x - p1.x) * (p0.x - p1.x) + (p0.y - p1.y) * (p0.y - p1.y) <= dist * dist;
}

static bool within_dist_line(Point2i p, Point2i line_p0, Point2i line_p1, int dist) {
    if (p.x < std::min(line_p0.x, line_p1.x) - dist || p.x > std::max(line_p0.x, line_p1.x) + dist) return false;
    if (p.y < std::min(line_p0.y, line_p1.y) - dist || p.y > std::max(line_p0.y, line_p1.y) + dist) return false;

    const int vx = line_p1.x - line_p0.x;
    const int vy = line_p1.y - line_p0.y;
    const int wx = p.x - line_p0.x;
    const int wy = p.y - line_p0.y;

    const int c1 = vx * wx + vy * wy;
    if (c1 <= 0) return within_dist_point(p, line_p0, dist);
    const int c2 = vx * vx + vy * vy;
    if (c2 <= c1) return within_dist_point(p, line_p1, dist);

    return within_dist_point(p, {line_p0.x + vx * c1 / c2, line_p0.y + vy * c1 / c2}, dist);
}

static bool within_dist_polyline(Point2i p, std::span<const Point2i> line_pnt, int dist, bool close) {
    if (line_pnt.size() < 2) return false;
    for (size_t i = 0; i < line_pnt.size() - 1; i++) {
        if (within_dist_line(p, line_pnt[i], line_pnt[i + 1], dist)) return true;
    }
    return close && within_dist_line(p, line_pnt.front(), line_pnt.back(), dist);
}

static bool within_dist_polygon(Point2i p, std::span<const Point2i> poly_pnt, int dist) {
    if (poly_pnt.size() < 3) return false;
    bool inside = false;
    Point2i b = poly_pnt.back();
    for (Point2i a : poly_pnt) {
        if (((a.y <= p.y && p.y < b.y) || (b.y <= p.y && p.y < a.y)) &&
            p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
        b = a;
    }
    return inside || within_dist_polyline(p, poly_pnt, dist, true);
}

bool GraphicsDisplayList::displayitem_within_dist(const displayitem &di, Point2i p, int dist) {
    PointList pa;

    if (!m_trans) return false;
    m_trans->toScreen(m_display_context.pro, di.coords, pa);
    if (pa.empty()) return false;

    if (di.item.type < type_line) return within_dist_point(p, pa[0], dist);
    if (di.item.type < type_area) return within_dist_polyline(p, pa, dist, false);
    return within_dist_polygon(p, pa, dist);
}

#pragma endregion
#pragma region Misc

bool GraphicsDisplayList::cmp_zorder(const struct displayitem *a, const struct displayitem *b) {
    return a->z_order > b->z_order;
}

std::vector<displayitem *> GraphicsDisplayList::get_clicked_list(Point2i p, int radius) {
    std::vector<displayitem *> ret;
    for (auto &[type, items] : m_items) {
        for (displayitem &di : items) {
            if (di.z_order > 0 && displayitem_within_dist(di, p, radius)) ret.push_back(&di);
        }
    }
    std::ranges::sort(ret, cmp_zorder);
    return ret;
}

#pragma endregion
