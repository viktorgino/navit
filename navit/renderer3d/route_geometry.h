#pragma once

#include <QtQml/qqmlregistration.h>
#include <QPointer>
#include <QQuick3DGeometry>

#include "map_route.h"

/**
 * @brief Makes the ribbon of a route available to Qt Quick 3D
 */
class RouteGeometry : public QQuick3DGeometry {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapRoute *route READ route WRITE setRoute NOTIFY routeChanged)
    /** The coordinate that the positions are relative to */
    Q_PROPERTY(QPointF origin READ origin NOTIFY originChanged)

   public:
    using QQuick3DGeometry::QQuick3DGeometry;

    MapRoute *route() const { return m_route; }
    void setRoute(MapRoute *route);
    QPointF origin() const { return m_origin; }

   signals:
    void routeChanged();
    void originChanged();

   private:
    QPointer<MapRoute> m_route;
    QPointF m_origin;
    QByteArray m_vertices; /**< Of the whole route */

    void build();
    void updateStart();
};
