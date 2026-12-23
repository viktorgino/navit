#include "core/route_graph.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include <QByteArray>

#include "core/attribute_type.h"
#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

/** Up to this order the maps have the main roads that aren't motorways or similar to them */
constexpr int kMainRoadsOrder = 6;
/** How much around a place belongs to it for RouteGraph::isDetailed(), in units of the map. In Europe this is more than
 * 1 km. */
constexpr int kSurroundings = 2000;

struct DepthRule {
    int order = 18;
    int value = 10000;
    bool relative = false;
};

std::vector<DepthRule> parseRouteDepth(const QByteArray &depthSpec) {
    std::vector<DepthRule> rules;
    const QList<QByteArray> parts = depthSpec.split(',');
    for (const QByteArray &part : parts) {
        const QByteArray trimmed = part.trimmed();
        const int colon = trimmed.indexOf(':');
        if (colon <= 0) continue;
        bool okOrder = false;
        const int order = trimmed.left(colon).toInt(&okOrder);
        QByteArray rhs = trimmed.mid(colon + 1);
        const bool relative = rhs.endsWith('%');
        if (relative) rhs.chop(1);
        bool okVal = false;
        const int val = rhs.toInt(&okVal);
        if (okOrder && okVal) rules.push_back({order, val, relative});
    }
    if (rules.empty()) rules.push_back({18, 10000, false});
    return rules;
}

CoordRect expandRect(CoordRect r, int margin) {
    return {r.left - margin, r.bottom - margin, r.right + margin, r.top + margin};
}

std::vector<std::pair<int, CoordRect>> computeQueryAreas(
    const std::vector<Point2i> &points, const VehicleProfile &profile, const RouteOptions &options) {
    std::vector<std::pair<int, CoordRect>> areas;
    if (points.empty()) return areas;

    CoordRect bounds = CoordRect::at(points.front());
    for (std::size_t i = 1; i < points.size(); ++i) bounds.extend(points[i]);
    const int span = std::max(bounds.width(), bounds.height());

    const int minOrder = RouteGraph::hasMoreStreets(options) ? kMainRoadsOrder : 0;
    for (DepthRule rule : parseRouteDepth(profile.route_depth)) {
        rule.order = std::max(rule.order, minOrder);
        if (rule.relative) {
            const int margin = static_cast<int>((static_cast<int64_t>(span) * rule.value) / 100);
            areas.emplace_back(rule.order, expandRect(bounds, margin));
        }
        else {
            for (const Point2i &p : points) areas.emplace_back(rule.order, expandRect(CoordRect::at(p), rule.value));
        }
    }
    return areas;
}

struct EdgeKey {
    uint32_t startNode;
    uint32_t endNode;
    const MapDriver *map;
    int idHi;
    int idLo;

    bool operator==(const EdgeKey &) const = default;
};

struct EdgeKeyHash {
    std::size_t operator()(const EdgeKey &k) const noexcept {
        std::size_t h = std::hash<uint32_t>{}(k.startNode);
        h ^= std::hash<uint32_t>{}(k.endNode) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<const void *>{}(k.map) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idHi) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<int>{}(k.idLo) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

}  // namespace

// ---- RouteRequest

std::vector<Point2i> RouteRequest::points() const {
    std::vector<Point2i> ret{start.point};
    for (const RouteWaypoint &waypoint : waypoints)
        ret.push_back(waypoint.pro == pro ? waypoint.point : convert_projection(waypoint.point, waypoint.pro, pro));
    return ret;
}

// ---- RouteGraph

bool RouteGraph::hasMoreStreets(const RouteOptions &options) {
    /* there are countries where all motorways have a toll, and the way around the water is often a main road */
    return options.avoid & (RoadKind::Motorway | RoadKind::Toll | RoadKind::Ferry);
}

bool RouteGraph::isDetailed(Point2i place) const {
    const CoordRect area = expandRect(CoordRect::at(place), kSurroundings);
    return std::ranges::any_of(detailedAreas, [&](const CoordRect &detailed) {
        return detailed.contains({area.left, area.bottom}) && detailed.contains({area.right, area.top});
    });
}

