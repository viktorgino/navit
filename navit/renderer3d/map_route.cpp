#include "map_route.h"

#include "core/core_thread.h"
#include "core/router.h"

#include "coord.h"

RouteReader::RouteReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &RouteReader::read);
    connect(&navit.getSignals(), &NavitSignals::routeProgressChanged, this, &RouteReader::read);
}

void RouteReader::read() {
    Router *router = m_navit.get_route();
    emit pathsRead(router ? MapRoute::readRoute(*router) : std::vector<RoutePath>());
}

void MapRoute::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    /* it may be reading the route, and what it has already sent is not for the new one */
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteReader(navit->getNavit()));
        connect(m_reader.get(), &RouteReader::pathsRead, this, [this](const std::vector<RoutePath> &paths) {
            if (paths != m_paths) setPaths(paths);
        });
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    emit navitChanged();
}

void MapRoute::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) connect(camera, &MapCameraController::routeAreaRequested, this, &MapRoute::showRoute);
    emit cameraChanged();
}

void MapRoute::showRoute() {
    if (!m_camera) return;
    const QRectF area = routeArea();
    if (!area.isNull()) m_camera->zoomToArea(area);
}

QRectF MapRoute::routeArea() const {
    QRectF area;
    const auto add = [&](const QRectF &other) { area = area.isNull() ? other : area.united(other); };
    for (const RoutePath &path : m_paths) {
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

std::vector<RoutePath> MapRoute::readRoute(const Router &router) {
    std::vector<RoutePath> ret;
    const RouteState state = router.state();
    for (const PointList &poly : state.route->geometryAhead(state.progress)) {
        RoutePath path;
        path.reserve(poly.size());
        for (const Point2i &c : poly) path.emplace_back(c.x, c.y);
        ret.push_back(std::move(path));
    }
    return ret;
}

void MapRoute::setPaths(std::vector<RoutePath> paths) {
    std::erase_if(paths, [](const RoutePath &path) { return path.size() < 2; });
    m_paths = std::move(paths);
    auto ribbon = std::make_shared<const RouteRibbon>(m_paths);
    m_ribbon = ribbon->parts.empty() ? nullptr : std::move(ribbon);
    emit routeChanged();
}
