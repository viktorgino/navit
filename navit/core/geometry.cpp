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

#include "core/geometry.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <numbers>

#include "core/logging.h"

double map_distance(projection pro, Point2i a, Point2i b) {
    const double distance = std::hypot(static_cast<double>(a.x) - b.x, static_cast<double>(a.y) - b.y);
    switch (pro) {
        case projection_mg:
            return distance / mercator_scale(static_cast<int>((static_cast<long long>(a.y) + b.y) / 2));
        case projection_garmin:
            return distance * 2.38875;
        default:
            qCCritical(lcCore, "Unknown projection: %d", pro);
            return 0;
    }
}

double polyline_length(projection pro, std::span<const Point2i> line) {
    double ret = 0;
    for (size_t i = 1; i < line.size(); i++) ret += map_distance(pro, line[i - 1], line[i]);
    return ret;
}

bool is_inside(std::span<const Point2i> area, Point2i p) {
    bool ret = false;
    for (std::size_t i = 0; i < area.size(); i++) {
        const Point2i a = area[i], b = area[i + 1 < area.size() ? i + 1 : 0];
        if ((a.y > p.y) != (b.y > p.y) &&
            p.x < (static_cast<long long>(b.x) - a.x) * (static_cast<long long>(p.y) - a.y) / (b.y - a.y) + a.x)
            ret = !ret;
    }
    return ret;
}

std::optional<Point2i> line_middle(std::span<const Point2i> line) {
    if (line.empty()) return std::nullopt;
    const auto length = [&](size_t i) {
        return std::hypot(
            static_cast<double>(line[i].x) - line[i + 1].x, static_cast<double>(line[i].y) - line[i + 1].y);
    };
    double left = 0;
    for (size_t i = 0; i + 1 < line.size(); i++) left += length(i);
    left /= 2;
    for (size_t i = 0; i + 1 < line.size(); i++) {
        const double current = length(i);
        if (current < left) {
            left -= current;
            continue;
        }
        if (current <= 0) break;
        const double behind = current - left;
        return Point2i{
            static_cast<int>((line[i].x * behind + line[i + 1].x * left) / current),
            static_cast<int>((line[i].y * behind + line[i + 1].y * left) / current)};
    }
    return line.front();
}

int bearing(Point2i from, Point2i to) {
    const double angle = std::atan2(static_cast<double>(to.x) - from.x, static_cast<double>(to.y) - from.y);
    const double degrees = angle * 180 / std::numbers::pi;
    return static_cast<int>(degrees < 0 ? degrees + 360 : degrees);
}

int normalize_angle(int angle) {
    angle %= 360;
    if (angle > 180) angle -= 360;
    if (angle < -180) angle += 360;
    return angle;
}

int bearing_at_begin(std::span<const Point2i> line) {
    if (line.empty()) return 0;
    const auto next = std::ranges::find_if(line, [&](Point2i p) { return p != line.front(); });
    return next == line.end() ? 0 : bearing(line.front(), *next);
}

int bearing_at_end(std::span<const Point2i> line) {
    if (line.empty()) return 0;
    const auto last = std::find_if(line.rbegin(), line.rend(), [&](Point2i p) { return p != line.back(); });
    return last == line.rend() ? 0 : bearing(*last, line.back());
}

Point2i point_in_direction(Point2i from, double distance, double direction) {
    const double scale = mercator_scale(from.y), angle = direction * std::numbers::pi / 180;
    return {
        static_cast<int>(from.x + distance * std::sin(angle) * scale),
        static_cast<int>(from.y + distance * std::cos(angle) * scale)};
}

/** The product of two numbers up to this fits into an int, also if two products are added */
static bool is_small(long long value) { return value >= -32767 && value <= 32767; }

int distance_squared(Point2i a, Point2i b) {
    const long long dx = static_cast<long long>(a.x) - b.x, dy = static_cast<long long>(a.y) - b.y;
    return is_small(dx) && is_small(dy) ? static_cast<int>(dx * dx + dy * dy) : INT_MAX;
}

