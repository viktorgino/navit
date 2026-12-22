#include "route_geometry.h"

#include <algorithm>
#include <cstddef>
#include <vector>

#include <QVector2D>

namespace {
/** Qt Quick 3D needs positions and normals with three numbers */
struct SceneVertex {
    float x, y, z;
    float nx, ny, nz;
};
}  // namespace

void RouteGeometry::setRoute(MapRoute *route) {
    if (m_route == route) return;
    if (m_route) disconnect(m_route, nullptr, this, nullptr);
    m_route = route;
    if (route) {
        connect(route, &MapRoute::routeChanged, this, &RouteGeometry::build);
        connect(route, &MapRoute::startChanged, this, &RouteGeometry::updateStart);
    }
    build();
    emit routeChanged();
}

/** All parts of the route get the same origin */
void RouteGeometry::build() {
    clear();
    m_vertices.clear();
    if (const std::shared_ptr<const RouteRibbon> ribbon = m_route ? m_route->ribbon() : nullptr) {
        m_origin = ribbon->parts.front().origin;
        const auto *vertices = reinterpret_cast<const RouteRibbon::Vertex *>(ribbon->vertices.constData());
        const auto *indices = reinterpret_cast<const quint32 *>(ribbon->indices.constData());
        std::vector<SceneVertex> scene(ribbon->vertices.size() / sizeof(RouteRibbon::Vertex));
        QVector3D min, max;
        for (const RouteRibbon::Part &part : ribbon->parts) {
            const QPointF offset = part.origin - m_origin;
            for (quint32 i = part.firstIndex; i < part.firstIndex + part.indexCount; i++) {
                const RouteRibbon::Vertex &v = vertices[indices[i]];
                const QVector3D p(v.x + offset.x(), 0, v.z - offset.y());
                scene[indices[i]] = {p.x(), 0, p.z(), v.nx, 0, v.nz};
                min = QVector3D(std::min(min.x(), p.x()), 0, std::min(min.z(), p.z()));
                max = QVector3D(std::max(max.x(), p.x()), 0, std::max(max.z(), p.z()));
            }
        }
        setPrimitiveType(PrimitiveType::Triangles);
        setStride(sizeof(SceneVertex));
        addAttribute(Attribute::PositionSemantic, offsetof(SceneVertex, x), Attribute::F32Type);
        addAttribute(Attribute::NormalSemantic, offsetof(SceneVertex, nx), Attribute::F32Type);
        addAttribute(Attribute::IndexSemantic, 0, Attribute::U32Type);
        m_vertices = QByteArray(reinterpret_cast<const char *>(scene.data()), scene.size() * sizeof(SceneVertex));
        /* the width is added by the shader */
        const QVector3D margin(1000, 1, 1000);
        setBounds(min - margin, max + margin);
    }
    updateStart();
    emit originChanged();
}

/** Copies all of the route for each frame. MapRenderer doesn't, but it can shorten the first line in its shader. */
void RouteGeometry::updateStart() {
    if (const std::shared_ptr<const RouteRibbon> ribbon = m_route ? m_route->ribbon() : nullptr) {
        const RouteRibbon::Start start = m_route->start();
        QByteArray vertices = m_vertices;
        const QByteArray indices = ribbon->indices.sliced(start.firstIndex * sizeof(quint32));
        if (indices.isEmpty()) {
            /* without them it would draw the vertices as they are */
            vertices.clear();
        }
        else if (!start.direction.isNull()) {
            const QPointF position = start.coordinate - m_origin;
            const QVector2D direction(start.direction.x(), -start.direction.y());
            for (int i = 0; i < 2; i++) {
                const quint32 vertex = reinterpret_cast<const quint32 *>(indices.constData())[i];
                SceneVertex &v = reinterpret_cast<SceneVertex *>(vertices.data())[vertex];
                /* like in the shader of MapRenderer: the coordinate isn't exactly on the line, but it stays straight */
                const QVector2D offset(position.x() - v.x, -position.y() - v.z);
                const QVector2D way = direction * std::max(0.f, QVector2D::dotProduct(offset, direction));
                v.x += way.x();
                v.z += way.y();
            }
        }
        setVertexData(vertices);
        setIndexData(indices);
    }
    update();
}
