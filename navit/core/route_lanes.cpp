#include "core/route_lanes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <utility>

#include "core/geometry.h"
#include "core/lane_guidance.h"
#include "core/navigation.h"
#include "core/route.h"
#include "core/street_flags.h"

namespace {

/** In meters. The lines of the roads meet in the middle of a wide junction, so this much can be between the end of the
 * lanes and the place where the other roads begin. It is the same for a road with two carriageways, see
 * find_maneuvers(). */
constexpr int maxLink = 30;

constexpr LaneArrows leftArrows = LaneArrow::SharpLeft | LaneArrow::Left | LaneArrow::SlightLeft;
constexpr LaneArrows rightArrows = LaneArrow::SharpRight | LaneArrow::Right | LaneArrow::SlightRight;

/** A junction with lanes, and where the driver is behind it */
struct Junction {
    std::size_t segment; /**< The last one before it */
    int end;             /**< Where the driver has turned completely, from the start of the route in meters */
    Lanes lanes;
    bool isPassed = false; /**< There is no maneuver */
    int length = 0;        /**< See RouteLanes */
};

class LaneFinder {
   public:
    explicit LaneFinder(const RouteResult &route) : m_route(route), m_segments(route.segments) {}

    std::optional<Junction> find(std::size_t index) const {
        const RouteLanes &known = m_route.lanes[index];
        const std::size_t last = beforeJunction(index);
        if (last + 1 >= m_segments.size()) return std::nullopt;
        std::vector<LaneArrows> arrows;
        for (const Lane &lane : known.lanes) arrows.push_back(lane.arrows);

        Junction ret{.segment = last, .end = m_segments[last + 1].distanceTo, .lanes = {}};
        if (!m_segments[last].isRoundabout() && m_segments[last + 1].isRoundabout()) {
            const std::optional<LaneJunction> roundabout = atRoundabout(last + 1, ret.end);
            if (!roundabout) return std::nullopt;
            ret.lanes = find_lanes(arrows, *roundabout);
        }
        else if (const RouteManeuver *turn = turnAt(last)) {
            ret.end = m_segments[turn->segment + 1].distanceTo + turn->lengthInside;
            ret.lanes = find_lanes(arrows, atTurn(*turn, last, ret.end));
        }
        else {
            const std::size_t end = endOfJunction(last);
            const LaneJunction junction{.route = roadTo(last, last + 1), .others = roadsBetween(last, end)};
            if (std::abs(roadTo(last, end + 1).angle - junction.route.angle) >= 45) return std::nullopt;
            if (!hasAllRoads(arrows, junction)) return std::nullopt;
            ret.lanes = find_lanes(arrows, junction);
            if (!has_choice(ret.lanes)) return std::nullopt;
            ret.isPassed = true;
        }
        if (ret.lanes.empty()) return std::nullopt;
        ret.length = m_segments[last].distanceTo + m_segments[last].length - m_segments[beginOf(index)].distanceTo;
        return ret;
    }

   private:
    const RouteResult &m_route;
    const std::vector<RouteSegment> &m_segments;

    /** The last segment before the other side of a junction. It is wide if the road that is crossed has two
     * carriageways.
     */
    std::size_t endOfJunction(std::size_t last) const {
        std::size_t ret = last;
        for (int length = 0; ret + 2 < m_segments.size() && !m_segments[ret + 1].isRoundabout(); ret++) {
            length += m_segments[ret + 1].length;
            if (length > maxLink) break;
        }
        return ret;
    }

    /** @brief Get the maneuver at a junction, `nullptr` if the driver only goes on. In the middle of a wide one is also
     * there: who turns off to the other side has to cross the first carriageway. */
    const RouteManeuver *turnAt(std::size_t last) const {
        const std::size_t end = endOfJunction(last);
        for (auto it = std::ranges::lower_bound(m_route.maneuvers, last, {}, &RouteManeuver::segment);
             it != m_route.maneuvers.end() && it->segment <= end; ++it) {
            const bool isPlace = it->action == ManeuverAction::Waypoint || it->action == ManeuverAction::Arrive;
            if (!it->onlyTurnAround && !isPlace && it->action != ManeuverAction::RoundaboutExit) return &*it;
        }
        return nullptr;
    }

    static bool hasExit(const RouteSegment &segment) {
        return std::ranges::any_of(segment.branches, &RouteBranch::isDrivable);
    }

