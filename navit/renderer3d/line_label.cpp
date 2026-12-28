#include "line_label.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <utility>

static double length_of(QPointF v) { return std::hypot(v.x(), v.y()); }
static double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }

/** With a length of 1, or 0 if there is no direction */
static QPointF unit(QPointF v) {
    const double length = length_of(v);
    return length > 0 ? v / length : QPointF();
}

std::vector<LinePoints> join_lines(std::vector<LinePoints> parts, double tolerance) {
    std::erase_if(parts, [](const LinePoints &part) { return part.size() < 2; });
    if (parts.size() < 2) return parts;

    /* the first and the last point of each part, and where the line would go on */
    struct End {
        QPointF point, direction;
        int other = -1; /**< The one it is joined with */
    };
    std::vector<End> ends;
    ends.reserve(parts.size() * 2);
    const auto way_out = [&](const LinePoints &part, bool at_end) {
        /* the last step can be tiny and go anywhere */
        const QPointF end = at_end ? part.back() : part.front();
        QPointF from = end;
        for (std::size_t i = 1; i < part.size() && length_of(end - from) < 4 * tolerance; i++)
            from = at_end ? part[part.size() - 1 - i] : part[i];
        return unit(end - from);
    };
    for (const LinePoints &part : parts) {
        ends.push_back({part.front(), way_out(part, false)});
        ends.push_back({part.back(), way_out(part, true)});
    }

    std::vector<int> order(ends.size());
    for (std::size_t i = 0; i < order.size(); i++) order[i] = static_cast<int>(i);
    std::ranges::sort(order, {}, [&](int i) { return ends[i].point.x(); });
    struct Pair {
        double straight; /**< -1 if the second line goes on in the direction of the first one */
        int first, second;
    };
    std::vector<Pair> pairs;
    for (std::size_t i = 0; i < order.size(); i++) {
        const End &a = ends[order[i]];
        for (std::size_t j = i + 1; j < order.size() && ends[order[j]].point.x() - a.point.x() <= tolerance; j++) {
            const End &b = ends[order[j]];
            if (order[i] / 2 == order[j] / 2 || length_of(a.point - b.point) > tolerance) continue;
            const double straight = dot(a.direction, b.direction);
            /* nothing is written around a sharper corner */
            if (straight < -0.3)
                pairs.push_back({straight, std::min(order[i], order[j]), std::max(order[i], order[j])});
        }
    }
    std::ranges::sort(pairs, {}, [](const Pair &pair) { return std::tuple(pair.straight, pair.first, pair.second); });
    for (const Pair &pair : pairs) {
        if (ends[pair.first].other >= 0 || ends[pair.second].other >= 0) continue;
        ends[pair.first].other = pair.second;
        ends[pair.second].other = pair.first;
    }

    std::vector<LinePoints> ret;
    std::vector<bool> done(parts.size());
    const auto follow = [&](int start) {
        LinePoints line;
        for (int end = start; end >= 0 && !done[end / 2]; end = ends[end ^ 1].other) {
            LinePoints &part = parts[end / 2];
            done[end / 2] = true;
            if (end & 1) std::ranges::reverse(part);
            if (line.empty())
                line = std::move(part);
            else
                line.insert(line.end(), part.begin() + 1, part.end());
        }
        if (line.size() >= 2) ret.push_back(std::move(line));
    };
    for (std::size_t i = 0; i < ends.size(); i++) {
        if (ends[i].other < 0) follow(static_cast<int>(i));
    }
    /* what is left are circles */
    for (std::size_t i = 0; i < parts.size(); i++) follow(static_cast<int>(2 * i));
    return ret;
}

std::vector<StreetLine> join_streets(std::vector<StreetLine> streets, double tolerance) {
    std::map<std::tuple<QString, QString, QString, RoadClass>, std::vector<std::size_t>> same;
    for (std::size_t i = 0; i < streets.size(); i++) {
        const StreetLine &street = streets[i];
        same[{street.name, street.numbers, street.networks, street.road}].push_back(i);
    }
    std::vector<StreetLine> ret;
    ret.reserve(same.size());
    for (const auto &[key, indices] : same) {
        std::vector<LinePoints> parts;
        /* all of it looks like its most important part */
        const std::size_t best =
            *std::ranges::min_element(indices, {}, [&](std::size_t i) { return streets[i].priority; });
        for (const std::size_t i : indices) parts.push_back(std::move(streets[i].points));
        streets[best].points.clear();
        for (LinePoints &line : join_lines(std::move(parts), tolerance)) {
            ret.push_back(streets[best]);
            ret.back().points = std::move(line);
        }
    }
    return ret;
}

