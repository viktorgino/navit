#pragma once

#include <array>
#include <vector>

#include <QByteArray>
#include <QByteArrayList>

#include "core/lane_guidance.h"

/** Lanes as a short text, like in OpenStreetMap: "L;T|T|R" is a lane to the left and ahead, one ahead and one to the
 * right */
namespace LaneText {

/** From left to right: sharp left, left, slightly left, through and so on, then reverse and the ends of lanes */
inline constexpr std::array<const char *, LaneArrow::count> names{"SL", "L",  "sl", "T",  "sr",
                                                                  "R",  "SR", "U",  "ml", "mr"};

inline std::vector<LaneArrows> parse(const QByteArray &text) {
    std::vector<LaneArrows> ret;
    for (const QByteArray &lane : text.split('|')) {
        LaneArrows arrows = 0;
        for (const QByteArray &arrow : lane.split(';')) {
            for (std::size_t i = 0; i < names.size(); i++) {
                if (arrow == names[i]) arrows |= static_cast<LaneArrows>(1 << i);
            }
        }
        ret.push_back(arrows);
    }
    return ret;
}

inline QByteArray of(LaneArrows arrows) {
    QByteArrayList ret;
    for (std::size_t i = 0; i < names.size(); i++) {
        if (arrows & (1 << i)) ret << names[i];
    }
    return ret.join(';');
}

/** The recommended lanes begin with a '*' and the possible ones with a '?' */
inline QByteArray of(const Lanes &lanes) {
    QByteArrayList ret;
    for (const Lane &lane : lanes) {
        const char *advice = lane.advice == LaneAdvice::Recommended ? "*"
                             : lane.advice == LaneAdvice::Possible  ? "?"
                                                                    : "";
        ret << advice + of(lane.arrows);
    }
    return ret.join('|');
}

/** The other way round */
inline Lanes lanes(const QByteArray &text) {
    Lanes ret;
    for (QByteArray lane : text.split('|')) {
        LaneAdvice advice = LaneAdvice::Wrong;
        if (lane.startsWith('*')) advice = LaneAdvice::Recommended;
        if (lane.startsWith('?')) advice = LaneAdvice::Possible;
        if (advice != LaneAdvice::Wrong) lane.remove(0, 1);
        const LaneArrows arrows = parse(lane).front();
        ret.push_back(
            {.arrows = arrows, .used = advice == LaneAdvice::Wrong ? LaneArrows(0) : arrows, .advice = advice});
    }
    return ret;
}

/** As if one looked at it in a mirror, for traffic on the other side of the road */
inline LaneArrows mirror(LaneArrows arrows) {
    constexpr std::array<int, LaneArrow::count> other{6, 5, 4, 3, 2, 1, 0, 7, 9, 8};
    LaneArrows ret = 0;
    for (std::size_t i = 0; i < other.size(); i++) {
        if (arrows & (1 << i)) ret |= static_cast<LaneArrows>(1 << other[i]);
    }
    return ret;
}

}  // namespace LaneText