    /** @brief Get the first segment that has as many lanes, without another junction between them */
    std::size_t beginOf(std::size_t index) const {
        const std::vector<RouteLanes> &known = m_route.lanes;
        while (index > 0 && known[index - 1].segment + 1 == known[index].segment &&
               known[index - 1].lanes.size() == known[index].lanes.size() &&
               !hasExit(m_segments[known[index - 1].segment]))
            index--;
        return known[index].segment;
    }

    /** The lanes can end some meters before the junction where the driver needs them */
    std::size_t beforeJunction(std::size_t index) const {
        std::size_t ret = m_route.lanes[index].segment;
        const bool isLast = index + 1 == m_route.lanes.size();
        for (int length = 0; !hasExit(m_segments[ret]);) {
            const std::size_t next = ret + 1;
            /* nobody can drive into the wrong direction there */
            if (next < m_segments.size() && m_segments[next].isRoundabout() && !m_segments[ret].isRoundabout()) break;
            if (next + 1 >= m_segments.size() || m_segments[next].legIndex != m_segments[ret].legIndex ||
                (!isLast && m_route.lanes[index + 1].segment == next))
                return m_segments.size();
            length += m_segments[next].length;
            if (length > maxLink) return m_segments.size();
            ret = next;
        }
        return ret;
    }

    /** @brief Get the other roads at the end of the segments, as they are seen by who comes to the first of them */
    std::vector<LaneJunction::Road> roadsBetween(std::size_t first, std::size_t last) const {
        const int before = bearing_at_end(m_segments[first].coords);
        std::vector<LaneJunction::Road> ret;
        for (std::size_t i = first; i <= last; i++) {
            for (const RouteBranch &branch : m_segments[i].branches) {
                if (!branch.isDrivable) continue;
                ret.push_back(
                    {.angle = normalize_angle(branch.bearing - before),
                     .isMinor = is_minor_road(branch.type),
                     .isRamp = branch.type == type_ramp});
            }
        }
        return ret;
    }

    LaneJunction::Road roadTo(std::size_t before, std::size_t target) const {
        return {
            .angle = normalize_angle(
                bearing_at_begin(m_segments[target].coords) - bearing_at_end(m_segments[before].coords)),
            .isRamp = m_segments[target].item.type == type_ramp};
    }

    /** @param end Behind all bends of the turn, there can be several over a wide road */
    LaneJunction atTurn(const RouteManeuver &maneuver, std::size_t last, int end) const {
        std::size_t target = last + 1;
        while (target + 1 < m_segments.size() && m_segments[target].distanceTo < end) target++;
        return {
            .route = roadTo(last, target),
            .others = roadsBetween(last, target - 1),
            .turnsBack = maneuver.action == ManeuverAction::UTurnLeft || maneuver.action == ManeuverAction::UTurnRight};
    }

    /** @brief Whether there are roads for the arrows that aren't the one of the route. Otherwise they may be meant for
     * the next junction. */
    static bool hasAllRoads(const std::vector<LaneArrows> &lanes, const LaneJunction &junction) {
        LaneArrows all = 0;
        for (const LaneArrows lane : lanes) all |= lane;
        const auto has = [&](LaneArrows arrows, int side) {
            return !(all & arrows) || std::ranges::any_of(junction.others, [&](const LaneJunction::Road &road) {
                return side * road.angle > side * junction.route.angle;
            });
        };
        return has(leftArrows, -1) && has(rightArrows, 1);
    }

