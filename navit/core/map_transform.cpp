/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "core/map_transform.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <numbers>

/**
 * The factors of the matrix are multiplied by a power of two, they would lose too much precision as integers
 * otherwise. More than this could overflow with big coordinates.
 */
static constexpr int matrix_shift = 5;

/* Range of depths that can be seen, in the units of the matrix */
static constexpr int near_depth = 1 << matrix_shift;
static constexpr int far_depth = 300 * near_depth;

static int to_int(long long value) { return static_cast<int>(std::clamp<long long>(value, INT_MIN, INT_MAX)); }

Transform::Transform(const MapCoord &center, long scale, int yaw)
    : m_center(center), m_scale(scale / 16.0), m_yaw(yaw) {
    update();
}

void Transform::setProjection(projection pro) {
    m_center.point = convert_projection(m_center.point, m_center.pro, pro);
    m_center.pro = pro;
}

void Transform::setScale(long scale) {
    m_scale = std::max(scale, 1L) / 16.0;
    update();
}

void Transform::setYaw(int yaw) {
    m_yaw = yaw;
    update();
}

void Transform::setPitch(int pitch) {
    m_pitch = pitch;
    update();
}

void Transform::setDistance(int distance) {
    m_distance = distance;
    update();
}

void Transform::setScreenSize(int width, int height) {
    m_width = width;
    m_height = height;
    m_screen_center = {width / 2, height / 2};
}

void Transform::setScreenCenter(Point2i center) { m_screen_center = center; }

bool Transform::isOnScreen(Point2i p, int border) const {
    return p.x >= border && p.x <= m_width - border && p.y >= border && p.y <= m_height - border;
}

void Transform::update() {
    m_scale_shift = 0;
    m_order = 14;
    for (int scale = m_scale; scale > 1; scale >>= 1) {
        m_scale_shift++;
        m_order--;
    }
    if (m_scale < 1) {
        for (int scale = 1.0 / m_scale; scale > 1; scale >>= 1) m_order++;
    }

    const double yaw = -std::numbers::pi * m_yaw / 180, pitch = -std::numbers::pi * m_pitch / 180;
    const double yc = std::cos(yaw), ys = std::sin(yaw), pc = std::cos(pitch), ps = std::sin(pitch);
    const double factor = (1 << matrix_shift) * (1 << m_scale_shift) / m_scale;
    const double matrix[3][3] = {{yc, ys, 0}, {pc * ys, -pc * yc, -ps}, {ps * ys, -ps * yc, pc}};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m_matrix[i][j] = static_cast<int>(matrix[i][j] * factor);
    }

    /* the inverse of what is really used, not of the exact matrix */
    const auto &m = m_matrix;
    const auto cofactor = [&](int i, int j) {
        const int a = (i + 1) % 3, b = (i + 2) % 3, c = (j + 1) % 3, d = (j + 2) % 3;
        return static_cast<double>(m[a][c]) * m[b][d] - static_cast<double>(m[a][d]) * m[b][c];
    };
    const double determinant = m[0][0] * cofactor(0, 0) + m[0][1] * cofactor(0, 1) + m[0][2] * cofactor(0, 2);
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m_inverse[i][j] = cofactor(j, i) / determinant;
    }
}

Transform::Rotated Transform::rotate(Point2i coord) const {
    const long long x = (static_cast<long long>(coord.x) - m_center.point.x) >> m_scale_shift;
    const long long y = (static_cast<long long>(coord.y) - m_center.point.y) >> m_scale_shift;
    return {
        x * m_matrix[0][0] + y * m_matrix[0][1], x * m_matrix[1][0] + y * m_matrix[1][1],
        x * m_matrix[2][0] + y * m_matrix[2][1] + (m_pitch ? static_cast<long long>(m_distance) << matrix_shift : 0)};
}

/** The place that is shown at a point of the screen in a depth, relative to the center */
Transform::Vector Transform::unproject(Point2i screen, double depth) const {
    const double v[] = {
        (screen.x - m_screen_center.x) * depth / m_distance, (screen.y - m_screen_center.y) * depth / m_distance,
        depth - (static_cast<double>(m_distance) * (1 << matrix_shift))};
    const auto row = [&](int i) { return v[0] * m_inverse[i][0] + v[1] * m_inverse[i][1] + v[2] * m_inverse[i][2]; };
    return {row(0), row(1), row(2)};
}

Point2i Transform::fromPlane(const Vector &v) const {
    const double factor = 1 << m_scale_shift;
    return {
        to_int(static_cast<long long>(v.x * factor + m_center.point.x)),
        to_int(static_cast<long long>(v.y * factor + m_center.point.y))};
}

