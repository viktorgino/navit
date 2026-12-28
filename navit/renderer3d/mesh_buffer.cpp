#include "mesh_buffer.h"

#include <algorithm>
#include <cmath>
#include <numbers>

void MeshBuffer::setPaint(const QColor &color, float dash) {
    m_paint.color = color.red() << 16 | color.green() << 8 | color.blue();
    m_paint.y = dash;
}

void MeshBuffer::push(const Point &p) {
    Vertex vertex = m_paint;
    vertex.x = p.x;
    vertex.z = -p.y;
    vertex.u = p.u;
    m_vertices.push_back(vertex);
}

void MeshBuffer::addVertex(const QVector3D &position) {
    constexpr uint32_t only[] = {0};
    addTriangles(std::span(&position, 1), only);
}

void MeshBuffer::addTriangles(std::span<const QVector3D> positions, std::span<const uint32_t> indices) {
    const uint32_t first = m_vertices.size();
    for (const QVector3D &p : positions) {
        Vertex vertex = m_paint;
        vertex.x = p.x();
        vertex.y = p.y();
        vertex.z = p.z();
        m_vertices.push_back(vertex);
    }
    for (uint32_t index : indices) m_indices.push_back(first + index);
}

void MeshBuffer::addTriangles(std::span<const std::array<double, 2>> points, std::span<const uint32_t> indices) {
    const uint32_t first = m_vertices.size();
    for (const auto &[x, y] : points) push({x, y});
    for (uint32_t index : indices) m_indices.push_back(first + index);
}

void MeshBuffer::addRectangle(double x0, double y0, double x1, double y1) {
    addQuad({x0, y0}, {x1, y0}, {x1, y1}, {x0, y1});
}

