#pragma once

#include <QtQml/qqmlregistration.h>
#include <memory>
#include <vector>

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRectF>

#include "core/core_thread.h"
#include "map_camera_controller.h"
#include "route_ribbon.h"

class Router;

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
 * @brief The active route, for a view of the map
 *
 * Also shows all of it if the camera is asked to do so, see MapCameraController::zoomToRoute().
 */
class MapRoute : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(bool empty READ isEmpty NOTIFY routeChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);

    bool isEmpty() const { return !m_ribbon; }
    /** Set the coordinates of the route. A route may have gaps, so that it consists of several paths. */
    void setPaths(std::vector<RoutePath> paths);
    const std::vector<RoutePath> &paths() const { return m_paths; }
    /** What is drawn, `nullptr` if there is no route */
    std::shared_ptr<const RouteRibbon> ribbon() const { return m_ribbon; }
    /** The area covered by the route, or its destinations if there is none */
    QRectF routeArea() const;

    /** Read the coordinates of the part of the active route that is ahead of the vehicle */
    static std::vector<RoutePath> readRoute(const Router &router);

   signals:
    void navitChanged();
    void cameraChanged();
    void routeChanged();

   private:
    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::vector<RoutePath> m_paths;
    std::shared_ptr<const RouteRibbon> m_ribbon;
    std::unique_ptr<RouteReader, CoreObjectDeleter> m_reader;

    void showRoute();
};