std::vector<LinePoints> cut_line(const LinePoints &points, const QRectF &area) {
    std::vector<LinePoints> ret;
    bool is_open = false; /* the last line goes on */
    for (std::size_t i = 0; i + 1 < points.size(); i++) {
        const QPointF p = points[i], way = points[i + 1] - p;
        double from = 0, to = 1;
        const auto limit = [&](double start, double delta, double low, double high) {
            if (delta == 0) {
                if (start < low || start >= high) to = -1;
                return;
            }
            const double a = (low - start) / delta, b = (high - start) / delta;
            from = std::max(from, std::min(a, b));
            to = std::min(to, std::max(a, b));
        };
        limit(p.x(), way.x(), area.left(), area.right());
        limit(p.y(), way.y(), area.top(), area.bottom());
        if (from >= to) {
            is_open = false;
            continue;
        }
        if (!is_open || from > 0) ret.push_back({p + way * from});
        ret.back().push_back(to < 1 ? p + way * to : points[i + 1]);
        is_open = to >= 1;
    }
    return ret;
}

/** Leave out the points that are closer to the line without them than the tolerance, see Douglas-Peucker */
static LinePoints simplify(const LinePoints &points, double tolerance) {
    std::vector<bool> keep(points.size());
    keep.front() = keep.back() = true;
    std::vector<std::pair<std::size_t, std::size_t>> ranges{{0, points.size() - 1}};
    while (!ranges.empty()) {
        const auto [first, last] = ranges.back();
        ranges.pop_back();
        const QPointF start = points[first], way = points[last] - start;
        const double square = dot(way, way);
        double farthest = tolerance;
        std::size_t best = 0;
        for (std::size_t i = first + 1; i < last; i++) {
            const QPointF offset = points[i] - start;
            const double t = square > 0 ? std::clamp(dot(offset, way) / square, 0.0, 1.0) : 0;
            const double distance = length_of(offset - way * t);
            if (distance <= farthest) continue;
            farthest = distance;
            best = i;
        }
        if (!best) continue;
        keep[best] = true;
        ranges.emplace_back(first, best);
        ranges.emplace_back(best, last);
    }
    LinePoints ret;
    for (std::size_t i = 0; i < points.size(); i++) {
        if (keep[i]) ret.push_back(points[i]);
    }
    return ret;
}

LinePoints smooth_line(const LinePoints &points, double pixel) {
    if (points.size() < 3) return points;
    const LinePoints line = simplify(points, pixel * 0.6);
    /* a curve instead of each corner, it begins this far away at most */
    const double radius = pixel * 14;
    LinePoints ret{line.front()};
    for (std::size_t i = 1; i + 1 < line.size(); i++) {
        const QPointF corner = line[i], back = line[i - 1] - corner, on = line[i + 1] - corner;
        const double before = length_of(back), after = length_of(on);
        if (before <= 0 || after <= 0) continue;
        if (dot(back, on) / (before * after) < -0.997) { /* less than 5 degrees */
            ret.push_back(corner);
            continue;
        }
        const QPointF first = corner + back * (std::min(radius, before * 0.45) / before);
        const QPointF last = corner + on * (std::min(radius, after * 0.45) / after);
        for (const double t : {0., 0.25, 0.5, 0.75, 1.})
            ret.push_back(first * ((1 - t) * (1 - t)) + corner * (2 * t * (1 - t)) + last * (t * t));
    }
    ret.push_back(line.back());
    return ret;
}

TurnedBox TurnedBox::from(const QRectF &rectangle) {
    return {rectangle.center(), {1, 0}, rectangle.width() / 2, rectangle.height() / 2};
}

QRectF TurnedBox::bounds() const {
    const double w = std::abs(direction.x()) * halfWidth + std::abs(direction.y()) * halfHeight;
    const double h = std::abs(direction.y()) * halfWidth + std::abs(direction.x()) * halfHeight;
    return {middle.x() - w, middle.y() - h, 2 * w, 2 * h};
}

