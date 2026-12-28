#include "glyph_field.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include <QTransform>

namespace {

struct Segment {
    double x0, y0, x1, y1;
};

/** The largest shape in pixels, only a damaged font has larger ones */
constexpr int max_size = 512;

std::vector<Segment> segments_of(const QPainterPath &path) {
    /* Qt makes lines out of curves that are exact enough for the pixels of a screen */
    constexpr double finer = 8;
    std::vector<Segment> ret;
    for (const QPolygonF &polygon : path.toSubpathPolygons(QTransform::fromScale(finer, finer))) {
        for (qsizetype i = 0; i < polygon.size(); i++) {
            const QPointF a = polygon[i] / finer, b = polygon[(i + 1) % polygon.size()] / finer;
            if (a != b) ret.push_back({a.x(), a.y(), b.x(), b.y()});
        }
    }
    return ret;
}

/** How often the outline goes around a point */
int winding(const std::vector<Segment> &segments, double x, double y) {
    int ret = 0;
    for (const Segment &s : segments) {
        if ((s.y0 <= y) == (s.y1 <= y)) continue;
        if (s.x0 + (y - s.y0) * (s.x1 - s.x0) / (s.y1 - s.y0) > x) ret += s.y1 > s.y0 ? 1 : -1;
    }
    return ret;
}

/** Some letters consist of parts that overlap. The lines inside of them aren't an edge. */
bool has_inner_lines(const std::vector<Segment> &segments) {
    return std::ranges::any_of(segments, [&](const Segment &s) {
        const double dx = s.x1 - s.x0, dy = s.y1 - s.y0, length = std::hypot(dx, dy);
        if (length < 0.2) return false;
        const double x = (s.x0 + s.x1) / 2, y = (s.y0 + s.y1) / 2, nx = -dy / length * 0.05, ny = dx / length * 0.05;
        return (winding(segments, x + nx, y + ny) != 0) == (winding(segments, x - nx, y - ny) != 0);
    });
}

}  // namespace

std::shared_ptr<const GlyphField> GlyphField::create(const QPainterPath &path) {
    static std::atomic<quint64> last_id = 0;
    auto ret = std::make_shared<GlyphField>();
    ret->id = ++last_id;

    std::vector<Segment> segments = segments_of(path);
    if (segments.empty()) return ret;
    if (has_inner_lines(segments)) {
        QPainterPath filled = path;
        filled.setFillRule(Qt::WindingFill);
        if (std::vector<Segment> outline = segments_of(filled.simplified()); !outline.empty())
            segments = std::move(outline);
    }

    double left = segments[0].x0, right = left, top = segments[0].y0, bottom = top;
    for (const Segment &s : segments) {
        left = std::min({left, s.x0, s.x1}), right = std::max({right, s.x0, s.x1});
        top = std::min({top, s.y0, s.y1}), bottom = std::max({bottom, s.y0, s.y1});
    }
    if (!(right - left <= max_size && bottom - top <= max_size)) return ret;
    const int first_x = static_cast<int>(std::floor(left)) - reach, first_y = static_cast<int>(std::floor(top)) - reach;
    const int width = static_cast<int>(std::ceil(right)) + reach - first_x;
    const int height = static_cast<int>(std::ceil(bottom)) + reach - first_y;

    /* each line only matters for the pixels that are close to it */
    std::vector<float> squares(static_cast<std::size_t>(width) * height, float(reach * reach));
    for (const Segment &s : segments) {
        const double dx = s.x1 - s.x0, dy = s.y1 - s.y0, length = dx * dx + dy * dy;
        const auto first = [](double a, double b, int origin) {
            return std::max(static_cast<int>(std::floor(std::min(a, b))) - reach - origin, 0);
        };
        const auto last = [](double a, double b, int origin, int size) {
            return std::min(static_cast<int>(std::ceil(std::max(a, b))) + reach - origin, size - 1);
        };
        const int x_end = last(s.x0, s.x1, first_x, width), y_end = last(s.y0, s.y1, first_y, height);
        for (int y = first(s.y0, s.y1, first_y); y <= y_end; y++) {
            float *row = squares.data() + static_cast<std::size_t>(y) * width;
            const double py = first_y + y + 0.5 - s.y0;
            for (int x = first(s.x0, s.x1, first_x); x <= x_end; x++) {
                const double px = first_x + x + 0.5 - s.x0;
                const double t = std::clamp((px * dx + py * dy) / length, 0.0, 1.0);
                const double ex = px - dx * t, ey = py - dy * t;
                row[x] = std::min(row[x], static_cast<float>(ex * ex + ey * ey));
            }
        }
    }

    ret->width = width;
    ret->height = height;
    ret->corner = QPointF(first_x, first_y);
    ret->pixels = QByteArray(static_cast<qsizetype>(width) * height, Qt::Uninitialized);
    char *pixel = ret->pixels.data();
    std::vector<std::pair<double, int>> crossings; /* where a row crosses the outline, and its direction */
    for (int y = 0; y < height; y++) {
        const double row = first_y + y + 0.5;
        crossings.clear();
        for (const Segment &s : segments) {
            if ((s.y0 <= row) == (s.y1 <= row)) continue;
            crossings.emplace_back(s.x0 + (row - s.y0) * (s.x1 - s.x0) / (s.y1 - s.y0), s.y1 > s.y0 ? 1 : -1);
        }
        std::ranges::sort(crossings);
        std::size_t next = 0;
        int turns = 0;
        for (int x = 0; x < width; x++) {
            while (next < crossings.size() && crossings[next].first <= first_x + x + 0.5)
                turns += crossings[next++].second;
            const float distance = std::sqrt(squares[static_cast<std::size_t>(y) * width + x]) * (turns ? 1 : -1);
            const float value = 127.5f + distance * (127.5f / reach);
            *pixel++ = static_cast<char>(static_cast<unsigned char>(std::clamp(value + 0.5f, 0.f, 255.f)));
        }
    }
    return ret;
}