bool RouteGraph::isTurnAllowed(uint32_t prevNode, uint32_t viaNode, uint32_t nextNode) const {
    const uint32_t begin = restrictionOffsets[viaNode];
    const uint32_t end = restrictionOffsets[viaNode + 1];
    bool hasOnlyForFrom = false;
    bool matchedOnly = false;
    for (uint32_t i = begin; i < end; ++i) {
        const TurnRestriction &r = restrictions[i];
        if (r.fromNode != prevNode) continue;
        if (r.isOnly) {
            hasOnlyForFrom = true;
            if (r.toNode == nextNode) matchedOnly = true;
        }
        else if (r.toNode == nextNode) {
            return false;
        }
    }
    if (hasOnlyForFrom && !matchedOnly) return false;
    return true;
}

void RouteGraph::finalize(const std::vector<std::tuple<uint32_t, uint32_t, uint32_t, bool>> &rawRestrictions) {
    const auto numNodes = static_cast<uint32_t>(nodes.size());

    // Build CSR outgoing adjacency
    edgeOffsets.assign(static_cast<std::size_t>(numNodes) + 1, 0);
    for (const EdgeData &e : edges) {
        edgeOffsets[static_cast<std::size_t>(e.startNode) + 1]++;
        edgeOffsets[static_cast<std::size_t>(e.endNode) + 1]++;
    }
    for (uint32_t i = 0; i < numNodes; ++i) edgeOffsets[i + 1] += edgeOffsets[i];

    halfEdges.resize(edgeOffsets[numNodes]);
    std::vector<uint32_t> writePos = edgeOffsets;
    for (uint32_t eIdx = 0; eIdx < edges.size(); ++eIdx) {
        const EdgeData &e = edges[eIdx];
        halfEdges[writePos[e.startNode]++] = {e.endNode, eIdx, 1};
        halfEdges[writePos[e.endNode]++] = {e.startNode, eIdx, -1};
    }

    // Build CSR turn restrictions per via-node
    restrictionOffsets.assign(static_cast<std::size_t>(numNodes) + 1, 0);
    for (const auto &[from, via, to, isOnly] : rawRestrictions) {
        if (via < numNodes) restrictionOffsets[static_cast<std::size_t>(via) + 1]++;
    }
    for (uint32_t i = 0; i < numNodes; ++i) restrictionOffsets[i + 1] += restrictionOffsets[i];

    restrictions.resize(restrictionOffsets[numNodes]);
    std::vector<uint32_t> rPos = restrictionOffsets;
    for (const auto &[from, via, to, isOnly] : rawRestrictions) {
        if (via < numNodes) restrictions[rPos[via]++] = {from, to, isOnly};
    }

    // Build turn-restriction state lookup tables
    restrictedStateBase.assign(numNodes, std::numeric_limits<uint32_t>::max());
    uint32_t nextState = numNodes;
    for (uint32_t u = 0; u < numNodes; ++u) {
        if (hasRestrictions(u)) {
            restrictedStateBase[u] = nextState;
            nextState += (edgeOffsets[u + 1] - edgeOffsets[u]);
        }
    }
    totalStates = nextState;
    stateNode.resize(totalStates);
    statePrevNode.assign(totalStates, std::numeric_limits<uint32_t>::max());
    for (uint32_t u = 0; u < numNodes; ++u) stateNode[u] = u;
    for (uint32_t u = 0; u < numNodes; ++u) {
        if (!hasRestrictions(u)) continue;
        const uint32_t base = restrictedStateBase[u];
        const uint32_t begin = edgeOffsets[u];
        const uint32_t end = edgeOffsets[u + 1];
        for (uint32_t i = begin; i < end; ++i) {
            const uint32_t st = base + (i - begin);
            stateNode[st] = u;
            statePrevNode[st] = halfEdges[i].toNode;
        }
    }
}