    /**
     * @brief Get the roads of a roundabout as if it was a crossing
     *
     * The one of the route has the direction of the maneuver. The others aren't on the route, so nothing is known of
     * them but where they are on the circle. That is enough to tell which ones are to the left and to the right.
     *
     * @param first The first segment in it
     * @param[in,out] end From its entry to its exit
     * @return Nothing if it isn't known completely
     */
    std::optional<LaneJunction> atRoundabout(std::size_t first, int &end) const {
        const auto roundabout = std::ranges::find(m_route.roundabouts, first, &RouteRoundabout::firstSegment);
        if (roundabout == m_route.roundabouts.end() || roundabout->line.empty() ||
            roundabout->line.front() != roundabout->line.back())
            return std::nullopt;
        std::size_t exit = first;
        while (exit < m_segments.size() && m_segments[exit].isRoundabout()) exit++;
        const auto here = std::ranges::equal_range(m_route.maneuvers, first - 1, {}, &RouteManeuver::segment);
        const auto entry = std::ranges::find(here, ManeuverAction::RoundaboutExit, &RouteManeuver::action);
        if (exit == m_segments.size() || entry == here.end()) return std::nullopt;

        const double length = polyline_length(m_route.pro, roundabout->line);
        const int driven = m_segments[exit].distanceTo - m_segments[first].distanceTo;
        std::vector<int> exits = roundabout->exits;
        const auto own = std::ranges::min_element(exits, {}, [&](int exit) { return std::abs(exit - driven); });
        const auto ownIndex = own - exits.begin();
        /* If the carriageways of the road before it are separated, the last exit is the way back. And they are some
         * meters beside the middle of the road then, so the whole circle isn't the way from there to there. */
        const bool isSeparated = (m_segments[first - 1].flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0;
        if (isSeparated && !exits.empty() && ownIndex + 1 < std::ssize(exits)) exits.pop_back();
        const double begin = isSeparated ? -120 : -180;

        const int side = entry->roundaboutLeft ? 1 : -1, turn = side * entry->roundaboutTurn;
        LaneJunction ret{.route = {.angle = entry->roundaboutTurn}, .others = {}};
        for (std::ptrdiff_t i = 0; i < std::ssize(exits); i++) {
            if (i == ownIndex) continue;
            const int angle = static_cast<int>(std::lround(begin + (180 - begin) * exits[i] / length));
            /* the order is certain, the angle isn't */
            ret.others.push_back(
                {.angle = side * (i < ownIndex ? std::min(angle, turn - 1) : std::max(angle, turn + 1))});
        }
        end += driven;
        return ret;
    }
};

}  // namespace

bool is_minor_road(ItemType type) {
    switch (type) {
        case type_street_service:
        case type_street_parking_lane:
        case type_track:
        case type_track_paved:
        case type_track_gravelled:
        case type_track_unpaved:
        case type_track_ground:
        case type_track_grass:
        case type_street_pedestrian:
            return true;
        default:
            return false;
    }
}

NextLanes::Side side_of(const RouteManeuver &maneuver) {
    using enum ManeuverAction;
    switch (maneuver.action) {
        case SlightLeft:
        case Left:
        case SharpLeft:
        case KeepLeft:
        case ExitLeft:
        case UTurnLeft:
            return NextLanes::Side::Left;
        case SlightRight:
        case Right:
        case SharpRight:
        case KeepRight:
        case ExitRight:
        case UTurnRight:
            return NextLanes::Side::Right;
        case RoundaboutExit:
            /* on two lanes, who goes nearly straight on can use both */
            if (std::abs(maneuver.roundaboutTurn) < 45) return NextLanes::Side::Any;
            return maneuver.roundaboutTurn < 0 ? NextLanes::Side::Left : NextLanes::Side::Right;
        default:
            return NextLanes::Side::Any;
    }
}

std::vector<RouteLanes> find_route_lanes(const RouteResult &route) {
    std::vector<RouteLanes> ret;
    if (route.lanes.empty()) return ret;
    const LaneFinder finder(route);
    std::optional<Junction> next;
    /* from the end, because the lanes depend on the ones of the next junction */
    for (std::size_t i = route.lanes.size(); i-- > 0;) {
        std::optional<Junction> junction = finder.find(i);
        if (!junction || (next && junction->segment >= next->segment)) continue;
        /* The lanes inside of a roundabout are other ones than those before it, and nobody knows how they go on */
        const std::vector<RouteSegment> &segments = route.segments;
        if (!segments[junction->segment + 1].isRoundabout()) {
            const auto maneuver = std::ranges::find_if(
                std::ranges::lower_bound(route.maneuvers, junction->segment, {}, &RouteManeuver::segment),
                route.maneuvers.end(), [&](const RouteManeuver &m) { return m.distanceTo > junction->end; });
            const auto isSoon = [&](int distance) { return distance - junction->end <= Navigation::maxCombined; };
            const int nextLanes = next ? segments[next->segment + 1].distanceTo : route.totalDistance;
            if (next && isSoon(nextLanes) && (maneuver == route.maneuvers.end() || nextLanes <= maneuver->distanceTo))
                prefer_lanes(junction->lanes, {.lanes = next->lanes});
            else if (maneuver != route.maneuvers.end() && isSoon(maneuver->distanceTo))
                prefer_lanes(junction->lanes, {.side = side_of(*maneuver)});
        }
        ret.push_back(
            {.segment = junction->segment,
             .lanes = junction->lanes,
             .isPassed = junction->isPassed,
             .length = junction->length});
        next = std::move(junction);
    }
    std::ranges::reverse(ret);
    return ret;
}
