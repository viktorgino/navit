#include "graphics_displaylist.h"
#include "core/logging.h"
#include "place_pins.h"

#include <algorithm>
#include <cmath>
#include <utility>

#pragma region Init

GraphicsDisplayList::GraphicsDisplayList(Graphics &graphics) : m_graphics(graphics) {}

/** All coordinates are converted to the projection of the view when they are loaded */
void GraphicsDisplayList::set_transform(const Transform &trans) {
    m_trans = trans;
    m_display_context.trans = &*m_trans;
    m_display_context.pro = m_trans->pro();
}

void GraphicsDisplayList::load_mapset(
    const MapCollection &mapset, const Transform &trans, Layout *layout, int async, int flags) {
    const int order = trans.order();

    qCDebug(lcGraphics, "enter");
    if (busy) {
        if (async == 1) return;
        do_draw(1, flags);
    }
    xdisplay_free();
    qCDebug(lcGraphics, "order=%d", order);

    m_display_context.gra = &m_graphics;
    m_mapset = mapset;
    set_transform(trans);
    m_workload = async ? 100 : 0;
    seq++;
    m_order = order > 0 ? order : 0;
    busy = 1;
    m_load_timer.start();
    m_layout = layout;
    if (async) {
        m_flags = flags;
        m_load_step.start(0, true);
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
    for (LayoutLayer &layer : m_layout->getLayers()) {
        if (!layer.getActive()) continue;
        for (LayoutItemGraph &itemgra : layer.getItemgraphs()) {
            if (itemgra.getOrder()->getMin() > m_order || itemgra.getOrder()->getMax() < m_order) continue;
            for (item_type type : itemgra.getItemTypes()) add_type(type);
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

void GraphicsDisplayList::xdisplay_draw_elements(LayoutItemGraph *itemGraph, Layout *layout, Items which) {
    for (const std::unique_ptr<LayoutItemGraphElement> &element : itemGraph->getElements()) {
        m_display_context.element = element.get();
        for (item_type type : itemGraph->getItemTypes()) {
            std::vector<displayitem> *items = get_items(type);
            if (!items || items->empty()) continue;
            std::span<displayitem> drawn(*items);
            if (which != Items::All) {
                /* they are sorted by this, see do_draw() */
                const auto others = std::ranges::partition_point(drawn, &displayitem::is_below);
                drawn = which == Items::Below ? std::span(drawn.begin(), others) : std::span(others, drawn.end());
                if (drawn.empty()) continue;
            }
            m_display_context.type = type;
            m_graphics.displayitems_draw(drawn, layout, &m_display_context);
        }
    }
}

/** The names are beside the pins, also if the layout draws them first or in another layer */
void GraphicsDisplayList::find_pins(std::span<LayoutItemGraph *const> visible, Layout &layout) {
    std::unordered_map<int, int> &ret = m_display_context.pin_radius;
    ret.clear();
    for (LayoutItemGraph *itemGraph : visible) {
        for (const std::unique_ptr<LayoutItemGraphElement> &element : itemGraph->getElements()) {
            if (element->getType() != LayoutElementType::Icon) continue;
            auto &icon = static_cast<LayoutIcon &>(*element);
            for (item_type type : itemGraph->getItemTypes()) {
                if (!icon.isPin(type)) continue;
                const std::vector<displayitem> *items = get_items(type);
                if (!items || items->empty()) continue;
                const PlaceIcons::Icon *place = PlaceIcons::instance().find(QString::fromLatin1(ItemType(type).name()));
                if (place) ret[type] = std::max(ret[type], PlacePin::size(layout.iconSize(icon), place->is_small) / 2);
            }
        }
    }
}

void GraphicsDisplayList::xdisplay_draw(Layout *layout, int order) {
    m_graphics.set_z_order(0);
    std::vector<LayoutItemGraph *> visible;
    std::size_t sea = 0; /* how many there are up to the last one with the sea */
    for (LayoutLayer &layer : layout->getLayers()) {
        // TODO: fix layer references
        if (!layer.getActive()) continue;
        for (LayoutItemGraph &itemGraph : layer.getItemgraphs()) {
            if (order < itemGraph.getOrder()->getMin() || order > itemGraph.getOrder()->getMax()) continue;
            visible.push_back(&itemGraph);
            if (itemGraph.getItemTypes().contains(type_poly_water_tiled)) sea = visible.size();
        }
    }
    const std::span<LayoutItemGraph *> all(visible);
    find_pins(all, *layout);
    if (m_ground.areas.empty()) sea = 0;
    /* The sea of the other maps, and what is below it, comes before the packages. It would hide their land. */
    for (LayoutItemGraph *itemGraph : all.first(sea)) xdisplay_draw_elements(itemGraph, layout, Items::Below);
    if (m_trans) {
        for (const PointList &seam : m_ground.seams) m_graphics.draw_land(*m_trans, layout, {&seam, 1});
        for (const auto &area : m_ground.areas) m_graphics.draw_land(*m_trans, layout, *area);
    }
    for (LayoutItemGraph *itemGraph : all.first(sea)) xdisplay_draw_elements(itemGraph, layout, Items::NotBelow);
    for (LayoutItemGraph *itemGraph : all.subspan(sea)) xdisplay_draw_elements(itemGraph, layout, Items::All);
}

#pragma endregion
#pragma region Draw

void GraphicsDisplayList::set_route(const std::shared_ptr<const RouteResult> &route) {
    m_route = route;
    m_route_progress = route->start();
}

void GraphicsDisplayList::set_route_progress(const RouteProgress &progress) {
    if (m_route && m_route->number == progress.route) m_route_progress = progress;
}

void GraphicsDisplayList::set_other_routes(std::vector<std::shared_ptr<const RouteResult>> routes) {
    m_other_routes = std::move(routes);
}

void GraphicsDisplayList::append_route_items() {
    if (!m_trans || !m_route || m_route_outdated) return;
    const projection dstPro = m_trans->pro();
    const auto toView = [&](Point2i p) {
        return m_route->pro == dstPro ? p : convert_projection(p, m_route->pro, dstPro);
    };
    const std::vector<PointList> geometry = m_route->geometryAhead(m_route_progress);

    if (std::vector<displayitem> *items = get_items(type_street_route)) {
        for (const PointList &poly : geometry) {
            displayitem &di = items->emplace_back();
            di.item.type = type_street_route;
            di.coords.reserve(poly.size());
            for (const Point2i &p : poly) di.coords.push_back(toView(p));
        }
        /* the last ones are drawn first, below the others */
        for (const std::shared_ptr<const RouteResult> &route : m_other_routes) {
            for (const PointList &poly : route->geometryAhead(route->forkFrom(*m_route))) {
                displayitem &di = items->emplace_back();
                di.item.type = type_street_route;
                di.muted = true;
                di.coords.reserve(poly.size());
                for (const Point2i &p : poly) di.coords.push_back(toView(p));
            }
        }
    }
    if (!geometry.empty()) {
        const enum item_type startType = m_route_progress.turnAround ? type_route_start_reverse : type_route_start;
        if (std::vector<displayitem> *items = get_items(startType)) {
            displayitem &di = items->emplace_back();
            di.item.type = startType;
            di.coords.push_back(toView(geometry.front().front()));
        }
        if (std::vector<displayitem> *items = get_items(type_route_end)) {
            displayitem &di = items->emplace_back();
            di.item.type = type_route_end;
            di.coords.push_back(toView(geometry.back().back()));
        }
    }
    if (m_route->waypoints.size() > 1) {
        if (std::vector<displayitem> *items = get_items(type_waypoint)) {
            for (std::size_t i = 0; i + 1 < m_route->waypoints.size(); ++i) {
                const RouteWaypoint &wp = m_route->waypoints[i];
                displayitem &di = items->emplace_back();
                di.item.type = type_waypoint;
                di.coords.push_back(wp.pro == dstPro ? wp.point : convert_projection(wp.point, wp.pro, dstPro));
            }
        }
    }
}

/** Begin with the first item of #m_loading */
void GraphicsDisplayList::start_reading() {
    xdisplay_free();
    const MapQuery &query = m_loading->query;
    m_ground = m_loading->ground.at(
        convert_area(*query.area, query.pro, projection_mg), query.order, std::ldexp(1., 14 - query.order));
    m_loading->cursor.emplace(m_loading->maps, query);
}

void GraphicsDisplayList::do_draw(int cancel, int flags) {
    int workload = 0;

    if (m_order != m_order_hashed || m_layout != m_layout_hashed) {
        update_types();
        m_order_hashed = m_order;
        m_layout_hashed = m_layout;
    }
    if (!cancel && !m_loading && m_trans) {
        m_loading.emplace();
        m_loading->maps = std::exchange(m_mapset, {}).maps();
        m_loading->ground = MapGround(m_loading->maps);
        m_loading->query = {
            .area = m_trans->visibleArea(),
            .pro = m_trans->pro(),
            .order = m_order,
            .merge_sea = true,
            .ground = &m_ground};
        start_reading();
    }
    while (!cancel && m_loading) {
        const MapCursor::Step step = m_loading->cursor->step();
        if (step == MapCursor::Step::End) {
            if (!m_loading->ground.isOutdated(m_ground)) break;
            /* a tile of a package was damaged, another map may have this place */
            start_reading();
            continue;
        }
        if (step == MapCursor::Step::Busy) {
            if (m_workload) return;
            continue;
        }
        MapItem &item = m_loading->cursor->item();
        std::vector<displayitem> *items = get_items(item.type());
        if (!items) continue;
        const std::span<const Point2i> coords = item.coordsInArea();
        if (coords.empty()) continue;
        display_add(*items, item, coords);
        items->back().is_below = m_ground.isBelow(item.ref().map);
        if (++workload == m_workload) return;
    }
    m_load_step.stop();
    m_loading.reset();
    m_mapset = {};
    busy = 0;
    if (cancel) return;
    append_route_items();
    if (!m_ground.areas.empty()) {
        for (auto &[type, items] : m_items) std::ranges::stable_partition(items, &displayitem::is_below);
    }
    qCDebug(lcProfile, "loaded the map after %lld ms", m_load_timer.elapsed());
    if (m_trans) draw(*m_trans, m_layout, flags);
}

void GraphicsDisplayList::draw(const Transform &trans, Layout *layout, int flags) {
    const ScopedTimer timer("draw the map");
    const int order = trans.order();
    set_transform(trans);
    m_display_context.gra = &m_graphics;
    m_display_context.mindist = flags & 512 ? 15 : 2;
    // FIXME find a better place to set the background color
    m_graphics.set_layout(layout);
    m_graphics.draw_mode((flags & 8) ? DrawMode::BeginClear : DrawMode::Begin, flags & 1);
    if (!(flags & 2)) {
        m_graphics.draw_background();
        if (layout && m_ground.has_gaps) m_graphics.draw_no_map(layout);
    }
    if (layout) {
        xdisplay_draw(layout, order > 0 ? order : 0);
    }
    if (!(flags & 4)) m_graphics.draw_mode(DrawMode::End, flags & 1);
}

int GraphicsDisplayList::draw_cancel() {
    if (!busy) return 0;
    do_draw(1, 0);
    return 1;
}

#pragma endregion
#pragma region Display Add

void GraphicsDisplayList::display_add(std::vector<displayitem> &items, MapItem &item, std::span<const Point2i> coords) {
    displayitem &di = items.emplace_back();
    di.item = item.ref();
    di.coords.assign(coords.begin(), coords.end());
    if (item.type().isCustomPoi()) di.icon_src = item.text(attr_icon_src);
    di.label = item.text(attr_label);
    di.flags = item.number(attr_flags).value_or(0);
    di.holes = item.holes();
    di.border = item.cutBorder();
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

bool GraphicsDisplayList::cmp_zorder(const displayitem *a, const displayitem *b) { return a->z_order > b->z_order; }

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
