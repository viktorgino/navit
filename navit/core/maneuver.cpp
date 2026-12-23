#include "core/maneuver.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <tuple>

#include "core/attribute_type.h"
#include "core/geometry.h"
#include "core/map_set.h"
#include "core/route.h"
#include "core/router.h"
#include "core/street_flags.h"

namespace {

int normalizeAngle180(int delta) {
    delta %= 360;
    if (delta > 180) delta -= 360;
    if (delta < -180) delta += 360;
    return delta;
}

bool isMotorwayLike(ItemType type) {
    return type == type_highway_land || type == type_highway_city || type == type_street_n_lanes;
}

bool isRoundaboutSegment(const RouteSegment &seg) {
    return (seg.flags & AF_ROUNDABOUT) != 0 || seg.item.type == type_roundabout;
}

struct StreetNames {
    QString name;
    QString systematic;
    QString destination;
};

/**
 * @brief Read the names of the streets of all segments
 *
 * The streets of a tile are read together, by the same reader. Otherwise the tile would have to be read and
 * uncompressed again for each of them, because the big ones with the main roads don't fit into the cache of the map.
 */
std::vector<StreetNames> readStreetNames(const std::vector<RouteSegment> &segments, const std::atomic<bool> *canceled) {
    std::vector<StreetNames> ret(segments.size());
    std::vector<std::size_t> order(segments.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::sort(order, {}, [&](std::size_t i) {
        const ItemRef &item = segments[i].item;
        return std::tuple(reinterpret_cast<std::uintptr_t>(item.map), item.id_hi, item.id_lo);
    });

    const MapDriver *map = nullptr;
    std::unique_ptr<ItemReader> reader;
    for (const std::size_t i : order) {
        if (canceled && canceled->load(std::memory_order_relaxed)) break;
        const ItemRef &ref = segments[i].item;
        if (ref.map != map) {
            map = ref.map;
            reader = map->read(std::nullopt);
        }
        if (!reader || !reader->find({ref.id_hi, ref.id_lo})) continue;
        MapItem item(*reader);
        StreetNames &names = ret[i];
        names.name = item.text(attr_street_name);
        names.systematic = item.text(attr_street_name_systematic);
        names.destination = item.text(attr_street_destination);
        if (names.destination.isEmpty()) {
            names.destination = item.text(
                segments[i].direction >= 0 ? attr_street_destination_forward : attr_street_destination_backward);
        }
    }
    return ret;
}

int segmentEntryBearing(const RouteSegment &seg) {
    if (seg.coords.size() < 2) return 0;
    for (std::size_t i = 1; i < seg.coords.size(); ++i) {
        if (seg.coords[i] != seg.coords[0]) return bearing(seg.coords[0], seg.coords[i]);
    }
    return 0;
}

int segmentExitBearing(const RouteSegment &seg) {
    if (seg.coords.size() < 2) return 0;
    const Point2i end = seg.coords.back();
    for (int i = static_cast<int>(seg.coords.size()) - 2; i >= 0; --i) {
        if (seg.coords[i] != end) return bearing(seg.coords[i], end);
    }
    return 0;
}

/** Count outgoing non-incoming branches at a junction node in the RouteGraph */
int countJunctionBranches(
    const RouteGraph *graph, Point2i nodeCoord, const ItemRef &incomingItem, const ItemRef &outgoingItem) {
    if (!graph) return 2;  // Assume a real intersection if graph is unavailable
    const auto it = graph->coordToNode.find(RouteGraph::packCoord(nodeCoord));
    if (it == graph->coordToNode.end()) return 2;
    const uint32_t u = it->second;
    const uint32_t begin = graph->edgeOffsets[u];
    const uint32_t end = graph->edgeOffsets[u + 1];

    int branches = 0;
    bool sawOutgoing = false;
    for (uint32_t i = begin; i < end; ++i) {
        const RouteGraph::EdgeData &ed = graph->edges[graph->halfEdges[i].edgeIdx];
        if (ed.item == incomingItem) continue;
        if (ed.item == outgoingItem) {
            if (!sawOutgoing) {
                sawOutgoing = true;
                ++branches;
            }
            continue;
        }
        ++branches;
    }
    return std::max(branches, 1);
}

/** Count non-roundabout exit branches leaving a roundabout node */
int countRoundaboutExitsAtNode(const RouteGraph *graph, Point2i nodeCoord, const ItemRef &incomingItem) {
    if (!graph) return 0;
    const auto it = graph->coordToNode.find(RouteGraph::packCoord(nodeCoord));
    if (it == graph->coordToNode.end()) return 0;
    const uint32_t u = it->second;
    const uint32_t begin = graph->edgeOffsets[u];
    const uint32_t end = graph->edgeOffsets[u + 1];

    int exits = 0;
    for (uint32_t i = begin; i < end; ++i) {
        const RouteGraph::HalfEdge &he = graph->halfEdges[i];
        const RouteGraph::EdgeData &ed = graph->edges[he.edgeIdx];
        if (ed.item == incomingItem) continue;
        if ((ed.flags & AF_ROUNDABOUT) || ed.item.type == type_roundabout) continue;
        // Only count roads that can actually be exited onto (not one-way entry-only ramps)
        const bool onewayFwd = (ed.flags & AF_ONEWAY) != 0 && (ed.flags & AF_ONEWAYREV) == 0;
        const bool onewayRev = (ed.flags & AF_ONEWAYREV) != 0 && (ed.flags & AF_ONEWAY) == 0;
        if ((onewayFwd && he.dir < 0) || (onewayRev && he.dir > 0)) continue;
        ++exits;
    }
    return exits;
}

ManeuverAction classifyTurn(int delta, bool hasBranches, bool leavingMotorway, bool enteringMotorway, bool sameRoad) {
    if (leavingMotorway) return delta < 0 ? ManeuverAction::ExitLeft : ManeuverAction::ExitRight;
    if (enteringMotorway) return delta < 0 ? ManeuverAction::MergeLeft : ManeuverAction::MergeRight;

    const int absDelta = std::abs(delta);
    if (absDelta >= 150) return delta < 0 ? ManeuverAction::UTurnLeft : ManeuverAction::UTurnRight;
    if (absDelta >= 115) return delta < 0 ? ManeuverAction::SharpLeft : ManeuverAction::SharpRight;
    if (absDelta >= 45) return delta < 0 ? ManeuverAction::Left : ManeuverAction::Right;
    if (absDelta >= 20) return delta < 0 ? ManeuverAction::SlightLeft : ManeuverAction::SlightRight;

    // Slight fork (< 20 deg): keep left/right only if there are other branches and we leave the current road name
    if (hasBranches && !sameRoad && absDelta >= 8) {
        return delta < 0 ? ManeuverAction::KeepLeft : ManeuverAction::KeepRight;
    }
    return ManeuverAction::None;
}

}  // namespace

std::vector<RouteManeuver> find_maneuvers(
    const RouteResult &route, const RouteGraph *graph, const std::atomic<bool> *canceled) {
    const std::vector<RouteSegment> &segments = route.segments;
    if (segments.empty()) return {};
    const std::vector<StreetNames> names = readStreetNames(segments, canceled);
    std::vector<RouteManeuver> ret;

    /* the street next to a waypoint can be some way from it */
    const auto distanceToPlace = [&](Point2i end, int leg) {
        if (static_cast<std::size_t>(leg) >= route.waypoints.size()) return 0;
        const RouteWaypoint &place = route.waypoints[leg];
        return static_cast<int>(map_distance(route.pro, end, convert_projection(place.point, place.pro, route.pro)));
    };

    /* what the driver sees after the maneuver */
    const auto setTarget = [&](RouteManeuver &maneuver, std::size_t segment) {
        maneuver.segmentLength = segments[segment].length;
        maneuver.streetName = names[segment].name;
        maneuver.streetNameSystematic = names[segment].systematic;
        maneuver.destination = names[segment].destination;
    };

    RouteManeuver turnAround{
        .action = ManeuverAction::UTurnLeft,
        .onlyTurnAround = true,
        .position = route.startPos,
        .roadType = segments.front().item.type};
    setTarget(turnAround, 0);
    turnAround.destination.clear();
    ret.push_back(turnAround);

    /* The segments of the last roundabout that was entered on the way */
    std::size_t roundaboutBegin = 0, roundaboutEnd = 0;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        const RouteSegment &prev = segments[i];
        const RouteSegment &next = segments[i + 1];
        const Point2i junctionPos = prev.coords.empty() ? Point2i{} : prev.coords.back();
        RouteManeuver maneuver{
            .segment = i,
            .firstSegment = i < roundaboutEnd ? roundaboutBegin : 0,
            .distanceTo = next.distanceTo,
            .durationTo = next.durationTo,
            .position = junctionPos,
            .roadType = prev.item.type};

        // Intermediate waypoint boundary
        if (next.legIndex > prev.legIndex) {
            maneuver.action = ManeuverAction::Waypoint;
            maneuver.distanceToPlace = distanceToPlace(junctionPos, prev.legIndex);
            ret.push_back(std::move(maneuver));
            continue;
        }

        // Roundabout entry: collapse entire roundabout span into a single RoundaboutExit maneuver
        if (!isRoundaboutSegment(prev) && isRoundaboutSegment(next)) {
            int exitCount = 0;
            int totalInteriorDelta = 0;
            std::size_t j = i + 1;
            while (j < segments.size() && isRoundaboutSegment(segments[j])) {
                if (j > i + 1) {
                    const Point2i nodePos = segments[j - 1].coords.empty() ? Point2i{} : segments[j - 1].coords.back();
                    exitCount += countRoundaboutExitsAtNode(graph, nodePos, segments[j - 1].item);
                    totalInteriorDelta +=
                        normalizeAngle180(segmentEntryBearing(segments[j]) - segmentExitBearing(segments[j - 1]));
                }
                ++j;
            }
            // The exit we actually take is the next exit after any passed intermediate exits
            ++exitCount;

            maneuver.action = ManeuverAction::RoundaboutExit;
            maneuver.exitNumber = exitCount;
            maneuver.roundaboutLeft = totalInteriorDelta > 0;
            maneuver.roadType = type_roundabout;
            if (j < segments.size()) setTarget(maneuver, j);
            ret.push_back(std::move(maneuver));
            roundaboutBegin = i + 1;
            roundaboutEnd = j;
            continue;
        }

        // Skip transitions inside an already-entered roundabout
        if (isRoundaboutSegment(prev) && isRoundaboutSegment(next)) continue;

        const int delta = normalizeAngle180(segmentEntryBearing(next) - segmentExitBearing(prev));
        const bool leavingMotorway = isMotorwayLike(prev.item.type) && next.item.type == type_ramp;
        const bool enteringMotorway = prev.item.type == type_ramp && isMotorwayLike(next.item.type);
        const bool sameName = !names[i].name.isEmpty() && names[i].name == names[i + 1].name;
        const bool sameSys = !names[i].systematic.isEmpty() && names[i].systematic == names[i + 1].systematic;
        const bool hasBranches = countJunctionBranches(graph, junctionPos, prev.item, next.item) > 1;

        // Trivial bend / way split with no intersection branches and no ramp/motorway transition -> merge silently
        if (!hasBranches && !leavingMotorway && !enteringMotorway && std::abs(delta) < 115) continue;

        maneuver.action = classifyTurn(delta, hasBranches, leavingMotorway, enteringMotorway, sameName || sameSys);
        if (maneuver.action == ManeuverAction::None) continue;
        setTarget(maneuver, i + 1);
        ret.push_back(std::move(maneuver));
    }

    const Point2i end = segments.back().coords.empty() ? Point2i{} : segments.back().coords.back();
    ret.push_back(
        {.action = ManeuverAction::Arrive,
         .segment = segments.size() - 1,
         .distanceTo = route.totalDistance,
         .durationTo = route.totalTime,
         .position = end,
         .roadType = segments.back().item.type,
         .distanceToPlace = distanceToPlace(end, segments.back().legIndex)});
    return ret;
}
