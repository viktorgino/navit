#pragma once

#include <cstddef>
#include <vector>

#include <QByteArray>
#include <QPointF>

/** Coordinates of a line, in Mercator units */
using RoutePath = std::vector<QPointF>;

/** Where something is on a route that consists of several paths */
struct RoutePlace {
    std::size_t path = 0;
    std::size_t point = 0; /**< Of the path, the last one before the place */
    QPointF coordinate;    /**< On the line from this point to the next one */

    bool operator==(const RoutePlace &) const = default;
};

/**
 * @brief A route as a band of triangles on the ground
 *
 * The positions are the ones of the middle of the route, and the normals point to its sides. A shader moves the
 * vertices by the current width, so that nothing has to be built again when the map is zoomed.
 *
 * The triangles are in the order of the route: the ones of a bend are between those of the lines before and after it. A
 * part of the route is a range of indices. It is never changed once it is built, so that it can be shared with the
 * thread that renders, which keeps its buffers for as long as it gets the same one. What the vehicle has already driven
 * is hidden by drawing it from a Start.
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
    /**
     * Where to begin with drawing. Only the first line has to be shortened for that: its vertices that are behind the
     * coordinate are moved along the line until they are beside it. By default everything is drawn.
     */
    struct Start {
        quint32 firstIndex = 0; /**< The first one of a line, or the end */
        QPointF coordinate;     /**< On this line, or almost: positions of the core are rounded */
        QPointF direction;      /**< Of this line with a length of 1, or 0 if it is drawn as it is */

        bool operator==(const Start &) const = default;
    };
    /** The number of indices of a line, without the bend. The first two are at its start, the others may be there too
     */
    static constexpr quint32 line_size = 6;
    /** Distance from the origin of a part where the next one begins, the positions are exact to 1/256 of a unit */
    static constexpr double max_part_size = 1 << 16;

    QByteArray vertices;
    QByteArray indices;      /**< 32 bit numbers */
    std::vector<Part> parts; /**< In the order of the route, empty if there is nothing to draw */

    /** @param paths A route may have gaps, so that it consists of several paths */
    explicit RouteRibbon(const std::vector<RoutePath> &paths);

    /** Find where to begin with drawing, so that the ribbon starts at a place. Doesn't depend on its length. */
    Start startAt(const RoutePlace &place) const;

   private:
    std::vector<std::size_t> m_paths; /**< Where the points of each path begin in m_lines */
    std::vector<quint32> m_lines;     /**< The first index of the line from each point, or of the next line there is */
};
