#include "core/road_signs.h"

#include <algorithm>
#include <array>

namespace {

constexpr QRgb white = qRgb(255, 255, 255), black = qRgb(0, 0, 0);

constexpr SignColors onWhite{white, black};
/* a bit darker than the real ones where the text couldn't be read well enough otherwise */
constexpr SignColors onBlue{qRgb(0, 92, 168), white}, onGreen{qRgb(0, 104, 55), white}, onRed{qRgb(192, 24, 32), white},
    onYellow{qRgb(255, 204, 0), black};
/** The numbers on the green signs of the British Isles */
constexpr SignColors yellowOnGreen{onGreen.background, qRgb(255, 217, 0)};
constexpr SignColors neutral{qRgb(59, 71, 84), white};

struct Country {
    int id;
    /* for a motorway, a trunk road, a primary road and others, see RoadClass */
    std::array<SignColors, 4> signs;
    std::array<std::optional<SignColors>, 4> shields;
};

/**
 * The colours of all countries, only here. What isn't certain is left out, a wrong colour would be worse than none.
 *
 * Which roads are trunk and primary roads follows OpenStreetMap, like in the maps. In the United Kingdom these are the
 * primary routes (green signs) and the other roads with an A.
 */
constexpr std::array countries{
    /* Germany: the yellow signs of the other roads, and yellow numbers for the federal roads */
    Country{276, {onBlue, onYellow, onYellow, onYellow}, {onBlue, onYellow, onYellow, std::nullopt}},
    /* France */
    Country{250, {onBlue, onGreen, onWhite, onWhite}, {onRed, std::nullopt, std::nullopt, std::nullopt}},
    /* Ireland, both kinds of national roads are green */
    Country{372, {onBlue, onGreen, onGreen, onWhite}, {onBlue, yellowOnGreen, yellowOnGreen, onWhite}},
    /* Italy */
    Country{380, {onGreen, onBlue, onBlue, onBlue}, {onGreen, onBlue, onBlue, onBlue}},
    /* Netherlands */
    Country{528, {onBlue, onBlue, onBlue, onBlue}, {onRed, onYellow, onYellow, std::nullopt}},
    /* Poland */
    Country{616, {onBlue, onGreen, onGreen, onGreen}, {onRed, onRed, onRed, std::nullopt}},
    /* Spain */
    Country{724, {onBlue, onWhite, onWhite, onWhite}, {onBlue, onRed, std::nullopt, std::nullopt}},
    /* Sweden */
    Country{752, {onGreen, onBlue, onBlue, onBlue}, {}},
    /* Switzerland */
    Country{756, {onGreen, onBlue, onBlue, onWhite}, {onRed, onBlue, onBlue, std::nullopt}},
    /* United Kingdom */
    Country{826, {onBlue, onGreen, onWhite, onWhite}, {onBlue, yellowOnGreen, onWhite, onWhite}},
    /* United States */
    Country{840, {onGreen, onGreen, onGreen, onGreen}, {}},
};

const Country *find(int country, RoadClass road) {
    if (road == RoadClass::Unknown) return nullptr;
    const auto found = std::ranges::find(countries, country, &Country::id);
    return found == countries.end() ? nullptr : &*found;
}

std::size_t indexOf(RoadClass road) { return static_cast<std::size_t>(road) - 1; }

}  // namespace

SignColors sign_colors(int country, RoadClass road) {
    const Country *found = find(country, road);
    return found ? found->signs[indexOf(road)] : neutral;
}

std::optional<SignColors> shield_colors(int country, RoadClass road) {
    const Country *found = find(country, road);
    return found ? found->shields[indexOf(road)] : std::nullopt;
}
