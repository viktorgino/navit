#pragma once

#include <vector>

#include <QByteArray>
#include <QPointF>

/** Coordinates of a line, in Mercator units */
using RoutePath = std::vector<QPointF>;

/**
 * @brief A route as a band of triangles on the ground
 *
 * The positions are the ones of the middle of the route, and the normals point to its sides. A shader moves the
 * vertices by the current width, so that nothing has to be built again when the map is zoomed.
 *
 * The triangles are in the order of the route: the ones of a bend are between those of the lines before and after it. A
 * part of the route is a range of indices. It is never changed once it is built, so that it can be shared with the
 * thread that renders, which keeps its buffers for as long as it gets the same one.
 */
struct RouteRibbon {
    struct Vertex {
        float x, z;   /**< On the ground, x points east and z points south */
        float nx, nz; /**< To the side with a length of 1, or 0 in the middle of a bend */
    };
    /** Its positions are relative to its own origin. A long route needs several of them to be exact at its end. */
    struct Part {
        QPointF origin;
        quint32 firstIndex = 0;
        quint32 indexCount = 0;
    };
    /** Distance from the origin of a part where the next one begins, the positions are exact to 1/256 of a unit */
    static constexpr double max_part_size = 1 << 16;

    QByteArray vertices;
    QByteArray indices;      /**< 32 bit numbers */
    std::vector<Part> parts; /**< In the order of the route, empty if there is nothing to draw */

    /** @param paths A route may have gaps, so that it consists of several paths */
    explicit RouteRibbon(const std::vector<RoutePath> &paths);
};
