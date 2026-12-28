#include "building_shape.h"

#include <algorithm>
#include <cmath>

/** Nothing is higher, so it must be a mistake in the map */
static constexpr double max_height = 1000;
/** The least that has to be between the floor and the roof */
static constexpr double min_size = 1;
/** A part above the ground whose height isn't known has one floor */
static constexpr double floor_height = 3;

static double usual_height(const QString &kind, std::optional<double> ground) {
    if (kind == QLatin1String("garage")) return 3;
    if (kind == QLatin1String("house")) return 7;
    if (kind == QLatin1String("apartments")) return 15;
    if (kind == QLatin1String("industrial")) return 8;
    if (kind == QLatin1String("church")) return 12; /* its roof, few churches have a tower of their own in the map */
    if (!ground) return 8;
    /* a shed or a garage up to 25 m², a house from 45 m², and what is larger is often a bit higher */
    struct Step {
        double size, height;
    };
    static constexpr Step steps[] = {{25, 3}, {45, 7}, {300, 8}, {1500, 10}};
    const Step *next = std::ranges::upper_bound(steps, *ground, {}, &Step::size);
    if (next == std::begin(steps)) return steps[0].height;
    const Step *last = next - 1;
    if (next == std::end(steps)) return last->height;
    /* whole meters, the roofs of a row of houses would be a pattern of thin lines otherwise */
    return std::round(std::lerp(last->height, next->height, (*ground - last->size) / (next->size - last->size)));
}

BuildingShape BuildingShape::from(const Source &source) {
    const auto valid = [](std::optional<int> value) { return value && *value > 0 && *value <= max_height; };
    BuildingShape ret;
    if (valid(source.min_height)) ret.bottom = *source.min_height;
    if (valid(source.height)) {
        ret.top = *source.height;
        /* one of them is wrong, a building that stands on the ground is more likely than one in the air */
        if (ret.top - ret.bottom < min_size) ret.bottom = 0;
    }
    else {
        ret.top = usual_height(source.kind, source.ground);
        if (ret.bottom > 0) ret.top = std::max(ret.top, ret.bottom + floor_height);
    }
    return ret;
}