std::vector<PointList> parts_inside(std::span<const Point2i> line, const CoordRect &area, const CoordRect &bounds) {
    std::vector<PointList> ret;
    bool continues = false; /* the last part ends where the segment begins */
    for (std::size_t i = 1; i < line.size(); i++) {
        const Point2i a = line[i - 1], b = line[i];
        if (a == b) continue;
        /* the part of the segment that is inside, from 0 to 1 */
        double from = 0, to = 1;
        const auto clip = [&](double begin, double end, double min, double max, double lowest, double highest) {
            const auto is_along = [&](double side) { return std::abs(begin - side) <= 1 && std::abs(end - side) <= 1; };
            const bool is_cut = (lowest >= min - 1 && is_along(min)) || (highest <= max + 1 && is_along(max));
            const double delta = end - begin;
            if (is_cut || (delta == 0 && (begin <= min || begin > max)))
                to = 0;
            else if (delta != 0) {
                const double t0 = (min - begin) / delta, t1 = (max - begin) / delta;
                from = std::max(from, std::min(t0, t1));
                to = std::min(to, std::max(t0, t1));
            }
        };
        clip(a.x, b.x, area.left, area.right, bounds.left, bounds.right);
        clip(a.y, b.y, area.bottom, area.top, bounds.bottom, bounds.top);
        const auto at = [&](double t) {
            return Point2i{
                static_cast<int>(std::lround(a.x + t * (static_cast<double>(b.x) - a.x))),
                static_cast<int>(std::lround(a.y + t * (static_cast<double>(b.y) - a.y)))};
        };
        /* it can also be so short that nothing is left of it */
        if (from >= to || at(from) == at(to)) {
            continues = false;
            continue;
        }
        if (!continues || from > 0) ret.push_back({at(from)});
        ret.back().push_back(at(to));
        continues = to == 1;
    }
    if (ret.size() > 1 && line.front() == line.back() && ret.front().front() == line.front() &&
        ret.back().back() == line.back()) {
        ret.back().insert(ret.back().end(), ret.front().begin() + 1, ret.front().end());
        ret.front() = std::move(ret.back());
        ret.pop_back();
    }
    return ret;
}

static std::optional<ClosestPoint> closest_on_segment(Point2i a, Point2i b, Point2i to) {
    const long long vx = static_cast<long long>(b.x) - a.x, vy = static_cast<long long>(b.y) - a.y;
    const long long wx = static_cast<long long>(to.x) - a.x, wy = static_cast<long long>(to.y) - a.y;
    if (!is_small(vx) || !is_small(vy)) {
        /* a ferry, or a route that doesn't use streets */
        const double x = static_cast<double>(vx), y = static_cast<double>(vy);
        const double part =
            std::clamp((x * static_cast<double>(wx) + y * static_cast<double>(wy)) / (x * x + y * y), 0.0, 1.0);
        const Point2i point{
            a.x + static_cast<int>(std::lround(x * part)), a.y + static_cast<int>(std::lround(y * part))};
        const int distance = distance_squared(point, to);
        return distance == INT_MAX ? std::nullopt : std::make_optional(ClosestPoint{point, distance, 0});
    }
    if (!is_small(wx) || !is_small(wy)) return std::nullopt;

    Point2i point = b;
    const long long part = vx * wx + vy * wy, all = vx * vx + vy * vy;
    if (part <= 0)
        point = a;
    else if (part < all)
        point = {static_cast<int>(a.x + vx * part / all), static_cast<int>(a.y + vy * part / all)};
    return ClosestPoint{point, distance_squared(point, to), 0};
}

std::optional<ClosestPoint> closest_point(std::span<const Point2i> line, Point2i to) {
    std::optional<ClosestPoint> ret;
    for (size_t i = 1; i < line.size(); i++) {
        std::optional<ClosestPoint> candidate = closest_on_segment(line[i - 1], line[i], to);
        if (!candidate || (ret && candidate->distance_squared >= ret->distance_squared)) continue;
        candidate->segment = static_cast<int>(i - 1);
        ret = candidate;
    }
    return ret;
}

/** Square of the distance between a segment and a point */
static double segment_distance_squared(Point2i a, Point2i b, Point2i to) {
    const double vx = static_cast<double>(b.x) - a.x, vy = static_cast<double>(b.y) - a.y;
    const double wx = static_cast<double>(to.x) - a.x, wy = static_cast<double>(to.y) - a.y;
    const double all = vx * vx + vy * vy;
    const double t = all > 0 ? std::clamp((vx * wx + vy * wy) / all, 0.0, 1.0) : 0;
    const double dx = wx - vx * t, dy = wy - vy * t;
    return dx * dx + dy * dy;
}

/** Adds everything but the last point */
static void simplify_part(std::span<const Point2i> line, double tolerance_squared, PointList &result) {
    size_t furthest = 0;
    double max_distance = tolerance_squared;
    for (size_t i = 1; i + 1 < line.size(); i++) {
        const double d = segment_distance_squared(line.front(), line.back(), line[i]);
        if (d > max_distance) {
            furthest = i;
            max_distance = d;
        }
    }
    if (furthest) {
        simplify_part(line.first(furthest + 1), tolerance_squared, result);
        simplify_part(line.subspan(furthest), tolerance_squared, result);
    }
    else
        result.push_back(line.front());
}

PointList simplify_line(std::span<const Point2i> line, double tolerance_squared) {
    PointList ret;
    if (line.empty()) return ret;
    if (line.size() > 1) simplify_part(line, tolerance_squared, ret);
    ret.push_back(line.back());
    return ret;
}
