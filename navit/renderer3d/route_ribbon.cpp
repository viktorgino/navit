#include "route_ribbon.h"

#include <algorithm>
#include <cmath>

template <typename T>
static QByteArray to_bytes(const std::vector<T> &data) {
    return QByteArray(reinterpret_cast<const char *>(data.data()), data.size() * sizeof(T));
}

RouteRibbon::RouteRibbon(const std::vector<RoutePath> &paths) {
    std::vector<Vertex> vertex_data;
    std::vector<quint32> index_data;
    const auto add_vertex = [&](const QPointF &coordinate, const QPointF &normal) {
        const QPointF p = coordinate - parts.back().origin;
        vertex_data.push_back(
            {static_cast<float>(p.x()), static_cast<float>(-p.y()), static_cast<float>(normal.x()),
             static_cast<float>(-normal.y())});
        return static_cast<quint32>(vertex_data.size() - 1);
    };
    const auto add_triangle = [&](quint32 a, quint32 b, quint32 c) { index_data.insert(index_data.end(), {a, b, c}); };

    for (const RoutePath &path : paths) {
        QPointF previous_normal;
        for (size_t i = 0; i + 1 < path.size(); i++) {
            const QPointF p = path[i], q = path[i + 1];
            const double length = std::hypot(q.x() - p.x(), q.y() - p.y());
            if (length <= 0) continue;
            const QPointF normal(-(q.y() - p.y()) / length, (q.x() - p.x()) / length);

            const QPointF offset = parts.empty() ? QPointF() : p - parts.back().origin;
            if (parts.empty() || std::max(std::abs(offset.x()), std::abs(offset.y())) > max_part_size)
                parts.push_back({.origin = p, .firstIndex = static_cast<quint32>(index_data.size())});

            if (!previous_normal.isNull()) {
                /* round off the outer side of the bend */
                const double cross = previous_normal.x() * normal.y() - previous_normal.y() * normal.x();
                const double side = cross > 0 ? -1 : 1;
                QPointF middle = previous_normal + normal;
                const double middle_length = std::hypot(middle.x(), middle.y());
                /* straight ahead for a turn on the spot */
                middle =
                    middle_length > 1e-6 ? middle / middle_length : QPointF(previous_normal.y(), -previous_normal.x());
                const quint32 center = add_vertex(p, {});
                const quint32 from = add_vertex(p, previous_normal * side), via = add_vertex(p, middle * side);
                const quint32 to = add_vertex(p, normal * side);
                add_triangle(center, from, via);
                add_triangle(center, via, to);
            }
            previous_normal = normal;

            const quint32 a = add_vertex(p, normal), b = add_vertex(p, -normal);
            const quint32 c = add_vertex(q, normal), d = add_vertex(q, -normal);
            add_triangle(a, b, d);
            add_triangle(a, d, c);
            parts.back().indexCount = static_cast<quint32>(index_data.size()) - parts.back().firstIndex;
        }
    }
    vertices = to_bytes(vertex_data);
    indices = to_bytes(index_data);
}
