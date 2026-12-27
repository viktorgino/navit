#include "core/lane_guidance.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <optional>

namespace {

/* All of these are in degrees. */

/** Where each of the arrows points to if it is painted for a usual crossing */
constexpr std::array<int, 7> usualAngles{-135, -90, -45, 0, 45, 90, 135};
constexpr int through = 3; /**< Index of the arrow ahead */

/** What it costs if a road has no arrow, or an arrow no road. Both together are more than an arrow to the left at an
 * exit that hardly turns off, so that is still found. */
constexpr int withoutPartner = 70, minorWithoutPartner = 35;
/** How far an arrow to one side may point to a road on the other side. The main road may bend where another road
 * begins, so only the order counts then. */
constexpr int otherSide = 20;
/** How far a road may be from straight on if the arrow is ahead */
constexpr int maxThrough = 60;
/** From here on the vehicle turns around, the same as for the maneuvers */
constexpr int turnsBack = 150;
/** How much worse any other way to understand the arrows has to be */
constexpr int clearlyWorse = 25;

constexpr int never = 100000;

int costOf(int arrow, int angle) {
    if (arrow < through && angle > otherSide) return never;
    if (arrow > through && angle < -otherSide) return never;
    if (arrow == through && std::abs(angle) > maxThrough) return never;
    return std::abs(angle - usualAngles[arrow]);
}

/** The arrows of all lanes and the roads, both from left to right */
struct Matching {
    std::vector<int> arrows; /**< Indexes into usualAngles */
    std::vector<LaneJunction::Road> roads;

    /**
     * @brief What it costs to give each arrow a road without changing their order
     *
     * @param arrow The one that has to belong to the route, or nothing if the route mustn't have any
     */
    int cost(std::size_t route, std::optional<std::size_t> arrow) const {
        /* costs[i]: of the first i arrows and all roads until now */
        std::vector<int> costs(arrows.size() + 1);
        for (std::size_t i = 1; i <= arrows.size(); i++)
            costs[i] = arrow && *arrow == i - 1 ? never : costs[i - 1] + withoutPartner;
        for (std::size_t r = 0; r < roads.size(); r++) {
            std::vector<int> next(costs.size());
            const int alone = r == route && arrow ? never : roads[r].isMinor ? minorWithoutPartner : withoutPartner;
            next[0] = costs[0] + alone;
            for (std::size_t i = 1; i < costs.size(); i++) {
                const bool isUsed = arrow && *arrow == i - 1;
                const bool canMeet = r == route ? isUsed : !isUsed;
                next[i] = std::min(costs[i] + alone, next[i - 1] + (isUsed ? never : withoutPartner));
                if (canMeet) next[i] = std::min(next[i], costs[i - 1] + costOf(arrows[i - 1], roads[r].angle));
            }
            costs = std::move(next);
        }
        return costs.back();
    }
};

/** Whether no two lanes would have to cross each other. A lane without an arrow, or one that ends, goes ahead. */
bool isInOrder(std::span<const LaneArrows> lanes) {
    int last = 0;
    for (const LaneArrows lane : lanes) {
        LaneArrows arrows = lane & LaneArrow::directions;
        if (!arrows && (lane & LaneArrow::Reverse)) continue;
        if (!arrows) arrows = LaneArrow::Through;
        if (std::countr_zero(arrows) < last) return false;
        last = std::bit_width(arrows) - 1;
    }
    return true;
}

/** @return The arrow that leads to the road of the route, 0 if that isn't clear */
LaneArrows findArrow(LaneArrows all, const LaneJunction &junction) {
    if (junction.turnsBack || std::abs(junction.route.angle) >= turnsBack) return all & LaneArrow::Reverse;
    Matching matching;
    for (int i = 0; i < static_cast<int>(usualAngles.size()); i++) {
        if (all & (1 << i)) matching.arrows.push_back(i);
    }
    /* nobody expects an arrow for the way back */
    std::ranges::copy_if(junction.others, std::back_inserter(matching.roads), [](const LaneJunction::Road &road) {
        return std::abs(road.angle) < turnsBack;
    });
    std::ranges::sort(matching.roads, {}, &LaneJunction::Road::angle);
    const auto place = std::ranges::upper_bound(matching.roads, junction.route.angle, {}, &LaneJunction::Road::angle);
    const auto route = static_cast<std::size_t>(place - matching.roads.begin());
    matching.roads.insert(place, junction.route);

    int best = never, second = matching.cost(route, std::nullopt);
    std::size_t found = 0;
    for (std::size_t i = 0; i < matching.arrows.size(); i++) {
        const int cost = matching.cost(route, i);
        if (cost < best) {
            second = std::min(second, best);
            best = cost;
            found = i;
        }
        else
            second = std::min(second, cost);
    }
    if (best >= never || second < best + clearlyWorse) return 0;
    const int arrow = matching.arrows[found], angle = junction.route.angle;
    /* The order alone isn't enough for roads that hardly turn off: the road ahead has to be the one that goes straight
     * on. Only a slip road can also begin where the main road bends. */
    const auto isStraighter = [&](const LaneJunction::Road &road) { return std::abs(road.angle) <= std::abs(angle); };
    if (arrow == through) {
        if (std::ranges::any_of(junction.others, [&](const LaneJunction::Road &road) {
                return !road.isMinor && !road.isRamp && isStraighter(road);
            }))
            return 0;
    }
    else if (std::abs(angle) < maxThrough) {
        const auto isAhead = [&](const LaneJunction::Road &road) {
            return !road.isMinor && std::abs(road.angle) <= maxThrough &&
                   (arrow < through ? road.angle > angle : road.angle < angle);
        };
        const auto ahead = std::ranges::find_if(junction.others, isAhead);
        if (std::abs(angle) < otherSide) {
            if (ahead == junction.others.end()) return 0;
            /* two roads that separate, none of them goes straight on */
            const bool isSplit = matching.arrows.size() == 2 && matching.arrows.front() < through &&
                                 matching.arrows.back() > through && matching.roads.size() == 2 &&
                                 ahead->angle * angle < 0;
            if (!(all & LaneArrow::Through) && !isSplit) return 0;
        }
        if ((all & LaneArrow::Through) && !junction.route.isRamp &&
            std::ranges::any_of(
                junction.others, [&](const LaneJunction::Road &road) { return isAhead(road) && !isStraighter(road); }))
            return 0;
    }
    return static_cast<LaneArrows>(1 << arrow);
}

}  // namespace

