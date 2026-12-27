#include "core/route_details.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <vector>

#include "core/attribute_type.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/route_graph.h"
#include "core/street_flags.h"

namespace {

/**
 * @brief Read the names of all streets of a route
 *
 * The streets of a tile are read together, by the same reader. Otherwise the tile would have to be read and
 * uncompressed again for each of them, because the big ones with the main roads don't fit into the cache of the map.
 */
void addNames(RouteResult &route, const std::atomic<bool> *canceled) {
    std::vector<RouteSegment> &segments = route.segments;
    std::vector<std::size_t> order(segments.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::sort(order, {}, [&](std::size_t i) {
        const ItemRef &item = segments[i].item;
        return std::tuple(item.map, item.id_hi, item.id_lo);
    });

    MapId last = MapId::None;
    std::unique_ptr<ItemReader> reader;
    for (const std::size_t i : order) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return;
        const ItemRef &ref = segments[i].item;
        if (ref.map != last) {
            last = ref.map;
            const Map map = find_map(route.maps, ref.map);
            reader = map ? map.driver().read(std::nullopt) : nullptr;
        }
        if (!reader || !reader->find({ref.id_hi, ref.id_lo})) continue;
        MapItem item(*reader);
        StreetNames &names = segments[i].names;
        names.name = item.text(attr_street_name);
        names.systematic = item.text(attr_street_name_systematic);
        names.destination = item.text(attr_street_destination);
        if (names.destination.isEmpty()) {
            names.destination = item.text(
                segments[i].direction >= 0 ? attr_street_destination_forward : attr_street_destination_backward);
        }
    }

    /* A street has many segments. They share its texts, which would be a sixth of the memory of a long route. */
    for (std::size_t i = 1; i < segments.size(); ++i) {
        for (QString StreetNames::*text : {&StreetNames::name, &StreetNames::systematic, &StreetNames::destination}) {
            if (segments[i].names.*text == segments[i - 1].names.*text)
                segments[i].names.*text = segments[i - 1].names.*text;
        }
    }
}

/** The number that the map has for an exit, nothing if there is none exactly at this place */
QString exitNumber(const Map &map, enum projection pro, Point2i place) {
    MapCursor cursor({map}, {.area = CoordRect::at(place), .pro = pro});
    while (MapItem *item = cursor.next()) {
        if (item->type() == type_highway_exit && item->coords().front() == place) return item->text(attr_ref);
    }
    return {};
}

/**
 * @brief Add what is on the signs, as far as these maps have it
 *
 * That are the towns and the numbers of the exits. The numbers of the roads that a slip road leads to are in the maps
 * too, but it can't be told whether they are these or the ones of the slip road itself, so they are left out.
 */
void addSigns(RouteResult &route, const std::atomic<bool> *canceled) {
    route.signs.clear();
    const std::vector<RouteSegment> &segments = route.segments;
    for (std::size_t i = 1; i < segments.size(); ++i) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return;
        const RouteSegment &before = segments[i - 1], &segment = segments[i];
        const bool isExit = segment.item.type == type_ramp && before.item.type != type_ramp;
        const QString &places = segment.names.destination;
        if (!isExit && (places.isEmpty() || places == before.names.destination)) continue;
        Signpost sign;
        for (const QString &place : places.split(u';', Qt::SkipEmptyParts)) sign.places << place.trimmed();
        if (isExit && !segment.coords.empty()) {
            /* only here the map is read again, a long route has perhaps ten of these places */
            if (const Map map = find_map(route.maps, segment.item.map))
                sign.exit = exitNumber(map, route.pro, segment.coords.front());
        }
        if (!sign.isEmpty()) route.signs.push_back({i, std::move(sign)});
    }
}

/** The streets at a place, none if it isn't the end of a street */
std::span<const RouteGraph::HalfEdge> streetsAt(const RouteGraph &graph, Point2i place) {
    const auto node = graph.coordToNode.find(RouteGraph::packCoord(place));
    if (node == graph.coordToNode.end()) return {};
    const uint32_t begin = graph.edgeOffsets[node->second], end = graph.edgeOffsets[node->second + 1];
    return std::span(graph.halfEdges).subspan(begin, end - begin);
}

std::span<const Point2i> lineOf(const RouteGraph &graph, const RouteGraph::EdgeData &edge) {
    return std::span(graph.coordPool).subspan(edge.coordOffset, edge.coordCount);
}

