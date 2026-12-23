#include "core/maneuver.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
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

bool isRoundaboutEdge(const RouteGraph::EdgeData &ed) {
    return (ed.flags & AF_ROUNDABOUT) != 0 || ed.item.type == type_roundabout;
}

/** Whether it isn't a one-way street in the other direction */
bool isDrivable(const RouteGraph::EdgeData &ed, int dir) {
    const bool onewayFwd = (ed.flags & AF_ONEWAY) != 0 && (ed.flags & AF_ONEWAYREV) == 0;
    const bool onewayRev = (ed.flags & AF_ONEWAYREV) != 0 && (ed.flags & AF_ONEWAY) == 0;
    return !(onewayFwd && dir < 0) && !(onewayRev && dir > 0);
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
        if (isRoundaboutEdge(ed)) continue;
        // Only count roads that can actually be exited onto (not one-way entry-only ramps)
        if (!isDrivable(ed, he.dir)) continue;
        ++exits;
    }
    return exits;
}

/** Get the bend from the end of a segment to the start of the next one in degrees, positive to the right */
int bendBetween(const RouteSegment &prev, const RouteSegment &next) {
    return normalizeAngle180(segmentEntryBearing(next) - segmentExitBearing(prev));
}

/** Get the sum of all bends of a line in degrees, positive to the right. A circle has 360. */
int bendOf(std::span<const Point2i> line) {
    int ret = 0;
    std::optional<int> last;
    for (std::size_t i = 1; i < line.size(); ++i) {
        if (line[i] == line[i - 1]) continue;
        const int current = bearing(line[i - 1], line[i]);
        if (last) ret += normalizeAngle180(current - *last);
        last = current;
    }
    return ret;
}

/**
 * @brief Add the part of a roundabout that the route doesn't use
 *
 * @param circle From the entry to the exit. Goes on to the entry again afterwards, or as far as the streets are known.
 * @param lastItem The last street of it
 */
void completeRoundabout(const RouteGraph &graph, PointList &circle, ItemRef lastItem) {
    constexpr int maxStreets = 100; /* several roundabouts that are connected may never lead back to the entry */
    for (int i = 0; i < maxStreets && circle.back() != circle.front(); ++i) {
        const auto node = graph.coordToNode.find(RouteGraph::packCoord(circle.back()));
        if (node == graph.coordToNode.end()) return;
        const auto begin = graph.halfEdges.begin() + graph.edgeOffsets[node->second];
        const auto end = graph.halfEdges.begin() + graph.edgeOffsets[node->second + 1];
        const auto next = std::find_if(begin, end, [&](const RouteGraph::HalfEdge &he) {
            const RouteGraph::EdgeData &ed = graph.edges[he.edgeIdx];
            return ed.item != lastItem && isRoundaboutEdge(ed) && isDrivable(ed, he.dir);
        });
        if (next == end) return;
        const RouteGraph::EdgeData &ed = graph.edges[next->edgeIdx];
        const std::span coords = std::span(graph.coordPool).subspan(ed.coordOffset, ed.coordCount);
        if (next->dir > 0)
            circle.insert(circle.end(), coords.begin(), coords.end());
        else
            circle.insert(circle.end(), coords.rbegin(), coords.rend());
        lastItem = ed.item;
    }
}