std::optional<Point2i> Transform::toMap(Point2i screen) const {
    if (!m_pitch) {
        const double x = screen.x - m_screen_center.x, y = screen.y - m_screen_center.y;
        const double factor = 1 << matrix_shift;
        return fromPlane(
            {(x * m_inverse[0][0] + y * m_inverse[0][1]) * factor, (x * m_inverse[1][0] + y * m_inverse[1][1]) * factor,
             0});
    }
    const Vector near_point = unproject(screen, near_depth), far_point = unproject(screen, far_depth);
    if (near_point.z == far_point.z) return std::nullopt;
    const double q = -near_point.z / (far_point.z - near_point.z);
    if (!(q >= 0 && q <= 1)) return std::nullopt;
    return fromPlane(
        {near_point.x + q * (far_point.x - near_point.x), near_point.y + q * (far_point.y - near_point.y), 0});
}

CoordRect Transform::visibleArea() const {
    const Point2i corners[] = {{0, 0}, {m_width, 0}, {m_width, m_height}, {0, m_height}};
    CoordRect ret;
    if (!m_pitch) {
        for (const Point2i &corner : corners) ret.extend(*toMap(corner));
        return ret;
    }

    /* where the edges of the space that can be seen meet the ground */
    Vector v[8];
    for (int i = 0; i < 4; i++) {
        v[i] = unproject(corners[i], near_depth);
        v[i + 4] = unproject(corners[i], far_depth);
    }
    const auto add_edge = [&](const Vector &a, const Vector &b) {
        if (a.z == b.z) return;
        const double q = -a.z / (b.z - a.z);
        if (q >= 0 && q <= 1) ret.extend(fromPlane({a.x + q * (b.x - a.x), a.y + q * (b.y - a.y), 0}));
    };
    for (int i = 0; i < 4; i++) {
        add_edge(v[i], v[(i + 1) % 4]);
        add_edge(v[i + 4], v[(i + 1) % 4 + 4]);
        add_edge(v[i], v[i + 4]);
    }
    /* it isn't on the ground at all */
    if (ret.isEmpty()) ret = CoordRect::at({0, 0});
    return ret;
}

void Transform::toScreen(
    projection pro, std::span<const Point2i> coords, PointList &result, int min_distance, int width,
    std::vector<int> *widths) const {
    result.clear();
    result.reserve(coords.size());
    if (widths) {
        widths->clear();
        widths->reserve(coords.size());
    }

    const auto add = [&](const Rotated &r, bool can_skip) {
        Point2i p = m_screen_center;
        if (m_pitch) {
            p.x = to_int(p.x + r.x * m_distance / r.z);
            p.y = to_int(p.y + r.y * m_distance / r.z);
        }
        else {
            p.x = to_int(p.x + (r.x >> matrix_shift));
            p.y = to_int(p.y + (r.y >> matrix_shift));
        }
        if (can_skip && min_distance && !result.empty() &&
            std::abs(p.x - result.back().x) + std::abs(p.y - result.back().y) < min_distance)
            return;
        result.push_back(p);
        if (widths)
            widths->push_back(
                m_pitch ? static_cast<int>(static_cast<long long>(width) * (m_distance << matrix_shift) / r.z) : width);
    };
    /* the place between two coordinates that is as close as it can be seen */
    const auto cut = [](const Rotated &a, const Rotated &b) {
        const float t = (static_cast<float>(near_depth) - a.z) / (b.z - a.z);
        return Rotated{
            static_cast<long long>(a.x + (b.x - a.x) * t), static_cast<long long>(a.y + (b.y - a.y) * t), near_depth};
    };

    std::optional<Rotated> previous;
    for (size_t i = 0; i < coords.size(); i++) {
        const Rotated current = rotate(convert_projection(coords[i], pro, m_center.pro));
        /* the ends of a line and of the outline of an area are never skipped */
        const auto can_skip = [&](size_t n) { return n > 0 && n + 1 < coords.size() && coords[n + 1] != coords[0]; };
        const bool visible = !m_pitch || current.z >= near_depth;
        const bool was_visible = previous && (!m_pitch || previous->z >= near_depth);
        if (previous && visible != was_visible) add(cut(current, *previous), i > 0 && can_skip(visible ? i - 1 : i));
        if (visible) add(current, can_skip(i));
        previous = current;
    }
}

std::optional<Point2i> Transform::toScreen(projection pro, Point2i coord) const {
    const Rotated r = rotate(convert_projection(coord, pro, m_center.pro));
    if (!m_pitch)
        return Point2i{
            to_int(m_screen_center.x + (r.x >> matrix_shift)), to_int(m_screen_center.y + (r.y >> matrix_shift))};
    if (r.z < near_depth) return std::nullopt;
    return Point2i{
        to_int(m_screen_center.x + r.x * m_distance / r.z), to_int(m_screen_center.y + r.y * m_distance / r.z)};
}