bool isRoundabout(const RouteGraph::EdgeData &edge) {
    return (edge.flags & AF_ROUNDABOUT) != 0 || edge.item.type == type_roundabout;
}

/** Whether it isn't a one-way street in the other direction */
bool isDrivable(const RouteGraph::EdgeData &edge, int dir) {
    const bool onewayFwd = (edge.flags & AF_ONEWAY) != 0 && (edge.flags & AF_ONEWAYREV) == 0;
    const bool onewayRev = (edge.flags & AF_ONEWAYREV) != 0 && (edge.flags & AF_ONEWAY) == 0;
    return !(onewayFwd && dir < 0) && !(onewayRev && dir > 0);
}

std::vector<RouteBranch> branchesBetween(const RouteGraph &graph, const RouteSegment &prev, const RouteSegment &next) {
    std::vector<RouteBranch> ret;
    if (prev.coords.empty()) return ret;
    const Point2i place = prev.coords.back();
    for (const RouteGraph::HalfEdge &half : streetsAt(graph, place)) {
        const RouteGraph::EdgeData &edge = graph.edges[half.edgeIdx];
        if (edge.item == prev.item || edge.item == next.item) continue;
        const std::span<const Point2i> line = lineOf(graph, edge);
        ret.push_back(
            {.type = edge.item.type,
             .bearing = bearing(place, half.dir > 0 ? line[1] : line[line.size() - 2]),
             .isOneway = (edge.flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0,
             .isRoundabout = isRoundabout(edge),
             .isDrivable = isDrivable(edge, half.dir)});
    }
    ret.shrink_to_fit(); /* the route is kept for hours */
    return ret;
}

/**
 * @brief Add a street to a line that ends at a node, all its points in the driving direction
 *
 * @param matches Which street it is, gets the RouteGraph::EdgeData
 * @return The street, nothing if there is none
 */
std::optional<ItemRef> addStreet(const RouteGraph &graph, PointList &line, const auto &matches) {
    for (const RouteGraph::HalfEdge &half : streetsAt(graph, line.back())) {
        const RouteGraph::EdgeData &edge = graph.edges[half.edgeIdx];
        if (!isDrivable(edge, half.dir) || !matches(edge)) continue;
        const std::span<const Point2i> coords = lineOf(graph, edge);
        if (half.dir > 0)
            line.insert(line.end(), coords.begin(), coords.end());
        else
            line.insert(line.end(), coords.rbegin(), coords.rend());
        return edge.item;
    }
    return std::nullopt;
}

/** @param used The segments of the route in it */
PointList wholeRoundabout(const RouteGraph &graph, std::span<const RouteSegment> used) {
    PointList ret;
    for (const RouteSegment &segment : used.first(used.size() - 1))
        ret.insert(ret.end(), segment.coords.begin(), segment.coords.end());
    const RouteSegment &last = used.back();
    if (last.coords.empty()) return ret;
    ret.push_back(last.coords.front());
    ItemRef street = last.item;
    /* The route may end in the middle of the last street */
    if (!addStreet(graph, ret, [&](const RouteGraph::EdgeData &edge) { return edge.item == street; }))
        ret.insert(ret.end(), last.coords.begin(), last.coords.end());

    constexpr int maxStreets = 100; /* several roundabouts that are connected may never lead back to the entry */
    for (int i = 0; i < maxStreets && ret.back() != ret.front(); ++i) {
        const std::optional<ItemRef> next = addStreet(
            graph, ret, [&](const RouteGraph::EdgeData &edge) { return edge.item != street && isRoundabout(edge); });
        if (!next) break;
        street = *next;
    }
    return ret;
}

}  // namespace

void add_route_details(RouteResult &route, const RouteGraph &graph, const std::atomic<bool> *canceled) {
    addNames(route, canceled);
    addSigns(route, canceled);
    std::vector<RouteSegment> &segments = route.segments;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i)
        segments[i].branches = branchesBetween(graph, segments[i], segments[i + 1]);

    route.roundabouts.clear();
    for (std::size_t i = 1; i < segments.size(); ++i) {
        if (segments[i - 1].isRoundabout() || !segments[i].isRoundabout()) continue;
        const std::span rest = std::span<const RouteSegment>(segments).subspan(i);
        const auto exit = std::ranges::find_if_not(rest, &RouteSegment::isRoundabout);
        route.roundabouts.push_back(
            {.firstSegment = i,
             .line = wholeRoundabout(graph, rest.first(static_cast<std::size_t>(exit - rest.begin())))});
    }
}