void MeshBuffer::addQuad(const Point &a, const Point &b, const Point &c, const Point &d) {
    if (!isInside(a) || !isInside(b) || !isInside(c) || !isInside(d)) {
        addTriangle(a, b, c);
        addTriangle(a, c, d);
        return;
    }
    const uint32_t first = m_vertices.size();
    for (const Point &p : {a, b, c, d}) push(p);
    m_indices.insert(m_indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

/** Position of a point relative to the four sides of the square, negative on the outside */
static double side_distance(const MeshBuffer::Point &p, int side, double size) {
    switch (side) {
        case 0:
            return p.x;
        case 1:
            return size - p.x;
        case 2:
            return p.y;
        default:
            return size - p.y;
    }
}

void MeshBuffer::addTriangle(const Point &a, const Point &b, const Point &c) {
    /* a triangle can get one more corner for each side */
    std::array<Point, 7> polygon{a, b, c};
    int count = 3;
    for (int side = 0; m_size > 0 && side < 4 && count; side++) {
        const int outside = std::count_if(polygon.begin(), polygon.begin() + count, [&](const Point &p) {
            return side_distance(p, side, m_size) < 0;
        });
        if (outside == 0) continue;
        if (outside == count) return;

        std::array<Point, 7> clipped;
        int clipped_count = 0;
        for (int i = 0; i < count; i++) {
            const Point &p = polygon[i], &q = polygon[(i + 1) % count];
            const double dp = side_distance(p, side, m_size), dq = side_distance(q, side, m_size);
            if (dp >= 0) clipped[clipped_count++] = p;
            if ((dp >= 0) != (dq >= 0)) {
                const double t = dp / (dp - dq);
                Point &cut = clipped[clipped_count++];
                cut = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, static_cast<float>(p.u + (q.u - p.u) * t)};
                /* exactly on the side, so that there are no gaps between tiles */
                if (side < 2)
                    cut.x = side == 0 ? 0 : m_size;
                else
                    cut.y = side == 2 ? 0 : m_size;
            }
        }
        polygon = clipped;
        count = clipped_count;
    }
    const uint32_t first = m_vertices.size();
    for (int i = 0; i < count; i++) push(polygon[i]);
    for (int i = 2; i < count; i++) {
        m_indices.push_back(first);
        m_indices.push_back(first + i - 1);
        m_indices.push_back(first + i);
    }
}

template <typename T>
static QByteArray to_bytes(const std::vector<T> &data) {
    return QByteArray(reinterpret_cast<const char *>(data.data()), data.size() * sizeof(T));
}

QByteArray MeshBuffer::vertexData() const { return to_bytes(m_vertices); }
QByteArray MeshBuffer::indexData() const { return to_bytes(m_indices); }

void RibbonBuilder::addFan(const std::array<double, 2> &center, double from, double to, float u) {
    const int count =
        std::max(1, static_cast<int>(std::ceil(std::abs(to - from) / std::numbers::pi * m_pen.roundSegments - 1e-6)));
    const double radius = m_pen.width / 2;
    const auto at = [&](int i) {
        const double angle = from + (to - from) * i / count;
        return MeshBuffer::Point{center[0] + std::cos(angle) * radius, center[1] + std::sin(angle) * radius, u};
    };
    for (int i = 0; i < count; i++) m_mesh.addTriangle({center[0], center[1], u}, at(i), at(i + 1));
}

void RibbonBuilder::addLine(std::span<const std::array<double, 2>> points, double simplify) {
    m_points.clear();
    for (const auto &p : points) {
        if (!m_points.empty()) {
            const double length = std::hypot(p[0] - m_points.back()[0], p[1] - m_points.back()[1]);
            const bool last = &p == &points.back();
            if (length <= 0) continue;
            /* the ends have to stay where they are, they may be connected to other lines */
            if (length < simplify && !last) continue;
            if (length < simplify && m_points.size() > 1) m_points.pop_back();
        }
        m_points.push_back(p);
    }
    if (m_points.size() < 2) return;

    const bool closed = m_points.size() > 3 && m_points.front() == m_points.back();
    const size_t segments = m_points.size() - 1;
    const double half = m_pen.width / 2;
    const double u_scale = m_pen.patternLength > 0 ? 1 / m_pen.patternLength : 0;

    /* directions of the segments */
    const auto direction = [&](size_t i) {
        const double dx = m_points[i + 1][0] - m_points[i][0], dy = m_points[i + 1][1] - m_points[i][1];
        const double length = std::hypot(dx, dy);
        return std::array<double, 3>{dx / length, dy / length, length};
    };

    /* Offset of the left side at a join, nothing if the bend is too sharp to be mitred */
    const auto miter = [&](const std::array<double, 3> &d0, const std::array<double, 3> &d1,
                           std::array<double, 2> &offset) {
        const double nx = -(d0[1] + d1[1]), ny = d0[0] + d1[0];
        const double length2 = nx * nx + ny * ny;
        /* length of the miter compared to the width is 2 / length */
        if (length2 < 3) return false;
        const double scale = 2 * half / length2;
        offset = {nx * scale, ny * scale};
        /* must not be longer than the segments on the inner side of the bend */
        return std::hypot(offset[0], offset[1]) * 0.6 < std::min(d0[2], d1[2]);
    };

    double along = m_pen.patternOffset;
    std::array<double, 3> previous{};
    for (size_t i = 0; i < segments; i++) {
        const std::array<double, 3> d = direction(i);
        const std::array<double, 2> normal = {-d[1] * half, d[0] * half};
        std::array<double, 2> start = normal, end = normal, offset;

        const bool has_previous = i > 0 || closed;
        if (i == 0 && closed) previous = direction(segments - 1);
        const bool start_mitred = has_previous && miter(previous, d, offset);
        if (start_mitred) start = offset;
        const bool has_next = i + 1 < segments || closed;
        if (has_next && miter(d, direction(i + 1 < segments ? i + 1 : 0), offset)) end = offset;

        const auto &p = m_points[i], &q = m_points[i + 1];
        const float u0 = along * u_scale, u1 = (along + d[2]) * u_scale;
        const MeshBuffer::Point a{p[0] + start[0], p[1] + start[1], u0}, b{p[0] - start[0], p[1] - start[1], u0};
        const MeshBuffer::Point c{q[0] - end[0], q[1] - end[1], u1}, e{q[0] + end[0], q[1] + end[1], u1};
        m_mesh.addQuad(a, b, c, e);

        /* can't be seen at thin lines */
        if (has_previous && !start_mitred && m_pen.roundSegments > 0) {
            /* fill the outer side of the bend */
            const double cross = previous[0] * d[1] - previous[1] * d[0];
            const double side = cross > 0 ? -1 : 1;
            const double from = std::atan2(previous[0] * side, -previous[1] * side);
            double turn = std::atan2(d[0] * side, -d[1] * side) - from;
            if (turn > std::numbers::pi) turn -= 2 * std::numbers::pi;
            if (turn < -std::numbers::pi) turn += 2 * std::numbers::pi;
            addFan(p, from, from + turn, u0);
        }
        if (!closed && m_pen.roundSegments > 0) {
            const double angle = std::atan2(d[1], d[0]);
            if (i == 0) addFan(p, angle + std::numbers::pi / 2, angle + std::numbers::pi * 3 / 2, u0);
            if (i + 1 == segments) addFan(q, angle - std::numbers::pi / 2, angle + std::numbers::pi / 2, u1);
        }
        previous = d;
        along += d[2];
    }
}