bool TurnedBox::intersects(const TurnedBox &other) const {
    const QPointF between = other.middle - middle;
    /* there is a gap between them if there is one along a side of either box */
    const auto has_gap = [&](const TurnedBox &a, const TurnedBox &b) {
        const QPointF normal(-a.direction.y(), a.direction.x());
        const double along = std::abs(dot(a.direction, b.direction)), across = std::abs(dot(normal, b.direction));
        return std::abs(dot(between, a.direction)) >= a.halfWidth + b.halfWidth * along + b.halfHeight * across ||
               std::abs(dot(between, normal)) >= a.halfHeight + b.halfWidth * across + b.halfHeight * along;
    };
    return !has_gap(*this, other) && !has_gap(other, *this);
}

MeasuredLine::MeasuredLine(LinePoints points) : m_points(std::move(points)) {
    m_lengths.reserve(m_points.size());
    double length = 0;
    for (std::size_t i = 0; i < m_points.size(); i++) {
        if (i) length += length_of(m_points[i] - m_points[i - 1]);
        m_lengths.push_back(length);
    }
}

std::size_t MeasuredLine::pointBefore(double position) const {
    const auto next = std::ranges::upper_bound(m_lengths, position);
    const std::size_t index = next - m_lengths.begin();
    return std::min(index ? index - 1 : 0, m_points.size() - 2);
}

QPointF MeasuredLine::at(double position) const {
    if (m_points.size() < 2) return m_points.empty() ? QPointF() : m_points.front();
    const std::size_t i = pointBefore(position);
    const double length = m_lengths[i + 1] - m_lengths[i];
    const double t = length > 0 ? std::clamp((position - m_lengths[i]) / length, 0.0, 1.0) : 0;
    return m_points[i] + (m_points[i + 1] - m_points[i]) * t;
}

MeasuredLine::Nearest MeasuredLine::nearest(QPointF coordinate) const {
    Nearest ret{.distance = std::numeric_limits<double>::max()};
    for (std::size_t i = 0; i + 1 < m_points.size(); i++) {
        const QPointF way = m_points[i + 1] - m_points[i], offset = coordinate - m_points[i];
        const double square = dot(way, way), t = square > 0 ? std::clamp(dot(offset, way) / square, 0.0, 1.0) : 0;
        const double distance = length_of(offset - way * t);
        if (distance < ret.distance) ret = {std::lerp(m_lengths[i], m_lengths[i + 1], t), distance};
    }
    return ret;
}

QPointF PlacedText::direction() const {
    if (clusters.size() < 2) return clusters.empty() ? QPointF(1, 0) : clusters.front().direction;
    return unit(clusters.back().middle - clusters.front().middle);
}

namespace {

/** A part of a line on the screen, 0 is the place in the middle of the name */
class ScreenLine {
   public:
    /** @return Whether the line is as long as needed in both directions */
    bool project(const GroundProjection &projection, const MeasuredLine &line, double position, double needed) {
        const std::optional<QPointF> middle = projection.toScreen(line.at(position));
        if (!middle) return false;
        const std::size_t before = line.pointBefore(position);
        const LinePoints &points = line.points();
        double length = 0;
        QPointF last = *middle;
        m_points.push_back({*middle, 0});
        for (std::size_t i = before + 1; i-- > 0 && length < needed;) {
            if (!add(projection, points[i], last, length, -1)) return false;
        }
        if (length < needed) return false;
        std::ranges::reverse(m_points);
        length = 0;
        last = *middle;
        for (std::size_t i = before + 1; i < points.size() && length < needed; i++) {
            if (!add(projection, points[i], last, length, 1)) return false;
        }
        return length >= needed;
    }

    /** Has to be called with increasing numbers, apart from tiny steps back */
    QPointF at(double position) {
        while (m_index + 2 < m_points.size() && m_points[m_index + 1].length < position) m_index++;
        while (m_index > 0 && m_points[m_index].length > position) m_index--;
        const Point &a = m_points[m_index], &b = m_points[m_index + 1];
        const double t = b.length > a.length ? (position - a.length) / (b.length - a.length) : 0;
        return a.point + (b.point - a.point) * std::clamp(t, 0.0, 1.0);
    }

