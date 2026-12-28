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

/** Find the last place that is the same on both routes */
static RoutePlace find_fork(const std::vector<RoutePath> &paths, const std::vector<RoutePath> &others) {
    RoutePlace ret;
    /* they can also be the same nowhere */
    if (!paths.empty() && !paths.front().empty()) ret.coordinate = paths.front().front();
    for (size_t path = 0; path < std::min(paths.size(), others.size()); path++) {
        const auto [end, other] = std::ranges::mismatch(paths[path], others[path]);
        if (end == paths[path].begin()) break;
        const auto last = static_cast<size_t>(end - paths[path].begin()) - 1;
        ret = {path, last, paths[path][last]};
        if (end != paths[path].end() || other != others[path].end()) break;
    }
    return ret;
}

OtherRoute::OtherRoute(std::shared_ptr<const RouteLines> route, const RouteLines &current)
    : lines(std::move(route)), ribbon(std::make_shared<const RouteRibbon>(lines->paths)) {
    if (lines->paths.empty()) return;
    const RoutePlace fork = find_fork(lines->paths, current.paths);
    start = ribbon->startAt(fork);
    area = QRectF(fork.coordinate, QSizeF(1, 1));
    for (size_t path = fork.path; path < lines->paths.size(); path++) {
        const RoutePath &points = lines->paths[path];
        for (size_t i = path == fork.path ? fork.point : 0; i < points.size(); i++)
            area |= QRectF(points[i], QSizeF(1, 1));
    }
}

OtherRoute::OtherRoute(const RouteResult &route, const RouteLines &current)
    : OtherRoute(std::make_shared<const RouteLines>(route), current) {}

OtherRoute::OtherRoute(std::vector<RoutePath> paths, const RouteLines &current)
    : OtherRoute(std::make_shared<const RouteLines>(std::move(paths)), current) {}

RouteReader::RouteReader(NavitInterface &navit) : m_navit(navit) {
    connect(&navit.getSignals(), &NavitSignals::destinationChanged, this, &RouteReader::read);
    connect(&navit.getSignals(), &NavitSignals::routesChanged, this, &RouteReader::read);
    connect(&navit.getSignals(), &NavitSignals::routeChanged, this, &RouteReader::read);
    /* nothing else depends on the position, and this comes with each one */
    connect(&navit.getSignals(), &NavitSignals::routeProgressChanged, this, [this] { readRoute(m_navit.get_route()); });
}

void RouteReader::read() {
    readPreview();
    const Router *router = m_navit.get_route();
    readRoute(router);
    if (!router) return;
    readOthers(router);
    readEnds(router);
}

void RouteReader::readPreview() {
    if (std::exchange(m_preview, m_navit.getShownLines()) == m_preview) return;
    std::vector<OtherRoute> preview;
    if (m_preview) preview.emplace_back(*m_preview, RouteLines());
    emit previewRead(preview);
}

/** They only have to be made again if there are others, or if they leave another route */
void RouteReader::readOthers(const Router *router) {
    std::vector<std::shared_ptr<const RouteResult>> routes = router->routes();
    std::erase_if(routes, [this](const auto &route) { return route->number == m_lines->number; });
    std::vector<uint64_t> numbers{m_lines->number};
    for (const auto &route : routes) numbers.push_back(route->number);
    if (numbers == m_others) return;
    m_others = std::move(numbers);
    std::vector<OtherRoute> others;
    for (const auto &route : routes) others.emplace_back(*route, *m_lines);
    emit othersRead(others);
}

void RouteReader::readEnds(const Router *router) {
    std::vector<QPointF> ends;
    const auto add = [&](const Point2i &point, projection pro) {
        const Point2i p = convert_projection(point, pro, router->routeProjection());
        ends.emplace_back(p.x, p.y);
    };
    for (const RouteWaypoint &waypoint : router->destinations()) add(waypoint.point, waypoint.pro);
    const bool outdated = !ends.empty() && router->routes().empty();
    if (outdated) {
        if (const std::optional<GeoCoord> position = m_navit.getVehicleState().knownPosition()) {
            if (const std::optional<Point2i> p = from_geo(router->routeProjection(), *position))
                ends.emplace_back(p->x, p->y);
        }
        /* a vehicle that drives while there is no route changes the view only if that can be seen */
        if (m_outdated && ends.size() == m_ends.size() && std::equal(ends.begin(), ends.end() - 1, m_ends.begin()))
            return;
    }
    if (ends == m_ends && outdated == m_outdated) return;
    m_ends = ends;
    m_outdated = outdated;
    emit endsRead(ends, outdated);
}

void RouteReader::readRoute(const Router *router) {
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
    m_reader.reset();
    m_navit = navit;
    if (navit) {
        m_reader.reset(new RouteReader(navit->getNavit()));
        connect(m_reader.get(), &RouteReader::routeRead, this, &MapRoute::setLines);
        connect(m_reader.get(), &RouteReader::progressRead, this, &MapRoute::setProgress);
        connect(m_reader.get(), &RouteReader::othersRead, this, &MapRoute::setOthers);
        connect(m_reader.get(), &RouteReader::endsRead, this, &MapRoute::setEnds);
        connect(m_reader.get(), &RouteReader::previewRead, this, &MapRoute::setPreview);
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

/** Something else has to fit into the view if all of the route is shown */
void MapRoute::updateOverview() {
    if (m_camera && m_camera->mode() == CameraDirector::Mode::Overview) showRoute();
}

const std::vector<OtherRoute> &MapRoute::others() const {
    static const std::vector<OtherRoute> none;
    if (!m_preview.empty()) return m_preview;
    return m_show_others ? m_others : none;
}

void MapRoute::setShowOthers(bool show) {
    if (m_show_others == show) return;
    m_show_others = show;
    emit othersChanged();
    if (m_outdated) emit routeChanged();
    updateOverview();
}

void MapRoute::setOthers(std::vector<OtherRoute> others) {
    m_others = std::move(others);
    if (!m_show_others) return;
    emit othersChanged();
    updateOverview();
}

void MapRoute::setPreview(std::vector<OtherRoute> preview) {
    m_preview = std::move(preview);
    emit othersChanged();
    updateOverview();
}

void MapRoute::setEnds(std::vector<QPointF> ends, bool outdated) {
    m_ends = std::move(ends);
    if (std::exchange(m_outdated, outdated) != outdated && m_show_others) emit routeChanged();
    updateOverview();
}

QRectF MapRoute::routeArea() const {
    QRectF area;
    const auto add = [&](const QRectF &other) { area = area.isNull() ? other : area.united(other); };
    const auto add_point = [&](const QPointF &p) { add(QRectF(p, QSizeF(1, 1))); };
    if (!m_outdated && m_preview.empty()) {
        for (size_t path = m_progress ? m_progress->path : 0; path < paths().size(); path++) {
            const RoutePath &points = paths()[path];
            for (size_t i = m_progress && path == m_progress->path ? m_progress->point + 1 : 0; i < points.size(); i++)
                add_point(points[i]);
        }
        if (m_progress && !area.isNull()) add_point(m_progress->coordinate);
    }
    for (const OtherRoute &other : others()) add(other.area);
    if (area.isNull()) {
        for (const QPointF &p : m_ends) add(QRectF(p.x() - 200, p.y() - 200, 400, 400));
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
    updateOverview();
}
