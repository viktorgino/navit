#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "navit_core_export.h"

/** Where the arrows on a lane point to, a lane can have several of them. None if there is no arrow on it. */
using LaneArrows = std::uint16_t;

/** The bits of LaneArrows, from left to right */
struct LaneArrow {
    enum : LaneArrows {
        SharpLeft = 1 << 0,
        Left = 1 << 1,
        SlightLeft = 1 << 2,
        Through = 1 << 3,
        SlightRight = 1 << 4,
        Right = 1 << 5,
        SharpRight = 1 << 6,
        Reverse = 1 << 7,    /**< Back where the vehicle comes from */
        MergeLeft = 1 << 8,  /**< The lane ends, and leads into the one beside it */
        MergeRight = 1 << 9, /**< The same */
    };
    static constexpr int count = 10;
    static constexpr LaneArrows directions = (1 << 7) - 1; /**< The ones that point to a road */
};

/** Whether the vehicle should be on a lane */
enum class LaneAdvice : std::uint8_t {
    Wrong,       /**< It leads somewhere else */
    Possible,    /**< It leads to the right road, but isn't the best one for what comes after it, or it ends there */
    Recommended, /**< It is always the right one */
};

/** A lane before a junction */
struct Lane {
    LaneArrows arrows = 0;
    LaneArrows used = 0; /**< The one of its arrows that the route follows, 0 if it is a wrong lane */
    LaneAdvice advice = LaneAdvice::Wrong;

    bool operator==(const Lane &) const = default;
};

/** All lanes in the direction of the vehicle, from left to right. Doesn't depend on the side where one drives. */
using Lanes = std::vector<Lane>;

/** A junction that is compared with the arrows on the lanes before it */
struct LaneJunction {
    struct Road {
        int angle; /**< From the direction of the vehicle in degrees, -90 is to the left and 90 to the right */
        bool isMinor = false; /**< Like the way to a car park, it often isn't in the arrows */
        bool isRamp = false;
    };

    Road route; /**< Where the vehicle goes. The road that it comes from is something else, see turnsBack */
    std::vector<Road> others; /**< Where it also could go. Roads that lead back don't matter. */
    bool turnsBack = false;   /**< It goes back on the same road */
};

/** What comes so soon after a junction that the driver can't change the lane any more */
struct NextLanes {
    enum class Side { Any, Left, Right };
    Side side = Side::Any;         /**< Where the driver has to be on the road between them */
    std::span<const Lane> lanes{}; /**< Of the next junction, empty if they aren't known */
};

/**
 * @brief Find the lanes that lead to the road of the route
 *
 * The data for the lanes comes from people who have written down the arrows on the road, and it isn't always right. A
 * wrong lane is much worse than none. So the arrows are compared with the roads of the junction: from left to right
 * they have to be in the same order, and about where they point to. The angle alone doesn't tell it, because an exit
 * with an arrow to the left may only turn off by five degrees.
 *
 * @param arrows Of each lane from left to right
 * @return Each lane is Recommended, or Wrong. Empty if the arrows contradict each other or the junction, if several
 * roads could be meant, or if there is only one lane.
 */
NAVIT_CORE_EXPORT Lanes find_lanes(std::span<const LaneArrows> arrows, const LaneJunction &junction);

/**
 * @brief Prefer the lanes that are also right for what comes next
 *
 * The others of the recommended ones become Possible. If nobody can know which one is better, nothing changes.
 */
NAVIT_CORE_EXPORT void prefer_lanes(Lanes &lanes, const NextLanes &next);

/** Whether the driver has to know it: there is a lane that isn't recommended */
NAVIT_CORE_EXPORT bool has_choice(const Lanes &lanes);

/**
 * @brief Whether the lane at this edge of the road is a wrong one
 *
 * If the driver has to turn off to this side soon after the junction, he would believe that he has to do it from one of
 * the other lanes.
 */
NAVIT_CORE_EXPORT bool is_side_wrong(const Lanes &lanes, NextLanes::Side side);

/** The lanes that are shown, the others are left out */
struct LaneRange {
    std::size_t first = 0, count = 0;

    bool operator==(const LaneRange &) const = default;
};

/**
 * @brief Choose lanes that are side by side if there are too many for the screen
 *
 * All lanes that aren't wrong are among them, and if possible one beside them on each side. Who shows them has to say
 * how many are missing on each side.
 *
 * @param most How many can be shown
 * @return Nothing if there are more right ones than that
 */
NAVIT_CORE_EXPORT LaneRange visible_lanes(const Lanes &lanes, std::size_t most);
