#include "map_route.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "coord.h"
#include "core/core_thread.h"
#include "core/router.h"

/** The same lines as RouteResult::geometryAhead() for the start, but with each point of the segments */
RouteLines::RouteLines(const RouteResult &route) : number(route.number) {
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

RouteLines::RouteLines(std::vector<RoutePath> paths) : paths(std::move(paths)) {
    for (quint32 i = 0; i < this->paths.size(); i++) m_segments.push_back({i, 0});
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
        m_lines.reset();
        emit routeRead(std::make_shared<const RouteLines>(), {});
        return;
    }
    const RouteState state = router->state();
    if (m_lines && m_lines->number == state.route->number) {
        emit progressRead(m_lines->placeOf(state.progress));
        return;
    }
    m_lines = std::make_shared<const RouteLines>(*state.route);
    emit routeRead(m_lines, m_lines->placeOf(state.progress));
}

void MapRoute::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    /* it may be reading the route, and what it has already sent is not for the new one */
    if (m_reader) disconnect(m_reader.get(), nullptr, this, nullptr);
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteReader(navit->getNavit()));
        connect(m_reader.get(), &RouteReader::routeRead, this, &MapRoute::setLines);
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
    for (size_t path = m_progress ? m_progress->path : 0; path < paths().size(); path++) {
        const RoutePath &points = paths()[path];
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

/** Get the place that is some way after another one, or the end of the route */
RoutePlace MapRoute::ahead(RoutePlace place, double distance) const {
    while (place.path < paths().size()) {
        const RoutePath &points = paths()[place.path];
        const bool is_gap = place.point + 1 >= points.size();
        if (is_gap && place.path + 1 == paths().size()) break;
        const RoutePlace next = is_gap ? RoutePlace{place.path + 1, 0, paths()[place.path + 1].front()}
                                       : RoutePlace{place.path, place.point + 1, points[place.point + 1]};
        const QPointF line = next.coordinate - place.coordinate;
        const double length = std::hypot(line.x(), line.y());
        if (distance < length) {
            if (is_gap) return next;
            place.coordinate += line * (distance / length);
            break;
        }
        distance -= length;
        place = next;
    }
    return place;
}

/** Get the place that is some way before another one, or the start of the route */
RoutePlace MapRoute::behind(RoutePlace place, double distance) const {
    while (place.path < paths().size()) {
        const RoutePath &points = paths()[place.path];
        const QPointF line = place.coordinate - points[place.point];
        const double length = std::hypot(line.x(), line.y());
        if (distance < length) {
            place.coordinate -= line * (distance / length);
            break;
        }
        distance -= length;
        place.coordinate = points[place.point];
        if (place.point > 0) {
            place.point--;
            continue;
        }
        if (place.path == 0) break;
        const RoutePath &previous = paths()[place.path - 1];
        const QPointF gap = place.coordinate - previous.back();
        distance -= std::hypot(gap.x(), gap.y());
        if (distance < 0) break;
        place = {place.path - 1, previous.size() - 1, previous.back()};
    }
    return place;
}

RouteRibbon::Start MapRoute::findStart() const {
    if (!m_ribbon) return {};
    /* The core sends the route and the position separately, so that one of them can be for another route for a moment.
     */
    if (m_camera && m_camera->vehicleValid()) {
        const VehicleMotion::Sample &vehicle = m_camera->vehicle();
        if (vehicle.progress && vehicle.progress->route == m_lines->number) {
            const RoutePlace place = m_lines->placeOf(*vehicle.progress);
            return m_ribbon->startAt(vehicle.ahead < 0 ? behind(place, -vehicle.ahead) : ahead(place, vehicle.ahead));
        }
    }
    return m_progress ? m_ribbon->startAt(*m_progress) : RouteRibbon::Start();
}

void MapRoute::updateStart() {
    const RouteRibbon::Start start = findStart();
    if (start == m_start) return;
    m_start = start;
    emit startChanged();
}

void MapRoute::setProgress(const RoutePlace &progress) {
    if (progress == m_progress) return;
    m_progress = progress;
    updateStart();
}

void MapRoute::setPaths(std::vector<RoutePath> paths, const std::optional<RoutePlace> &progress) {
    setLines(std::make_shared<const RouteLines>(std::move(paths)), progress);
}

void MapRoute::setLines(std::shared_ptr<const RouteLines> lines, const std::optional<RoutePlace> &progress) {
    m_lines = std::move(lines);
    auto ribbon = std::make_shared<const RouteRibbon>(m_lines->paths);
    m_ribbon = ribbon->parts.empty() ? nullptr : std::move(ribbon);
    m_progress = progress;
    m_start = findStart();
    emit routeChanged();
}
