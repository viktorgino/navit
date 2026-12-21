#include "route_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "core/core_thread.h"

extern "C" {
#include "coord.h"
#include "item.h"
#include "map.h"
#include "route.h"
}

namespace {
struct RouteVertex {
    float x, y, z;
    float nx, ny, nz;
};
}  // namespace

RouteReader::RouteReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &RouteReader::read);
}

void RouteReader::read() {
    struct route *route = m_navit.get_route();
    emit pathsRead(route ? RouteGeometry::readRoute(route) : std::vector<RoutePath>());
}

RouteGeometry::~RouteGeometry() { stopReader(); }

void RouteGeometry::stopReader() {
    if (!m_reader) return;
    disconnect(m_reader, nullptr, this, nullptr);
    /* it may be reading the route */
    CoreThread::run([reader = m_reader] { delete reader; });
    m_reader = nullptr;
}

void RouteGeometry::setNavit(NavitInstance *navit) {
    if (m_navit == navit) return;
    stopReader();
    m_navit = navit;
    if (navit) {
        m_reader = new RouteReader(navit->getNavit());
        connect(m_reader, &RouteReader::pathsRead, this, [this](const std::vector<Path> &paths) {
            if (paths != m_paths) setPaths(paths);
        });
        CoreThread::adopt(m_reader);
        CoreThread::run([reader = m_reader] { reader->read(); });
    }
    emit navitChanged();
}

void RouteGeometry::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::originChanged, this, &RouteGeometry::positionChanged);
        connect(camera, &MapCameraController::routeAreaRequested, this, &RouteGeometry::showRoute);
    }
    emit cameraChanged();
    emit positionChanged();
}

void RouteGeometry::showRoute() {
    if (!m_camera) return;
    const QRectF area = routeArea();
    if (!area.isNull()) m_camera->zoomToArea(area);
}

QRectF RouteGeometry::routeArea() const {
    QRectF area;
    const auto add = [&](const QRectF &other) { area = area.isNull() ? other : area.united(other); };
    for (const Path &path : m_paths) {
        for (const QPointF &p : path) add(QRectF(p, QSizeF(1, 1)));
    }
    if (area.isNull() && m_navit) {
        std::vector<struct pcoord> destinations;
        CoreThread::run(
            [&] {
                NavitInterface &navit = m_navit->getNavit();
                destinations.resize(navit.get_destination_count());
                destinations.resize(navit.get_destinations(destinations.data(), destinations.size()));
            },
            true);
        for (const struct pcoord &c : destinations) add(QRectF(c.x - 200, c.y - 200, 400, 400));
    }
    return area;
}

std::vector<RouteGeometry::Path> RouteGeometry::readRoute(struct route *route) {
    std::vector<Path> ret;
    struct map *map = route_get_map(route);
    struct map_rect *mr = map ? map_rect_new(map, nullptr) : nullptr;
    if (!mr) return ret;
    while (struct item *item = map_rect_get_item(mr)) {
        if (item->type != type_street_route) continue;
        Path path;
        struct coord c;
        while (item_coord_get(item, &c, 1) == 1) path.emplace_back(c.x, c.y);
        if (path.empty()) continue;
        /* the items are in the order of the route, usually each one starts where the last one ends */
        if (ret.empty() || ret.back().back() != path.front()) ret.push_back({path.front()});
        for (const QPointF &p : path) {
            if (ret.back().back() != p) ret.back().push_back(p);
        }
    }
    map_rect_destroy(mr);
    std::erase_if(ret, [](const Path &path) { return path.size() < 2; });
    return ret;
}

void RouteGeometry::setPaths(std::vector<Path> paths) {
    std::erase_if(paths, [](const Path &path) { return path.size() < 2; });
    m_paths = std::move(paths);
    m_origin = m_paths.empty() ? QPointF() : m_paths.front().front();

    std::vector<RouteVertex> vertices;
    std::vector<quint32> indices;
    QVector3D min, max;
    const auto add_vertex = [&](const QPointF &p, const QPointF &normal) {
        vertices.push_back(
            {static_cast<float>(p.x()), 0, static_cast<float>(-p.y()), static_cast<float>(normal.x()), 0,
             static_cast<float>(-normal.y())});
        return static_cast<quint32>(vertices.size() - 1);
    };
    const auto add_triangle = [&](quint32 a, quint32 b, quint32 c) { indices.insert(indices.end(), {a, b, c}); };

    for (const Path &path : m_paths) {
        QPointF previous_normal;
        for (size_t i = 0; i + 1 < path.size(); i++) {
            const QPointF p = path[i] - m_origin, q = path[i + 1] - m_origin;
            const double length = std::hypot(q.x() - p.x(), q.y() - p.y());
            if (length <= 0) continue;
            const QPointF normal(-(q.y() - p.y()) / length, (q.x() - p.x()) / length);

            const quint32 a = add_vertex(p, normal), b = add_vertex(p, -normal);
            const quint32 c = add_vertex(q, normal), d = add_vertex(q, -normal);
            add_triangle(a, b, d);
            add_triangle(a, d, c);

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
            for (const QPointF &point : {p, q}) {
                min = QVector3D(std::min<float>(min.x(), point.x()), 0, std::min<float>(min.z(), -point.y()));
                max = QVector3D(std::max<float>(max.x(), point.x()), 0, std::max<float>(max.z(), -point.y()));
            }
        }
    }

    clear();
    if (!vertices.empty()) {
        setPrimitiveType(PrimitiveType::Triangles);
        setStride(sizeof(RouteVertex));
        addAttribute(Attribute::PositionSemantic, offsetof(RouteVertex, x), Attribute::F32Type);
        addAttribute(Attribute::NormalSemantic, offsetof(RouteVertex, nx), Attribute::F32Type);
        addAttribute(Attribute::IndexSemantic, 0, Attribute::U32Type);
        setVertexData(
            QByteArray(reinterpret_cast<const char *>(vertices.data()), vertices.size() * sizeof(RouteVertex)));
        setIndexData(QByteArray(reinterpret_cast<const char *>(indices.data()), indices.size() * sizeof(quint32)));
        /* the width is added by the shader */
        const QVector3D margin(1000, 1, 1000);
        setBounds(min - margin, max + margin);
    }
    update();
    emit routeChanged();
    emit positionChanged();
}
