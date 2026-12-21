#include "core/navigation.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "config_loader_navit.h"
#include "core/geometry.h"
#include "core/logging.h"
#include "core/map_set.h"

extern "C" {
#include "attr.h"
#include "item.h"
#include "map.h"
}

namespace {

constexpr double kFeetPerMeter = 3.2808399;
constexpr double kMetersPerMile = 1609.344;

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

struct StreetMeta {
    QString name;
    QString systematic;
    QString destination;
};

StreetMeta readStreetMeta(const ItemRef &ref, int direction) {
    StreetMeta meta;
    if (!ref.map) return meta;
    struct map_rect *mr = map_rect_new(ref.map, nullptr);
    if (!mr) return meta;
    if (struct item *it = map_rect_get_item_byid(mr, ref.id_hi, ref.id_lo)) {
        MapItem mi(it);
        meta.name = mi.text(attr_street_name);
        meta.systematic = mi.text(attr_street_name_systematic);
        meta.destination = mi.text(attr_street_destination);
        if (meta.destination.isEmpty()) {
            meta.destination =
                mi.text(direction >= 0 ? attr_street_destination_forward : attr_street_destination_backward);
        }
    }
    map_rect_destroy(mr);
    return meta;
}

QString formatStreetTarget(const QString &name, const QString &sys) {
    if (!name.isEmpty() && !sys.isEmpty()) return QStringLiteral("%1 (%2)").arg(name, sys);
    return !name.isEmpty() ? name : sys;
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

Navigation::Navigation(QObject *parent) : QObject(parent) {
    // Populate default thresholds matching navit.json (including upstream bike/pedestrian types)
    const auto addGroup = [&](std::initializer_list<enum item_type> types, AnnounceThreshold t) {
        for (enum item_type ty : types) m_thresholds[ty] = t;
    };
    addGroup(
        {type_street_0, type_street_1_city, type_street_parking_lane, type_living_street, type_street_service},
        {25, 100, 200});
    addGroup({type_street_2_city, type_street_3_city, type_street_4_city, type_ramp}, {50, 200, 500});
    addGroup(
        {type_highway_city, type_street_1_land, type_street_2_land, type_street_3_land, type_street_4_land},
        {100, 400, 1000});
    addGroup({type_street_n_lanes, type_highway_land}, {300, 1000, 2000});
    addGroup(
        {type_cycleway, type_track_paved, type_track_gravelled, type_street_pedestrian, type_footway}, {30, 100, 200});
    addGroup(
        {type_path, type_track_ground, type_bridleway, type_hiking, type_hiking_mountain, type_track_unpaved,
         type_track_grass},
        {20, 75, 150});
    addGroup({type_steps}, {10, 30, 50});
    addGroup({type_roundabout}, {25, 100, 200});
    addGroup({type_ferry}, {50, 200, 500});
}

void Navigation::loadConfig(const NavitNavigationConfig &config) {
    for (const NavitAnnounceConfig *announce : config.announce) {
        if (!announce) continue;
        const AnnounceThreshold t{announce->level0, announce->level1, announce->level2};
        for (const QString &name : announce->type.split(',')) {
            const QByteArray bytes = name.trimmed().toLatin1();
            const enum item_type type = item_from_name(bytes.constData());
            if (type != type_none)
                setAnnounceThreshold(type, t);
            else
                qCWarning(lcConfig) << "Invalid type for announcement:" << name;
        }
    }
}

void Navigation::setAnnounceThreshold(enum item_type type, AnnounceThreshold threshold) {
    m_thresholds[type] = threshold;
}

AnnounceThreshold Navigation::announceThreshold(enum item_type type) const {
    if (const auto it = m_thresholds.find(type); it != m_thresholds.end()) return it->second;
    return {50, 200, 500};
}

void Navigation::setImperial(bool imperial) { m_imperial = imperial; }

void Navigation::setRouter(Router *router) {
    if (m_router == router) return;
    disconnect(m_statusConn);
    disconnect(m_routeConn);
    m_router = router;
    if (!m_router) return;

    m_statusConn = connect(
        m_router, &Router::statusChanged, this,
        [this](RouteStatus st) {
            switch (st) {
                case RouteStatus::NoDestination:
                    reset();
                    setStatus(NavigationStatus::NoDestination);
                    break;
                case RouteStatus::DestinationSet:
                    setStatus(NavigationStatus::PositionWait);
                    break;
                case RouteStatus::NotFound:
                    reset();
                    setStatus(NavigationStatus::NoRoute);
                    break;
                case RouteStatus::BuildingGraph:
                case RouteStatus::BuildingPath:
                    setStatus(
                        status() >= NavigationStatus::Recalculating ? NavigationStatus::Recalculating
                                                                    : NavigationStatus::Calculating);
                    break;
                case RouteStatus::DoneNew:
                case RouteStatus::DoneIncremental:
                    break;
            }
        },
        Qt::DirectConnection);

    m_routeConn = connect(
        m_router, &Router::routeUpdated, this,
        [this](const RouteResult &res) {
            const std::shared_ptr<const RouteGraph> g = m_router ? m_router->graph() : nullptr;
            updateFromRoute(res, g.get());
        },
        Qt::DirectConnection);
}

void Navigation::reset() {
    m_lastAnnounced = {};
    {
        std::lock_guard lock(m_mutex);
        m_maneuvers.clear();
    }
    emit maneuversUpdated({});
}

void Navigation::setStatus(NavigationStatus st) {
    {
        std::lock_guard lock(m_mutex);
        if (m_status == st) return;
        m_status = st;
    }
    emit statusChanged(st);
}

NavigationStatus Navigation::status() const {
    std::lock_guard lock(m_mutex);
    return m_status;
}

QList<Maneuver> Navigation::maneuvers() const {
    std::lock_guard lock(m_mutex);
    return m_maneuvers;
}

std::optional<Maneuver> Navigation::nextManeuver() const {
    std::lock_guard lock(m_mutex);
    return m_maneuvers.isEmpty() ? std::nullopt : std::make_optional(m_maneuvers.first());
}

QString Navigation::statusName(NavigationStatus st) {
    switch (st) {
        case NavigationStatus::Invalid:
            return QStringLiteral("Invalid");
        case NavigationStatus::NoRoute:
            return QStringLiteral("No Route");
        case NavigationStatus::NoDestination:
            return QStringLiteral("No Destination");
        case NavigationStatus::PositionWait:
            return QStringLiteral("Position Wait");
        case NavigationStatus::Calculating:
            return QStringLiteral("Calculating");
        case NavigationStatus::Recalculating:
            return QStringLiteral("Recalculating");
        case NavigationStatus::Routing:
            return QStringLiteral("Routing");
    }
    return QStringLiteral("Unknown");
}

QString Navigation::formatDistance(int meters, bool imperial) {
    if (meters < 0) meters = 0;
    if (imperial) {
        const double miles = meters / kMetersPerMile;
        if (miles >= 10.0) return tr("%1 miles").arg(qRound(miles));
        if (miles >= 0.25) return tr("%1 miles").arg(QString::number(miles, 'f', 1));
        const int feet = qRound(meters * kFeetPerMeter / 10.0) * 10;
        return tr("%1 feet").arg(std::max(feet, 10));
    }
    if (meters >= 10000) return tr("%1 km").arg(qRound(meters / 1000.0));
    if (meters >= 1000) return tr("%1 km").arg(QString::number(meters / 1000.0, 'f', 1));
    int rounded = meters;
    if (meters >= 300)
        rounded = qRound(meters / 50.0) * 50;
    else if (meters >= 50)
        rounded = qRound(meters / 10.0) * 10;
    else if (meters >= 10)
        rounded = qRound(meters / 5.0) * 5;
    return tr("%1 meters").arg(rounded);
}

QString Navigation::iconIdFor(ManeuverAction action, int exitNumber, bool roundaboutLeft) {
    switch (action) {
        case ManeuverAction::Straight:
            return QStringLiteral("nav_straight");
        case ManeuverAction::SlightLeft:
            return QStringLiteral("nav_left_1");
        case ManeuverAction::Left:
            return QStringLiteral("nav_left_2");
        case ManeuverAction::SharpLeft:
            return QStringLiteral("nav_left_3");
        case ManeuverAction::SlightRight:
            return QStringLiteral("nav_right_1");
        case ManeuverAction::Right:
            return QStringLiteral("nav_right_2");
        case ManeuverAction::SharpRight:
            return QStringLiteral("nav_right_3");
        case ManeuverAction::KeepLeft:
            return QStringLiteral("nav_keep_left");
        case ManeuverAction::KeepRight:
            return QStringLiteral("nav_keep_right");
        case ManeuverAction::ExitLeft:
            return QStringLiteral("nav_exit_left");
        case ManeuverAction::ExitRight:
            return QStringLiteral("nav_exit_right");
        case ManeuverAction::MergeLeft:
            return QStringLiteral("nav_merge_left");
        case ManeuverAction::MergeRight:
            return QStringLiteral("nav_merge_right");
        case ManeuverAction::UTurnLeft:
            return QStringLiteral("nav_turnaround_left");
        case ManeuverAction::UTurnRight:
            return QStringLiteral("nav_turnaround_right");
        case ManeuverAction::RoundaboutExit: {
            const int n = std::clamp(exitNumber > 0 ? exitNumber : 1, 1, 8);
            return QStringLiteral("nav_roundabout_%1%2").arg(roundaboutLeft ? 'l' : 'r').arg(n);
        }
        case ManeuverAction::Waypoint:
        case ManeuverAction::Arrive:
            return QStringLiteral("nav_destination");
        case ManeuverAction::None:
            return {};
    }
    return {};
}

QString Navigation::ordinalText(int n) const {
    switch (n) {
        case 1:
            return tr("first");
        case 2:
            return tr("second");
        case 3:
            return tr("third");
        case 4:
            return tr("fourth");
        case 5:
            return tr("fifth");
        case 6:
            return tr("sixth");
        case 7:
            return tr("seventh");
        case 8:
            return tr("eighth");
        default:
            return tr("%1th").arg(n);
    }
}

QString Navigation::actionPhrase(const Maneuver &m) const {
    switch (m.action) {
        case ManeuverAction::Straight:
            return tr("Continue straight");
        case ManeuverAction::SlightLeft:
            return tr("Turn slightly left");
        case ManeuverAction::Left:
            return tr("Turn left");
        case ManeuverAction::SharpLeft:
            return tr("Turn sharply left");
        case ManeuverAction::SlightRight:
            return tr("Turn slightly right");
        case ManeuverAction::Right:
            return tr("Turn right");
        case ManeuverAction::SharpRight:
            return tr("Turn sharply right");
        case ManeuverAction::KeepLeft:
            return tr("Keep left");
        case ManeuverAction::KeepRight:
            return tr("Keep right");
        case ManeuverAction::ExitLeft:
            return tr("Take the exit on the left");
        case ManeuverAction::ExitRight:
            return tr("Take the exit on the right");
        case ManeuverAction::MergeLeft:
            return tr("Merge left");
        case ManeuverAction::MergeRight:
            return tr("Merge right");
        case ManeuverAction::UTurnLeft:
        case ManeuverAction::UTurnRight:
            return tr("Make a U-turn");
        case ManeuverAction::RoundaboutExit:
            return tr("Enter the roundabout and take the %1 exit").arg(ordinalText(std::max(m.exitNumber, 1)));
        case ManeuverAction::Waypoint:
            return tr("You have reached your waypoint");
        case ManeuverAction::Arrive:
            return tr("You have reached your destination");
        case ManeuverAction::None:
            return {};
    }
    return {};
}

void Navigation::formatTexts(Maneuver &m, int announceBand) const {
    const QString base = actionPhrase(m);
    const QString target = formatStreetTarget(m.streetName, m.streetNameSystematic);
    m.shortText = base;

    QString withTarget = base;
    if (m.action != ManeuverAction::Arrive && m.action != ManeuverAction::Waypoint) {
        if (!target.isEmpty())
            withTarget = tr("%1 onto %2").arg(base, target);
        else if (!m.destination.isEmpty())
            withTarget = tr("%1 towards %2").arg(base, m.destination);
    }

    if (m.distance <= 0 || announceBand == 0) {
        m.longText = withTarget;
        m.spokenText = withTarget;
    }
    else {
        const QString distStr = formatDistance(m.distance, m_imperial);
        m.longText = tr("In %1, %2").arg(distStr, withTarget.left(1).toLower() + withTarget.mid(1));
        m.spokenText = m.longText;
    }
}

void Navigation::updateFromRoute(const RouteResult &result, const RouteGraph *graph) {
    if (result.status == RouteStatus::NoDestination) {
        reset();
        setStatus(NavigationStatus::NoDestination);
        return;
    }
    if (result.status == RouteStatus::NotFound) {
        reset();
        setStatus(NavigationStatus::NoRoute);
        return;
    }
    if (result.status == RouteStatus::DestinationSet) {
        setStatus(NavigationStatus::PositionWait);
        return;
    }
    if (result.status == RouteStatus::BuildingGraph || result.status == RouteStatus::BuildingPath) {
        setStatus(
            status() >= NavigationStatus::Recalculating ? NavigationStatus::Recalculating
                                                        : NavigationStatus::Calculating);
        return;
    }

    const auto &segs = result.segments;
    if (segs.empty()) {
        reset();
        setStatus(NavigationStatus::NoRoute);
        return;
    }

    // Read street metadata for all segments once
    std::vector<StreetMeta> metas(segs.size());
    for (std::size_t i = 0; i < segs.size(); ++i) metas[i] = readStreetMeta(segs[i].item, segs[i].direction);

    QList<Maneuver> list;

    // 1. Initial U-turn if vehicle is facing opposite the start of the route
    if (result.startReverse) {
        Maneuver u;
        u.action = ManeuverAction::UTurnLeft;
        u.distance = 0;
        u.duration = 0;
        u.segmentLength = segs.front().length;
        u.streetName = metas.front().name;
        u.streetNameSystematic = metas.front().systematic;
        u.position = result.startPos;
        u.roadType = segs.front().item.type;
        u.iconId = iconIdFor(u.action);
        formatTexts(u, 0);
        list.append(u);
    }

    int cumDist = 0;
    int cumTime = 0;

    for (std::size_t i = 0; i < segs.size(); ++i) {
        cumDist += segs[i].length;
        cumTime += segs[i].duration;

        if (i + 1 >= segs.size()) break;

        const RouteSegment &prev = segs[i];
        const RouteSegment &next = segs[i + 1];
        const Point2i junctionPos = prev.coords.empty() ? Point2i{} : prev.coords.back();

        // Intermediate waypoint boundary
        if (next.legIndex > prev.legIndex) {
            Maneuver wp;
            wp.action = ManeuverAction::Waypoint;
            wp.distance = cumDist;
            wp.duration = cumTime;
            wp.position = junctionPos;
            wp.roadType = prev.item.type;
            wp.iconId = iconIdFor(wp.action);
            formatTexts(wp, 1);
            list.append(wp);
            continue;
        }

        // Roundabout entry: collapse entire roundabout span into a single RoundaboutExit maneuver
        if (!isRoundaboutSegment(prev) && isRoundaboutSegment(next)) {
            const int entryDist = cumDist;
            const int entryTime = cumTime;
            const Point2i entryPos = junctionPos;

            int exitCount = 0;
            int totalInteriorDelta = 0;
            std::size_t j = i + 1;
            while (j < segs.size() && isRoundaboutSegment(segs[j])) {
                if (j > i + 1) {
                    const Point2i nodePos = segs[j - 1].coords.empty() ? Point2i{} : segs[j - 1].coords.back();
                    exitCount += countRoundaboutExitsAtNode(graph, nodePos, segs[j - 1].item);
                    totalInteriorDelta +=
                        normalizeAngle180(segmentEntryBearing(segs[j]) - segmentExitBearing(segs[j - 1]));
                }
                cumDist += segs[j].length;
                cumTime += segs[j].duration;
                ++j;
            }
            // The exit we actually take is the next exit after any passed intermediate exits
            ++exitCount;

            Maneuver rb;
            rb.action = ManeuverAction::RoundaboutExit;
            rb.distance = entryDist;
            rb.duration = entryTime;
            rb.exitNumber = exitCount;
            rb.roundaboutLeft = totalInteriorDelta > 0;
            rb.position = entryPos;
            rb.roadType = type_roundabout;
            if (j < segs.size()) {
                rb.streetName = metas[j].name;
                rb.streetNameSystematic = metas[j].systematic;
                rb.destination = metas[j].destination;
                rb.segmentLength = segs[j].length;
            }
            rb.iconId = iconIdFor(rb.action, rb.exitNumber, rb.roundaboutLeft);
            formatTexts(rb, 1);
            list.append(rb);

            // Advance loop index so next iteration starts after the roundabout
            // Subtract last roundabout segment's length/time? No: cumDist already includes all roundabout segments,
            // so advance i to j - 1 (then loop increments to j, which adds segs[j]!).
            i = j - 1;
            continue;
        }

        // Skip transitions inside an already-entered roundabout
        if (isRoundaboutSegment(prev) && isRoundaboutSegment(next)) continue;

        const int exitBear = segmentExitBearing(prev);
        const int entryBear = segmentEntryBearing(next);
        const int delta = normalizeAngle180(entryBear - exitBear);

        const bool leavingMotorway = isMotorwayLike(prev.item.type) && next.item.type == type_ramp;
        const bool enteringMotorway = prev.item.type == type_ramp && isMotorwayLike(next.item.type);
        const bool sameName = !metas[i].name.isEmpty() && metas[i].name == metas[i + 1].name;
        const bool sameSys = !metas[i].systematic.isEmpty() && metas[i].systematic == metas[i + 1].systematic;
        const bool sameRoad = sameName || sameSys;

        const int branches = countJunctionBranches(graph, junctionPos, prev.item, next.item);
        const bool hasBranches = branches > 1;

        // Trivial bend / way split with no intersection branches and no ramp/motorway transition -> merge silently
        if (!hasBranches && !leavingMotorway && !enteringMotorway && std::abs(delta) < 115) continue;

        const ManeuverAction action = classifyTurn(delta, hasBranches, leavingMotorway, enteringMotorway, sameRoad);
        if (action == ManeuverAction::None) continue;

        Maneuver m;
        m.action = action;
        m.distance = cumDist;
        m.duration = cumTime;
        m.segmentLength = next.length;
        m.streetName = metas[i + 1].name;
        m.streetNameSystematic = metas[i + 1].systematic;
        m.destination = metas[i + 1].destination;
        m.position = junctionPos;
        m.roadType = prev.item.type;
        m.iconId = iconIdFor(m.action);
        formatTexts(m, 1);
        list.append(m);
    }

    // Final arrival maneuver
    Maneuver arrive;
    arrive.action = ManeuverAction::Arrive;
    arrive.distance = result.totalDistance;
    arrive.duration = result.totalTime;
    arrive.position = segs.back().coords.empty() ? Point2i{} : segs.back().coords.back();
    arrive.roadType = segs.back().item.type;
    arrive.iconId = iconIdFor(arrive.action);
    formatTexts(arrive, arrive.distance <= announceThreshold(arrive.roadType).level0 ? 0 : 1);
    list.append(arrive);

    const bool isNewRoute = (result.status == RouteStatus::DoneNew);
    evaluateAnnouncement(list, isNewRoute);

    {
        std::lock_guard lock(m_mutex);
        m_maneuvers = list;
    }

    setStatus(NavigationStatus::Routing);
    emit maneuversUpdated(list);
    if (!list.isEmpty()) emit nextManeuverChanged(list.first());
}

void Navigation::evaluateAnnouncement(QList<Maneuver> &maneuvers, bool isNewRoute) {
    if (maneuvers.isEmpty()) return;
    if (isNewRoute) m_lastAnnounced = {};

    Maneuver &next = maneuvers.first();
    const AnnounceThreshold thresh = announceThreshold(next.roadType);

    int band = 3;
    if (next.distance <= thresh.level0)
        band = 0;
    else if (next.distance <= thresh.level1)
        band = 1;
    else if (next.distance <= thresh.level2)
        band = 2;

    next.announceLevel = band <= 2 ? band : -1;
    formatTexts(next, band);

    const bool sameManeuver =
        m_lastAnnounced.valid && m_lastAnnounced.position == next.position && m_lastAnnounced.action == next.action;

    bool shouldAnnounce = false;
    if (band <= 2) {
        if (!sameManeuver || band < m_lastAnnounced.level) shouldAnnounce = true;
    }
    else if (isNewRoute && !sameManeuver) {
        // Initial far-away route start announcement once
        shouldAnnounce = true;
    }

    if (shouldAnnounce) {
        m_lastAnnounced = {true, next.position, next.action, band};
        if (!next.spokenText.isEmpty()) emit announceRequested(next.spokenText);
    }
}
