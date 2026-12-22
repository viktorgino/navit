#pragma once

#include <QtQml/qqmlregistration.h>
#include <memory>
#include <vector>

#include <QPointF>
#include <QPointer>
#include <QQuick3DGeometry>
#include <QRectF>

#include "core/core_thread.h"
#include "map_camera_controller.h"

class Router;

using RoutePath = std::vector<QPointF>;

/**
 * @brief Reads the active route each time it changes
 *
 * Belongs to the core thread, which is the only one that can use the route.
 */
class RouteReader : public QObject {
    Q_OBJECT

   public:
    explicit RouteReader(NavitInterface &navit);
    void read();

   signals:
    void pathsRead(const std::vector<RoutePath> &paths);

   private:
    NavitInterface &m_navit;
};

/**
 * @brief The active route as a ribbon
 *
 * The positions are the ones of the middle of the route, and the normals point to its sides. The shader moves the
 * vertices by the current width, so that nothing has to be built again when the map is zoomed.
 */
class RouteGeometry : public QQuick3DGeometry {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(bool empty READ isEmpty NOTIFY routeChanged)
    /** Position in the scene, relative to the origin of the camera */
    Q_PROPERTY(QVector3D position READ position NOTIFY positionChanged)

   public:
    using Path = RoutePath;

    using QQuick3DGeometry::QQuick3DGeometry;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);

    bool isEmpty() const { return m_paths.empty(); }
    QVector3D position() const { return m_camera ? m_camera->toScene(m_origin) : QVector3D(); }

    /** Set the coordinates of the route. A route may have gaps, so that it consists of several paths. */
    void setPaths(std::vector<Path> paths);
    const std::vector<Path> &paths() const { return m_paths; }
    /** The area covered by the route, or its destinations if there is none */
    QRectF routeArea() const;

    /** Read the coordinates of the part of the active route that is ahead of the vehicle */
    static std::vector<Path> readRoute(const Router &router);

   signals:
    void navitChanged();
    void cameraChanged();
    void routeChanged();
    void positionChanged();

   private:
    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::vector<Path> m_paths;
    QPointF m_origin;
    std::unique_ptr<RouteReader, CoreObjectDeleter> m_reader;

    void showRoute();
};