   private:
    struct Point {
        QPointF point;
        double length;
    };
    std::vector<Point> m_points;
    std::size_t m_index = 0;

    bool add(const GroundProjection &projection, QPointF coordinate, QPointF &last, double &length, int sign) {
        const std::optional<QPointF> point = projection.toScreen(coordinate);
        if (!point) return false;
        const double step = length_of(*point - last);
        if (step < 1e-6) return true;
        length += step;
        last = *point;
        m_points.push_back({*point, sign * length});
        return true;
    }
};

}  // namespace

std::optional<PlacedText> place_text(
    const GroundProjection &projection, const MeasuredLine &line, double position, const GlyphText &text,
    double text_size, bool backwards, double max_bend) {
    if (line.points().size() < 2 || text.clusters.empty()) return std::nullopt;
    const double scale = GlyphText::scale(text_size), half = text.width * scale / 2;
    /* the direction of a letter is the one of the line around it, so that the name doesn't have its tiny steps */
    const double around = text_size * 0.5;
    ScreenLine screen;
    if (!screen.project(projection, line, position, half + 1)) return std::nullopt;
    if (text.is_joined) max_bend /= 2;

    PlacedText ret;
    ret.clusters.resize(text.clusters.size());
    const double sign = backwards ? -1 : 1;
    for (std::size_t n = 0; n < text.clusters.size(); n++) {
        /* always along the line */
        const std::size_t i = backwards ? text.clusters.size() - 1 - n : n;
        const GlyphText::Cluster &cluster = text.clusters[i];
        const double middle = sign * ((cluster.left + cluster.width / 2) * scale - half);
        const double reach = std::max(around, cluster.width * scale / 2);
        const double first = std::max(middle - reach, -half), last = std::min(middle + reach, half);
        const QPointF a = screen.at(first), m = screen.at(middle), b = screen.at(last);
        ret.clusters[i] = {.middle = m, .direction = unit(b - a) * sign};
    }

    /* boxes with a few letters each, a new one begins where the street bends */
    const double half_height = text_size * 0.55;
    constexpr double max_turn = 0.978; /* cosine of 12 degrees */
    std::size_t first = 0;
    const auto corner = [&](std::size_t i, int side) {
        return ret.clusters[i].middle + ret.clusters[i].direction * (side * text.clusters[i].width * scale / 2);
    };
    const auto add_box = [&](std::size_t last) {
        const QPointF a = corner(first, -1), b = corner(last, 1);
        const QPointF direction = unit(b - a);
        /* the letters between them can be beside the straight line */
        double beside = 0;
        for (std::size_t i = first; i <= last; i++) {
            const QPointF offset = ret.clusters[i].middle - (a + b) / 2;
            beside = std::max(beside, std::abs(offset.x() * direction.y() - offset.y() * direction.x()));
        }
        ret.boxes.push_back(
            {(a + b) / 2, direction.isNull() ? ret.clusters[first].direction : direction, length_of(b - a) / 2,
             half_height + beside});
        first = last + 1;
    };
    const auto angle_between = [&](std::size_t a, std::size_t b) {
        const double cosine = std::clamp(dot(ret.clusters[a].direction, ret.clusters[b].direction), -1.0, 1.0);
        return std::acos(cosine) * 180 / std::numbers::pi;
    };
    const double close = text_size * 2.2;
    std::size_t closest = 0; /* the first letter that is so close to the current one */
    for (std::size_t i = 0; i < ret.clusters.size(); i++) {
        if (ret.clusters[i].direction.isNull()) return std::nullopt;
        if (!i) continue;
        const double angle = angle_between(i - 1, i);
        while (length_of(ret.clusters[i].middle - ret.clusters[closest].middle) > close) closest++;
        for (std::size_t j = closest; j < i; j++) ret.corner = std::max(ret.corner, angle_between(j, i));
        if (angle > max_bend) return std::nullopt;
        ret.sharpest = std::max(ret.sharpest, angle);
        ret.bend += angle;
        if (dot(ret.clusters[first].direction, ret.clusters[i].direction) < max_turn) add_box(i - 1);
    }
    add_box(ret.clusters.size() - 1);
    return ret;
}
