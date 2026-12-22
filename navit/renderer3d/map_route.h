#pragma once

#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRectF>

#include "core/core_thread.h"
#include "core/route.h"
#include "map_camera_controller.h"
#include "route_ribbon.h"

/**
 * @brief The lines of a route, and where its segments are on them
 *
 * They are the same for all positions of the vehicle.
 */
class RouteLines {
   public:
    RouteLines() = default;
    explicit RouteLines(const RouteResult &route);

    /** There is usually one, but a route may have gaps */
    std::vector<RoutePath> paths;

    /** Find the vehicle, `progress` has to be of the same route */
    RoutePlace placeOf(const RouteProgress &progress) const;

   private:
    struct Segment {
        quint32 path, point; /**< Its first point */
    };
    std::vector<Segment> m_segments;
};

/**
 * @brief Reads the active route when there is another one, and the position on it when that changes
 *
 * Belongs to the core thread, which is the only one that can use the route.
 */
class RouteReader : public QObject {
    Q_OBJECT

   public:
    explicit RouteReader(NavitInterface &navit);
    void read();

   signals:
    /** There is another route, or none any more. It comes with the position of the vehicle on it. */
    void routeRead(const std::vector<RoutePath> &paths, const RoutePlace &progress);
    /** Another position on the same route */
    void progressRead(const RoutePlace &progress);

   private:
    NavitInterface &m_navit;
    std::optional<uint64_t> m_route; /**< The RouteResult::number of what was read last */
    RouteLines m_lines;              /**< Without the paths, they aren't needed any more */
};

/**
 * @brief The active route, for a view of the map
 *
 * The ribbon is built once for a route. Its start() is moved along with the vehicle that the camera shows, which is a
 * bit behind the last position, so that there is neither a gap in front of the vehicle nor something left behind it.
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
    /**
     * @brief Set the coordinates of the route
     *
     * @param paths A route may have gaps, so that it consists of several paths
     * @param progress The last position of the vehicle, all of the route is shown without it
     */
    void setPaths(std::vector<RoutePath> paths, const std::optional<RoutePlace> &progress = std::nullopt);
    /** Set the last position of the vehicle on the same route */
    void setProgress(const RoutePlace &progress);
    const std::vector<RoutePath> &paths() const { return m_paths; }
    /** What is drawn, `nullptr` if there is no route */
    std::shared_ptr<const RouteRibbon> ribbon() const { return m_ribbon; }
    /** Where to begin with drawing it */
    const RouteRibbon::Start &start() const { return m_start; }
    /** The area covered by the route that is ahead, or its destinations if there is none */
    QRectF routeArea() const;

   signals:
    void navitChanged();
    void cameraChanged();
    /** There is another ribbon(), it may also have another start() */
    void routeChanged();
    /** Only the start() is another one */
    void startChanged();

   private:
    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::vector<RoutePath> m_paths;
    std::shared_ptr<const RouteRibbon> m_ribbon;
    std::optional<RoutePlace> m_progress; /**< The last position of the vehicle */
    RoutePlace m_shown;                   /**< Not after m_progress, the vehicle that is shown has got there */
    RouteRibbon::Start m_start;
    std::unique_ptr<RouteReader, CoreObjectDeleter> m_reader;

    void showRoute();
    bool isBefore(const RoutePlace &a, const RoutePlace &b) const;
    RoutePlace behind(const RoutePlace &place, double distance) const;
    RoutePlace closest(const RoutePlace &from, const RoutePlace &to, QPointF position) const;
    void useProgress(const RoutePlace &progress);
    RouteRibbon::Start findStart();
    void updateStart();
};
