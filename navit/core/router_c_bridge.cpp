#include "core/router_c_bridge.h"

#include <glib.h>

#include <cstdint>
#include <memory>
#include <vector>

extern "C" {
#include "attr.h"
#include "plugin.h"
}

namespace {

// ---- Virtual route map (read only by navigation.c)

struct RouteMapPriv {
    struct route *bridge = nullptr;
};

struct RouteMapRectPriv {
    struct route *bridge = nullptr;
    RouteResult snapshot;
    struct item item{};
    struct item streetItem{};
    int phase = 0; /**< 0 = start, 1 = segments, 2 = end, 3 = done */
    std::size_t segIdx = 0;
    std::size_t coordIdx = 0;
};

void routeMapCoordRewind(void *privData) {
    auto *mr = static_cast<RouteMapRectPriv *>(privData);
    mr->coordIdx = 0;
}

int routeMapCoordGet(void *privData, struct coord *c, int count) {
    auto *mr = static_cast<RouteMapRectPriv *>(privData);
    int out = 0;
    if (mr->item.type == type_route_start || mr->item.type == type_route_start_reverse) {
        if (mr->coordIdx == 0 && count > 0) {
            c[0] = {mr->snapshot.startPos.x, mr->snapshot.startPos.y};
            mr->coordIdx = 1;
            return 1;
        }
        return 0;
    }
    if (mr->item.type == type_route_end) {
        if (mr->coordIdx == 0 && count > 0 && !mr->snapshot.segments.empty() &&
            !mr->snapshot.segments.back().coords.empty()) {
            const Point2i p = mr->snapshot.segments.back().coords.back();
            c[0] = {p.x, p.y};
            mr->coordIdx = 1;
            return 1;
        }
        return 0;
    }
    if (mr->item.type == type_street_route && mr->segIdx < mr->snapshot.segments.size()) {
        const PointList &pts = mr->snapshot.segments[mr->segIdx].coords;
        while (mr->coordIdx < pts.size() && out < count) {
            c[out++] = {pts[mr->coordIdx].x, pts[mr->coordIdx].y};
            ++mr->coordIdx;
        }
    }
    return out;
}

void routeMapAttrRewind(void *) {}

int routeMapAttrGet(void *privData, enum attr_type type, struct attr *attr) {
    auto *mr = static_cast<RouteMapRectPriv *>(privData);
    if (mr->item.type != type_street_route || mr->segIdx >= mr->snapshot.segments.size()) return 0;
    const RouteSegment &seg = mr->snapshot.segments[mr->segIdx];
    attr->type = type;
    switch (type) {
        case attr_street_item:
            if (!seg.item.map) return 0;
            mr->streetItem = {};
            mr->streetItem.type = seg.item.type;
            mr->streetItem.id_hi = seg.item.id_hi;
            mr->streetItem.id_lo = seg.item.id_lo;
            mr->streetItem.map = seg.item.map;
            attr->u.item = &mr->streetItem;
            return 1;
        case attr_direction:
            attr->u.num = seg.direction;
            return 1;
        case attr_length:
            attr->u.num = seg.length;
            return 1;
        case attr_time:
            attr->u.num = seg.duration;
            return 1;
        case attr_flags:
            attr->u.num = seg.flags;
            return 1;
        case attr_route:
            attr->u.route = mr->bridge;
            return 1;
        default:
            return 0;
    }
}

char kCharsetUtf8[] = "utf-8";

struct item_methods kRouteMapItemMethods = {
    routeMapCoordRewind,
    routeMapCoordGet,
    routeMapAttrRewind,
    routeMapAttrGet,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

void routeMapDestroy(struct map_priv *priv) { delete reinterpret_cast<RouteMapPriv *>(priv); }

struct map_rect_priv *routeMapRectNew(struct map_priv *priv, struct map_selection *) {
    auto *mp = reinterpret_cast<RouteMapPriv *>(priv);
    auto *mr = new RouteMapRectPriv();
    mr->bridge = mp->bridge;
    if (mp->bridge && mp->bridge->router) mr->snapshot = mp->bridge->router->result();
    mr->item.meth = &kRouteMapItemMethods;
    mr->item.priv_data = mr;
    return reinterpret_cast<struct map_rect_priv *>(mr);
}

void routeMapRectDestroy(struct map_rect_priv *priv) { delete reinterpret_cast<RouteMapRectPriv *>(priv); }

struct item *routeMapGetItem(struct map_rect_priv *priv) {
    auto *mr = reinterpret_cast<RouteMapRectPriv *>(priv);
    if (mr->snapshot.segments.empty()) return nullptr;

