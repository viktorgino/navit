#pragma once

#include <functional>
#include <span>
#include <vector>

#include "point2i.h"
extern "C" {
#include "util.h"
}

struct draw_polyline_shape {
    int wi;
    int step;
    int fow;
    int dx, dy;
    int dxw, dyw;
    int l, lscale;
};

/**
 * @brief State of a draw_polyline_as_polygon() run. Can be reused between calls to avoid reallocations.
 */
struct draw_polyline_context {
    PointList res; /**< Resulting polygon */
    struct draw_polyline_shape shape;
    struct draw_polyline_shape prev_shape;

    /* The outline grows on both ends while walking along the line, so its two sides are collected separately. */
    PointList left;  /**< Points in front of the outline, in reverse order */
    PointList right; /**< Points at the back of the outline */
};

/**
 * @brief Convert a polyline with a width at each point to the polygon outlining it
 *
 * @param ctx Receives the polygon in `res`, any previous result is discarded
 * @param pnt Points of the line. Nothing is generated for less than two points.
 * @param widths Line width at each point, at least as many elements as `pnt`
 */
void draw_polyline_as_polygon(draw_polyline_context &ctx, std::span<const Point2i> pnt, std::span<const int> widths);

/**
 * @brief Convert a polyline to polygons that can be drawn, a sharp bend starts a new polygon
 *
 * A polygon can't have the outline of a line that turns by a large angle, so it is split there.
 *
 * @param ctx Scratch space
 * @param pnt Points of the line. Nothing is generated for less than two points.
 * @param widths Line width at each point, at least as many elements as `pnt`
 * @param emit Called for each polygon
 */
void draw_polyline_as_polygon(
    draw_polyline_context &ctx, std::span<const Point2i> pnt, std::span<const int> widths,
    const std::function<void(std::span<const Point2i>)> &emit);