/** Get the point of a line in a distance in meters from its start, or its end */
Point2i pointAt(projection pro, std::span<const Point2i> line, double distance) {
    for (std::size_t i = 1; i < line.size(); ++i) {
        const Point2i a = line[i - 1], b = line[i];
        const double length = map_distance(pro, a, b);
        if (length > 0 && length >= distance) {
            const double part = distance / length;
            return {
                a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
        }
        distance -= length;
    }
    return line.back();
}

/**
 * @brief Get the direction of a road at a roundabout, away from it, as the driver sees it
 *
 * The carriageways often come from both sides in a Y-shape at the roundabout, so the first third of the distance isn't
 * looked at.
 *
 * @param first The segment next to the roundabout
 * @param step 1 for the road after the roundabout, -1 for the one before it
 * @param distance Up to there in meters. It ends earlier at a turn, which is another maneuver, and at a waypoint.
 * @return In degrees. Nothing if the route has no road there.
 */
std::optional<int> roadBearing(const RouteResult &route, std::size_t first, int step, double distance) {
    const std::vector<RouteSegment> &segments = route.segments;
    PointList line;
    /* it also ends behind index 0, because that is the largest number then */
    for (std::size_t i = first; i < segments.size(); i += step) {
        const RouteSegment &segment = segments[i];
        if (isRoundaboutSegment(segment) || segment.legIndex != segments[first].legIndex) break;
        if (i != first) {
            const RouteSegment &last = segments[i - step];
            const int bend = step > 0 ? bendBetween(last, segment) : bendBetween(segment, last);
            if (std::abs(bend) >= 45) break;
        }
        if (step > 0)
            line.insert(line.end(), segment.coords.begin(), segment.coords.end());
        else
            line.insert(line.end(), segment.coords.rbegin(), segment.coords.rend());
        if (polyline_length(route.pro, line) >= distance) break;
    }
    distance = std::min(distance, polyline_length(route.pro, line));
    if (distance <= 0) return std::nullopt;
    return bearing(pointAt(route.pro, line, distance / 3), pointAt(route.pro, line, distance));
}

/**
 * @brief Find out on which side a roundabout is driven around, and into which direction the route leaves it
 *
 * @param begin The first segment of the roundabout, but not of the route
 * @param end The one after its last segment, may be the end of the route
 */
void setRoundaboutDirection(
    RouteManeuver &maneuver, const RouteResult &route, const RouteGraph *graph, std::size_t begin, std::size_t end) {
    const std::vector<RouteSegment> &segments = route.segments;
    PointList circle;
    for (std::size_t i = begin; i < end; ++i)
        circle.insert(circle.end(), segments[i].coords.begin(), segments[i].coords.end());
    if (circle.empty()) return;
    const int bendInside = bendOf(circle);
    const Point2i entry = circle.front(), exit = circle.back();

    /* The way to the first exit is often a straight line, only the whole roundabout says to which side it goes */
    if (graph) completeRoundabout(*graph, circle, segments[end - 1].item);
    const int bend = bendOf(circle);
    int side = bend;
    if (circle.back() != circle.front()) {
        /* Not all of it is known. The bends at the entry and at the exit go to the other side. */
        side -= bendBetween(segments[begin - 1], segments[begin]);
        if (end < segments.size()) side -= bendBetween(segments[end - 1], segments[end]);
    }
    maneuver.roundaboutLeft = side > 0;

    const double angle = std::max(std::abs(bend), 90) * std::numbers::pi / 180;
    const double radius = polyline_length(route.pro, circle) / angle;
    const double distance = std::max(3 * radius, 30.);
    const int before =
        roadBearing(route, begin - 1, -1, distance).value_or(segmentEntryBearing(segments[begin]) + 180) + 180;
    const int after = roadBearing(route, end, 1, distance).value_or(bearing(entry, exit));
    maneuver.roundaboutTurn = normalizeAngle180(after - before);

    /* Back where one came from is a very sharp turn at the first exit, or once around at the last one */
    if (std::abs(maneuver.roundaboutTurn) > 150) {
        const bool allAround = std::abs(bendInside) > 90;
        maneuver.roundaboutTurn = std::abs(maneuver.roundaboutTurn) * (allAround == maneuver.roundaboutLeft ? 1 : -1);
    }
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
            ret.push_back(std::move(maneuver));
            continue;
        }

        // Roundabout entry: collapse entire roundabout span into a single RoundaboutExit maneuver
        if (!isRoundaboutSegment(prev) && isRoundaboutSegment(next)) {
            int exitCount = 0;
            std::size_t j = i + 1;
            while (j < segments.size() && isRoundaboutSegment(segments[j])) {
                if (j > i + 1) {
                    const Point2i nodePos = segments[j - 1].coords.empty() ? Point2i{} : segments[j - 1].coords.back();
                    exitCount += countRoundaboutExitsAtNode(graph, nodePos, segments[j - 1].item);
                }
                ++j;
            }
            // The exit we actually take is the next exit after any passed intermediate exits
            ++exitCount;

            maneuver.action = ManeuverAction::RoundaboutExit;
            maneuver.exitNumber = exitCount;
            setRoundaboutDirection(maneuver, route, graph, i + 1, j);
            maneuver.roadType = type_roundabout;
            if (j < segments.size()) setTarget(maneuver, j);
            ret.push_back(std::move(maneuver));
            roundaboutBegin = i + 1;
            roundaboutEnd = j;
            continue;
        }

        // Skip transitions inside an already-entered roundabout
        if (isRoundaboutSegment(prev) && isRoundaboutSegment(next)) continue;

        const int delta = bendBetween(prev, next);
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

    ret.push_back(
        {.action = ManeuverAction::Arrive,
         .segment = segments.size() - 1,
         .distanceTo = route.totalDistance,
         .durationTo = route.totalTime,
         .position = segments.back().coords.empty() ? Point2i{} : segments.back().coords.back(),
         .roadType = segments.back().item.type});
    return ret;
}
