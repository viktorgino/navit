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
#include "core/router.h"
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
    /** Without a route of the core, each path is a segment */
    explicit RouteLines(std::vector<RoutePath> paths);

    uint64_t number = 0; /**< The RouteResult::number */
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

/** @brief Another route to the destination that the driver can choose */
struct OtherRoute {
    /** @param current It is only shown from where it leaves this one */
    OtherRoute(const RouteResult &route, const RouteLines &current);
    /** Without a route of the core */
    OtherRoute(std::vector<RoutePath> paths, const RouteLines &current);

    std::shared_ptr<const RouteLines> lines;
    std::shared_ptr<const RouteRibbon> ribbon;
    RouteRibbon::Start start;
    QRectF area; /**< Of what is shown */

   private:
    OtherRoute(std::shared_ptr<const RouteLines> lines, const RouteLines &current);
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
    void routeRead(const std::shared_ptr<const RouteLines> &lines, const RoutePlace &progress);
    /** Another position on the same route */
    void progressRead(const RoutePlace &progress);
    /** There are other routes to choose, also with another active one */
    void othersRead(const std::vector<OtherRoute> &others);
    /**
     * @brief The vehicle and the destinations are at other places
     * @param outdated Whether the active route is for other destinations, the next one is still being calculated
     */
    void endsRead(const std::vector<QPointF> &ends, bool outdated);
    /** There is something else to look at, see NavitInterface::showLines(). At most one, empty if there is nothing. */
    void previewRead(const std::vector<OtherRoute> &preview);

   private:
    NavitInterface &m_navit;
    std::shared_ptr<const RouteLines> m_lines; /**< What was read last, `nullptr` if there was no router */
    std::vector<uint64_t> m_others;            /**< The number of the active route, and of the others */
    std::shared_ptr<const RouteResult> m_preview;
    std::vector<QPointF> m_ends;
    bool m_outdated = false;

    void readRoute(const Router *router);
    void readOthers(const Router *router);
    void readPreview();
    void readEnds(const Router *router);
};

/**
 * @brief The active route, for a view of the map
 *
 * The ribbon is built once for a route. Its start() is moved along with the vehicle that the camera shows, which is
 * usually ahead of the last position, so that there is neither a gap in front of the vehicle nor something left behind
 * it. If the vehicle doesn't follow the route, it begins where the vehicle has left it.
 *
 * Also shows all of it if the camera is asked to do so, see MapCameraController::zoomToRoute(). As long as there is no
 * route, this shows the vehicle and the destinations.
 *
 * The other routes that the driver can choose are only there if #showOthers is set.
 */
class MapRoute : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    Q_PROPERTY(MapCameraController *camera READ camera WRITE setCamera NOTIFY cameraChanged)
    Q_PROPERTY(bool empty READ isEmpty NOTIFY routeChanged)
    /** Show the other routes, too. A route for other destinations isn't shown then. */
    Q_PROPERTY(bool showOthers READ showsOthers WRITE setShowOthers NOTIFY othersChanged)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    MapCameraController *camera() const { return m_camera; }
    void setCamera(MapCameraController *camera);

    bool isEmpty() const { return !ribbon(); }
    bool showsOthers() const { return m_show_others; }
    void setShowOthers(bool show);
    /**
     * @brief Set the coordinates of the route
     *
     * @param paths A route may have gaps, so that it consists of several paths
     * @param progress The last position of the vehicle, all of the route is shown without it
     */
    void setPaths(std::vector<RoutePath> paths, const std::optional<RoutePlace> &progress = std::nullopt);
    /** Set a route, `lines` must not be `nullptr` */
    void setLines(std::shared_ptr<const RouteLines> lines, const std::optional<RoutePlace> &progress);
    /** Set the last position of the vehicle on the same route */
    void setProgress(const RoutePlace &progress);
    const std::vector<RoutePath> &paths() const { return m_lines->paths; }
    /** What is drawn, `nullptr` if there is no route */
    std::shared_ptr<const RouteRibbon> ribbon() const { return m_outdated && m_show_others ? nullptr : m_ribbon; }
    /** Below the active one, empty if they aren't shown */
    const std::vector<OtherRoute> &others() const;
    void setOthers(std::vector<OtherRoute> others);
    /** Set what is shown instead of the other routes, see RouteReader::previewRead() */
    void setPreview(std::vector<OtherRoute> preview);
    /** Set what is shown as long as there is no route, see RouteReader::endsRead() */
    void setEnds(std::vector<QPointF> ends, bool outdated);
    /** Where to begin with drawing it */
    const RouteRibbon::Start &start() const { return m_start; }
    /** The area covered by the routes that are ahead, or by the vehicle and the destinations if there is none */
    QRectF routeArea() const;

   signals:
    void navitChanged();
    void cameraChanged();
    /** There is another ribbon(), it may also have another start() */
    void routeChanged();
    /** Only the start() is another one */
    void startChanged();
    /** There are other others(), or they are shown or not */
    void othersChanged();

   private:
    QPointer<NavitController> m_navit;
    QPointer<MapCameraController> m_camera;
    std::shared_ptr<const RouteLines> m_lines = std::make_shared<const RouteLines>();
    std::shared_ptr<const RouteRibbon> m_ribbon;
    std::optional<RoutePlace> m_progress; /**< The last position of the vehicle */
    RouteRibbon::Start m_start;
    std::vector<OtherRoute> m_others, m_preview;
    bool m_show_others = false;
    std::vector<QPointF> m_ends;
    bool m_outdated = false; /**< The route is for other destinations */
    std::unique_ptr<RouteReader, CoreObjectDeleter> m_reader;

    void showRoute();
    void updateOverview();
    RoutePlace ahead(RoutePlace place, double distance) const;
    RoutePlace behind(RoutePlace place, double distance) const;
    RouteRibbon::Start findStart() const;
    void updateStart();
};