std::shared_ptr<RouteGraph> RouteGraph::build(
    const std::vector<Map> &maps, const RouteRequest &request, const std::atomic<bool> *canceled) {
    const projection pro = request.pro;
    const VehicleProfile &profile = request.profile;
    auto graph = std::make_shared<RouteGraph>();
    graph->maps = maps;
    graph->pro = pro;

    const auto getOrAddNode = [&](Point2i p) -> uint32_t {
        const uint64_t key = packCoord(p);
        auto [it, inserted] = graph->coordToNode.emplace(key, static_cast<uint32_t>(graph->nodes.size()));
        if (inserted) graph->nodes.push_back(p);
        return it->second;
    };

    std::unordered_set<EdgeKey, EdgeKeyHash> seenEdges;
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t, bool>> rawRestrictions;

    const auto areas = computeQueryAreas(request.points(), profile, request.options);
    int maxOrder = 0;
    for (const auto &[order, area] : areas) maxOrder = std::max(maxOrder, order);
    for (const auto &[order, area] : areas) {
        if (order == maxOrder) graph->detailedAreas.push_back(area);
    }
    for (const auto &[order, area] : areas) {
        if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;

        for (const Map &m : maps) {
            if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;
            const projection mapPro = m.projection();
            const CoordRect mapArea = mapPro == pro ? area : convert_area(area, pro, mapPro);

            const std::unique_ptr<ItemReader> reader = m.driver().read(MapSelection{.area = mapArea, .order = order});
            if (!reader) continue;
            MapItem item(*reader, mapPro, pro);

            uint32_t itemCounter = 0;
            for (ItemReader::Step step; (step = reader->next()) != ItemReader::Step::End;) {
                if ((++itemCounter & 255u) == 0 && canceled && canceled->load(std::memory_order_relaxed))
                    return nullptr;
                if (step == ItemReader::Step::Busy) continue;
                const ItemType type = item.type();

                // Turn restrictions (3-node items: from -> via -> to)
                if (type == type_street_turn_restriction_no || type == type_street_turn_restriction_only) {
                    const std::span<const Point2i> c = item.coords();
                    if (c.size() == 3) {
                        const uint32_t n0 = getOrAddNode(c[0]);
                        const uint32_t n1 = getOrAddNode(c[1]);
                        const uint32_t n2 = getOrAddNode(c[2]);
                        rawRestrictions.emplace_back(n0, n1, n2, type == type_street_turn_restriction_only);
                    }
                    continue;
                }

                // Routable street check
                if (!profile.road(type)) continue;

                int flags = item.number(attr_flags).value_or(type.defaultFlags().value_or(AF_ALL));

                int maxspeed = -1;
                if (flags & AF_SPEED_LIMIT) maxspeed = item.number(attr_maxspeed).value_or(maxspeed);

                int dangerousGoods = 0;
                if (flags & AF_DANGEROUS_GOODS) {
                    if (const std::optional<int> goods = item.number(attr_vehicle_dangerous_goods))
                        dangerousGoods = *goods;
                    else
                        flags &= ~AF_DANGEROUS_GOODS;
                }

                std::optional<SizeWeightLimit> sizeWeight;
                if (flags & AF_SIZE_OR_WEIGHT_LIMIT) {
                    SizeWeightLimit sw;
                    sw.width = item.number(attr_vehicle_width).value_or(sw.width);
                    sw.height = item.number(attr_vehicle_height).value_or(sw.height);
                    sw.length = item.number(attr_vehicle_length).value_or(sw.length);
                    sw.weight = item.number(attr_vehicle_weight).value_or(sw.weight);
                    sw.axleWeight = item.number(attr_vehicle_axle_weight).value_or(sw.axleWeight);
                    sizeWeight = sw;
                }

                const std::span<const Point2i> coords = item.coords();
                if (coords.size() < 2) continue;

                const uint32_t sNode = getOrAddNode(coords.front());
                const uint32_t eNode = getOrAddNode(coords.back());
                const ItemRef &ref = item.ref();
                if (!seenEdges.insert({sNode, eNode, ref.map, ref.id_hi, ref.id_lo}).second) continue;

                double len = 0.0;
                for (std::size_t i = 1; i < coords.size(); ++i) len += map_distance(pro, coords[i - 1], coords[i]);

                EdgeData ed;
                ed.item = ref;
                ed.startNode = sNode;
                ed.endNode = eNode;
                ed.length = static_cast<int>(len);
                ed.flags = flags;
                ed.maxspeed = maxspeed;
                ed.dangerousGoods = dangerousGoods;
                ed.offset = 1;
                ed.sizeWeight = sizeWeight;
                ed.coordOffset = static_cast<uint32_t>(graph->coordPool.size());
                ed.coordCount = static_cast<uint32_t>(coords.size());
                graph->coordPool.insert(graph->coordPool.end(), coords.begin(), coords.end());
                graph->edges.push_back(ed);
            }
        }
    }

    if (canceled && canceled->load(std::memory_order_relaxed)) return nullptr;
    graph->finalize(rawRestrictions);
    return graph;
}