Lanes find_lanes(std::span<const LaneArrows> arrows, const LaneJunction &junction) {
    if (arrows.size() < 2 || !isInOrder(arrows)) return {};
    LaneArrows all = 0;
    for (const LaneArrows lane : arrows) all |= lane;
    const LaneArrows used = findArrow(all, junction);
    if (!used) return {};

    Lanes ret;
    for (const LaneArrows lane : arrows) {
        const bool fits = (lane & used) != 0;
        ret.push_back(
            {.arrows = lane,
             .used = fits ? used : LaneArrows(0),
             .advice = fits ? LaneAdvice::Recommended : LaneAdvice::Wrong});
    }
    if (used != LaneArrow::Through) return ret;
    /* a lane without an arrow usually goes ahead, and one that ends leads into one that does */
    for (std::size_t i = 0; i < ret.size(); i++) {
        const auto leadsInto = [&](LaneArrows arrow, std::size_t other) {
            return ret[i].arrows == arrow && other < ret.size() && ret[other].used;
        };
        if (!ret[i].arrows || leadsInto(LaneArrow::MergeLeft, i - 1) || leadsInto(LaneArrow::MergeRight, i + 1))
            ret[i].advice = LaneAdvice::Possible;
    }
    return ret;
}

void prefer_lanes(Lanes &lanes, const NextLanes &next) {
    const auto isRight = [](const Lane &lane) { return lane.advice == LaneAdvice::Recommended; };
    std::vector<Lane *> right;
    for (Lane &lane : lanes) {
        if (isRight(lane)) right.push_back(&lane);
    }
    if (right.size() < 2) return;

    std::vector<bool> keep(right.size(), true);
    if (next.lanes.size() == right.size() && std::ranges::any_of(next.lanes, isRight)) {
        /* each lane goes on */
        for (std::size_t i = 0; i < right.size(); i++) keep[i] = isRight(next.lanes[i]);
    }
    else {
        /* Lanes begin or end between the junctions and nobody knows on which side, but the outer ones are always
         * right */
        NextLanes::Side side = next.side;
        std::size_t count = 1;
        if (!next.lanes.empty()) {
            count = static_cast<std::size_t>(std::ranges::count_if(next.lanes, isRight));
            const bool first = isRight(next.lanes.front()), last = isRight(next.lanes.back());
            if (first != last) side = first ? NextLanes::Side::Left : NextLanes::Side::Right;
        }
        if (side == NextLanes::Side::Any || count == 0 || count >= right.size()) return;
        for (std::size_t i = 0; i < right.size(); i++)
            keep[i] = side == NextLanes::Side::Left ? i < count : i >= right.size() - count;
    }
    for (std::size_t i = 0; i < right.size(); i++) {
        if (!keep[i]) right[i]->advice = LaneAdvice::Possible;
    }
}

bool has_choice(const Lanes &lanes) {
    return std::ranges::any_of(lanes, [](const Lane &lane) { return lane.advice != LaneAdvice::Recommended; });
}

bool is_side_wrong(const Lanes &lanes, NextLanes::Side side) {
    if (lanes.empty() || side == NextLanes::Side::Any) return false;
    return (side == NextLanes::Side::Left ? lanes.front() : lanes.back()).advice == LaneAdvice::Wrong;
}

LaneRange visible_lanes(const Lanes &lanes, std::size_t most) {
    if (lanes.size() <= most) return {.first = 0, .count = lanes.size()};
    const auto isRight = [](const Lane &lane) { return lane.advice != LaneAdvice::Wrong; };
    const auto first = std::ranges::find_if(lanes, isRight);
    if (first == lanes.end()) return {};
    const auto last = std::ranges::find_if(lanes.rbegin(), lanes.rend(), isRight).base();
    const auto count = static_cast<std::size_t>(last - first);
    if (count > most) return {};
    /* the same number on both sides, but not beyond the edge of the road */
    const auto begin = static_cast<std::size_t>(first - lanes.begin());
    const std::size_t before = std::min((most - count) / 2, begin);
    return {.first = std::min(begin - before, lanes.size() - most), .count = most};
}
