#include "map_route.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

#include "coord.h"
#include "core/core_thread.h"
#include "core/router.h"

/** The same lines as RouteResult::geometryAhead() for the start, but with each point of the segments */
RouteLines::RouteLines(const RouteResult &route) {
    m_segments.reserve(route.segments.size());
    for (const RouteSegment &segment : route.segments) {
        const auto to_point = [](const Point2i &c) { return QPointF(c.x, c.y); };
        const PointList &coords = segment.coords;
        if (!coords.empty() && (paths.empty() || paths.back().back() != to_point(coords.front())))
            paths.push_back({to_point(coords.front())});
        if (paths.empty()) {
            /* nothing is known about it, the next one begins there */
            m_segments.push_back({0, 0});
            continue;
        }
        RoutePath &path = paths.back();
        m_segments.push_back({static_cast<quint32>(paths.size() - 1), static_cast<quint32>(path.size() - 1)});
        for (size_t i = 1; i < coords.size(); i++) path.push_back(to_point(coords[i]));
    }
}

RoutePlace RouteLines::placeOf(const RouteProgress &progress) const {
    if (progress.segment >= m_segments.size()) return {};
    const auto &[path, point] = m_segments[progress.segment];
    return {path, point + progress.point, QPointF(progress.position.x, progress.position.y)};
}

RouteReader::RouteReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &RouteReader::read);
    connect(&navit.getSignals(), &NavitSignals::routeProgressChanged, this, &RouteReader::read);
}

void RouteReader::read() {
    const Router *router = m_navit.get_route();
    if (!router) {
        m_route.reset();
        emit routeRead({}, {});
        return;
    }
    const RouteState state = router->state();
    if (m_route == state.route->number) {
        emit progressRead(m_lines.placeOf(state.progress));
        return;
    }
    m_route = state.route->number;
    m_lines = RouteLines(*state.route);
    emit routeRead(std::exchange(m_lines.paths, {}), m_lines.placeOf(state.progress));
}

void MapRoute::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    /* it may be reading the route, and what it has already sent is not for the new one */
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteReader(navit->getNavit()));
        connect(m_reader.get(), &RouteReader::routeRead, this, &MapRoute::setPaths);
        connect(m_reader.get(), &RouteReader::progressRead, this, &MapRoute::setProgress);
        CoreThread::adopt(m_reader.get());
        CoreThread::run([reader = m_reader.get()] { reader->read(); });
    }
    emit navitChanged();
}

void MapRoute::setCamera(MapCameraController *camera) {
    if (m_camera == camera) return;
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (camera) {
        connect(camera, &MapCameraController::routeAreaRequested, this, &MapRoute::showRoute);
        connect(camera, &MapCameraController::vehicleChanged, this, &MapRoute::updateStart);
    }
    updateStart();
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
    const auto add_point = [&](const QPointF &p) { add(QRectF(p, QSizeF(1, 1))); };
    for (size_t path = m_progress ? m_progress->path : 0; path < m_paths.size(); path++) {
        const RoutePath &points = m_paths[path];
        for (size_t i = m_progress && path == m_progress->path ? m_progress->point + 1 : 0; i < points.size(); i++)
            add_point(points[i]);
    }
    if (m_progress && !area.isNull()) add_point(m_progress->coordinate);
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

/** Whether a place comes before another one on the route */
bool MapRoute::isBefore(const RoutePlace &a, const RoutePlace &b) const {
    if (std::tie(a.path, a.point) != std::tie(b.path, b.point))
        return std::tie(a.path, a.point) < std::tie(b.path, b.point);
    const auto distance = [&](const RoutePlace &place) {
        const QPointF offset = place.coordinate - m_paths[place.path][place.point];
        return std::hypot(offset.x(), offset.y());
    };
    return a.path < m_paths.size() && a.point < m_paths[a.path].size() && distance(a) < distance(b);
}

/** Get a point of the route that is at least so far before a place, or the start of the route */
RoutePlace MapRoute::behind(const RoutePlace &place, double distance) const {
    RoutePlace ret = place;
    for (size_t path = std::min(place.path + 1, m_paths.size()); path-- > 0 && distance > 0;) {
        const RoutePath &points = m_paths[path];
        for (size_t i = path == place.path ? std::min(place.point + 1, points.size()) : points.size();
             i-- > 0 && distance > 0;) {
            const QPointF offset = ret.coordinate - points[i];
            distance -= std::hypot(offset.x(), offset.y());
            ret = {path, i, points[i]};
        }
    }
    return ret;
}

/** Find the closest place to a position on a part of the route. If the route goes back on the same street this is the
 * place on the way back, otherwise the part up to the turn would still be shown. */
RoutePlace MapRoute::closest(const RoutePlace &from, const RoutePlace &to, QPointF position) const {
    constexpr double tolerance = 0.1; /* the vehicle isn't exactly on the line */
    RoutePlace ret = to;
    double closest = std::numeric_limits<double>::infinity();
    for (size_t path = from.path; path <= to.path && path < m_paths.size(); path++) {
        const RoutePath &points = m_paths[path];
        const size_t first = path == from.path ? from.point : 0;
        const size_t last = path == to.path ? to.point : points.size();
        for (size_t i = first; i <= last && i + 1 < points.size(); i++) {
            const QPointF p = path == from.path && i == from.point ? from.coordinate : points[i];
            const QPointF line = (path == to.path && i == to.point ? to.coordinate : points[i + 1]) - p;
            const double length_squared = QPointF::dotProduct(line, line);
            const double part =
                length_squared > 0 ? std::clamp(QPointF::dotProduct(position - p, line) / length_squared, 0.0, 1.0) : 1;
            const QPointF place = p + line * part, offset = position - place;
            const double distance = std::hypot(offset.x(), offset.y());
            if (distance > closest + tolerance) continue;
            closest = std::min(closest, distance);
            ret = {path, i, place};
        }
    }
    return ret;
}

/** The vehicle that is shown gets there later. It is only searched where it can be: after the place where it was, and
 * not further behind than the camera allows. The route may pass the same place several times. */
void MapRoute::useProgress(const RoutePlace &progress) {
    const RoutePlace first =
        behind(progress, MapCameraController::jump_distance * mercator_scale(progress.coordinate.y()));
    if (!m_progress || isBefore(m_shown, first) || !isBefore(m_shown, progress)) m_shown = first;
    m_progress = progress;
}

RouteRibbon::Start MapRoute::findStart() {
    if (!m_ribbon || !m_progress) return {};
    m_shown = m_camera && m_camera->vehicleValid() ? closest(m_shown, *m_progress, m_camera->vehicleCoordinate())
                                                   : *m_progress;
    return m_ribbon->startAt(m_shown);
}

void MapRoute::updateStart() {
    const RouteRibbon::Start start = findStart();
    if (start == m_start) return;
    m_start = start;
    emit startChanged();
}

void MapRoute::setProgress(const RoutePlace &progress) {
    if (progress == m_progress) return;
    useProgress(progress);
    updateStart();
}

void MapRoute::setPaths(std::vector<RoutePath> paths, const std::optional<RoutePlace> &progress) {
    m_paths = std::move(paths);
    auto ribbon = std::make_shared<const RouteRibbon>(m_paths);
    m_ribbon = ribbon->parts.empty() ? nullptr : std::move(ribbon);
    m_progress.reset();
    if (progress) useProgress(*progress);
    m_start = findStart();
    emit routeChanged();
}