    if (mr->phase == 0) {
        mr->phase = 1;
        mr->segIdx = 0;
        mr->coordIdx = 0;
        mr->item.type = mr->snapshot.startReverse ? type_route_start_reverse : type_route_start;
        mr->item.id_hi = 0;
        mr->item.id_lo = 1;
        return &mr->item;
    }
    if (mr->phase == 1) {
        if (mr->segIdx < mr->snapshot.segments.size()) {
            mr->item.type = type_street_route;
            mr->item.id_hi = 1;
            mr->item.id_lo = static_cast<int>(mr->segIdx + 1);
            mr->coordIdx = 0;
            // Advance segIdx on next call — store current index via phase/segIdx
            // Wait: routeMapAttrGet and routeMapCoordGet read mr->segIdx, so advance on entry next time!
            mr->phase = 2;
            return &mr->item;
        }
        mr->phase = 3;
    }
    if (mr->phase == 2) {
        ++mr->segIdx;
        if (mr->segIdx < mr->snapshot.segments.size()) {
            mr->item.type = type_street_route;
            mr->item.id_hi = 1;
            mr->item.id_lo = static_cast<int>(mr->segIdx + 1);
            mr->coordIdx = 0;
            return &mr->item;
        }
        mr->phase = 3;
    }
    if (mr->phase == 3) {
        mr->phase = 4;
        mr->coordIdx = 0;
        mr->item.type = type_route_end;
        mr->item.id_hi = 2;
        mr->item.id_lo = 1;
        return &mr->item;
    }
    return nullptr;
}

struct map_methods kRouteMapMethods = {
    projection_mg,   kCharsetUtf8, routeMapDestroy, routeMapRectNew, routeMapRectDestroy,
    routeMapGetItem, nullptr,      nullptr,         nullptr,         nullptr,
    nullptr,         nullptr,      nullptr,
};

struct map_priv *routeMapNew(struct map_methods *meth, struct attr **attrs, struct callback_list *) {
    struct attr *routeAttr = attr_search(attrs, attr_route);
    if (!routeAttr) return nullptr;
    auto *ret = new RouteMapPriv();
    ret->bridge = routeAttr->u.route;
    *meth = kRouteMapMethods;
    return reinterpret_cast<struct map_priv *>(ret);
}

// ---- Virtual route graph map (read only by navigation.c's navigation_itm_ways_update)

struct GraphMapPriv {
    struct route *bridge = nullptr;
};

struct GraphMapRectPriv {
    std::shared_ptr<const RouteGraph> graph;
    struct item item{};
    struct item streetItem{};
    bool validNode = false;
    uint32_t nodeIdx = 0;
    uint32_t edgeCursor = 0;
    uint32_t edgeEnd = 0;
    bool emittedPoint = false;
    int currentDir = 1;
    int coordIdx = 0;
};

void graphMapCoordRewind(void *privData) {
    auto *mr = static_cast<GraphMapRectPriv *>(privData);
    mr->coordIdx = 0;
}

int graphMapCoordGet(void *privData, struct coord *c, int count) {
    auto *mr = static_cast<GraphMapRectPriv *>(privData);
    if (!mr->graph || !mr->validNode || count <= 0) return 0;
    if (mr->item.type == type_rg_point) {
        if (mr->coordIdx == 0) {
            const Point2i p = mr->graph->nodes[mr->nodeIdx];
            c[0] = {p.x, p.y};
            mr->coordIdx = 1;
            return 1;
        }
        return 0;
    }
    if (mr->item.type == type_rg_segment && mr->edgeCursor > 0) {
        const RouteGraph::HalfEdge &he = mr->graph->halfEdges[mr->edgeCursor - 1];
        const RouteGraph::EdgeData &ed = mr->graph->edges[he.edgeIdx];
        const Point2i p1 = mr->graph->nodes[ed.startNode];
        const Point2i p2 = mr->graph->nodes[ed.endNode];
        int out = 0;
        if (mr->coordIdx == 0 && out < count) {
            c[out++] = {p1.x, p1.y};
            mr->coordIdx = 1;
        }
        if (mr->coordIdx == 1 && out < count) {
            c[out++] = {p2.x, p2.y};
            mr->coordIdx = 2;
        }
        return out;
    }
    return 0;
}

void graphMapAttrRewind(void *) {}

int graphMapAttrGet(void *privData, enum attr_type type, struct attr *attr) {
    auto *mr = static_cast<GraphMapRectPriv *>(privData);
    if (!mr->graph || mr->item.type != type_rg_segment || mr->edgeCursor == 0) return 0;
    const RouteGraph::HalfEdge &he = mr->graph->halfEdges[mr->edgeCursor - 1];
    const RouteGraph::EdgeData &ed = mr->graph->edges[he.edgeIdx];
    attr->type = type;
    switch (type) {
        case attr_street_item:
            if (!ed.item.map) return 0;
            mr->streetItem = {};
            mr->streetItem.type = ed.item.type;
            mr->streetItem.id_hi = ed.item.id_hi;
            mr->streetItem.id_lo = ed.item.id_lo;
            mr->streetItem.map = ed.item.map;
            attr->u.item = &mr->streetItem;
            return 1;
        case attr_direction:
            attr->u.num = he.dir;
            return 1;
        case attr_flags:
            attr->u.num = ed.flags;
            return 1;
        default:
            return 0;
    }
}

struct item_methods kGraphMapItemMethods = {
    graphMapCoordRewind,
    graphMapCoordGet,
    graphMapAttrRewind,
    graphMapAttrGet,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

void graphMapDestroy(struct map_priv *priv) { delete reinterpret_cast<GraphMapPriv *>(priv); }

struct map_rect_priv *graphMapRectNew(struct map_priv *priv, struct map_selection *sel) {
    auto *mp = reinterpret_cast<GraphMapPriv *>(priv);
    auto *mr = new GraphMapRectPriv();
    mr->item.meth = &kGraphMapItemMethods;
    mr->item.priv_data = mr;
    if (mp->bridge && mp->bridge->router && sel) {
        mr->graph = mp->bridge->router->graph();
        if (mr->graph) {
            const Point2i query{sel->u.c_rect.lu.x, sel->u.c_rect.lu.y};
            const auto it = mr->graph->coordToNode.find(RouteGraph::packCoord(query));
            if (it != mr->graph->coordToNode.end()) {
                mr->validNode = true;
                mr->nodeIdx = it->second;
                mr->edgeCursor = mr->graph->edgeOffsets[mr->nodeIdx];
                mr->edgeEnd = mr->graph->edgeOffsets[mr->nodeIdx + 1];
            }
        }
    }
    return reinterpret_cast<struct map_rect_priv *>(mr);
}

void graphMapRectDestroy(struct map_rect_priv *priv) { delete reinterpret_cast<GraphMapRectPriv *>(priv); }

struct item *graphMapGetItem(struct map_rect_priv *priv) {
    auto *mr = reinterpret_cast<GraphMapRectPriv *>(priv);
    if (!mr->validNode || !mr->graph) return nullptr;
    if (!mr->emittedPoint) {
        mr->emittedPoint = true;
        mr->coordIdx = 0;
        mr->item.type = type_rg_point;
        mr->item.id_hi = 0;
        mr->item.id_lo = static_cast<int>(mr->nodeIdx);
        return &mr->item;
    }
    if (mr->edgeCursor < mr->edgeEnd) {
        mr->item.type = type_rg_segment;
        mr->item.id_hi = 1;
        mr->item.id_lo = static_cast<int>(mr->edgeCursor);
        mr->coordIdx = 0;
        ++mr->edgeCursor;
        return &mr->item;
    }
    return nullptr;
}

struct map_methods kGraphMapMethods = {
    projection_mg,   kCharsetUtf8, graphMapDestroy, graphMapRectNew, graphMapRectDestroy,
    graphMapGetItem, nullptr,      nullptr,         nullptr,         nullptr,
    nullptr,         nullptr,      nullptr,
};

struct map_priv *graphMapNew(struct map_methods *meth, struct attr **attrs, struct callback_list *) {
    struct attr *routeAttr = attr_search(attrs, attr_route);
    if (!routeAttr) return nullptr;
    auto *ret = new GraphMapPriv();
    ret->bridge = routeAttr->u.route;
    *meth = kGraphMapMethods;
    return reinterpret_cast<struct map_priv *>(ret);
}

}  // namespace

// ---- struct route bridge lifecycle

route::route(Router *r) : router(r), cbl(callback_list_new()) {
    if (router) {
        statusConn = QObject::connect(router, &Router::statusChanged, router, [this](RouteStatus st) {
            struct attr attr{};
            attr.type = attr_route_status;
            attr.u.num = static_cast<long>(st);
            callback_list_call_attr_2(cbl, attr_route_status, this, &attr);
        });
    }
}

route::~route() {
    QObject::disconnect(statusConn);
    if (route_map) map_destroy(route_map);
    if (graph_map) map_destroy(graph_map);
    if (cbl) callback_list_destroy(cbl);
}

// ---- C API exported in route.h

extern "C" {

    int route_has_graph(struct route *this_) { return (this_ && this_->router && this_->router->hasGraph()) ? 1 : 0; }

    const struct vehicleprofile *route_get_profile(struct route *this_) {
        return (this_ && this_->router) ? this_->router->profile() : nullptr;
    }

    enum route_path_flags route_get_flags(struct route *) { return route_path_flag_none; }

    int route_get_attr(struct route *this_, enum attr_type type, struct attr *attr, struct attr_iter *) {
        if (!this_ || !this_->router || !attr) return 0;
        attr->type = type;
        const RouteResult res = this_->router->result();
        switch (type) {
            case attr_route_status:
                attr->u.num = static_cast<long>(res.status);
                return 1;
            case attr_destination_length:
                if (res.segments.empty()) return 0;
                attr->u.num = res.totalDistance;
                return 1;
            case attr_destination_time:
                if (res.segments.empty()) return 0;
                attr->u.num = res.totalTime;
                return 1;
            default:
                return 0;
        }
    }

    int route_add_attr(struct route *this_, struct attr *attr) {
        if (!this_ || !attr) return 0;
        if (attr->type == attr_callback) {
            callback_list_add(this_->cbl, attr->u.callback);
            return 1;
        }
        return 0;
    }

    int route_remove_attr(struct route *this_, struct attr *attr) {
        if (!this_ || !attr) return 0;
        if (attr->type == attr_callback) {
            callback_list_remove(this_->cbl, attr->u.callback);
            return 1;
        }
        return 0;
    }

    struct map *route_get_map(struct route *this_) {
        if (!this_) return nullptr;
        if (!this_->route_map) {
            char typeStr[] = "route";
            char dataStr[] = "";
            char descStr[] = "Route";
            struct attr typeA{}, routeA{}, dataA{}, descA{};
            typeA.type = attr_type;
            typeA.u.str = typeStr;
            routeA.type = attr_route;
            routeA.u.route = this_;
            dataA.type = attr_data;
            dataA.u.str = dataStr;
            descA.type = attr_description;
            descA.u.str = descStr;
            struct attr *attrs[] = {&typeA, &routeA, &dataA, &descA, nullptr};
            this_->route_map = map_new(nullptr, attrs);
        }
        return this_->route_map;
    }

    struct map *route_get_graph_map(struct route *this_) {
        if (!this_) return nullptr;
        if (!this_->graph_map) {
            char typeStr[] = "route_graph";
            char dataStr[] = "";
            char descStr[] = "Route Graph";
            struct attr typeA{}, routeA{}, dataA{}, descA{};
            typeA.type = attr_type;
            typeA.u.str = typeStr;
            routeA.type = attr_route;
            routeA.u.route = this_;
            dataA.type = attr_data;
            dataA.u.str = dataStr;
            descA.type = attr_description;
            descA.u.str = descStr;
            struct attr *attrs[] = {&typeA, &routeA, &dataA, &descA, nullptr};
            this_->graph_map = map_new(nullptr, attrs);
        }
        return this_->graph_map;
    }

    struct map_selection *route_rect(int order, struct coord *c1, struct coord *c2, int rel, int abs) {
        struct map_selection *sel = g_new(struct map_selection, 1);
        if (!sel) return nullptr;
        sel->order = order;
        sel->range.min = route_item_first;
        sel->range.max = route_item_last;
        sel->u.c_rect.lu.x = c1->x <= c2->x ? c1->x : c2->x;
        sel->u.c_rect.rl.x = c1->x <= c2->x ? c2->x : c1->x;
        sel->u.c_rect.lu.y = c1->y >= c2->y ? c1->y : c2->y;
        sel->u.c_rect.rl.y = c1->y >= c2->y ? c2->y : c1->y;
        const int dx = sel->u.c_rect.rl.x - sel->u.c_rect.lu.x;
        const int dy = sel->u.c_rect.lu.y - sel->u.c_rect.rl.y;
        const int d = dx > dy ? dx : dy;
        const int m = static_cast<int>((static_cast<int64_t>(d) * rel) / 100) + abs;
        sel->u.c_rect.lu.x -= m;
        sel->u.c_rect.rl.x += m;
        sel->u.c_rect.lu.y += m;
        sel->u.c_rect.rl.y -= m;
        sel->next = nullptr;
        return sel;
    }

    void route_init(void) {
        map_type_register("route", routeMapNew);
        map_type_register("route_graph", graphMapNew);
    }

}  // extern "C"
