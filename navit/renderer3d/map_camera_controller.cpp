#include "map_camera_controller.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QQuickItem>

#include "core/core_thread.h"
#include "core/map_transform.h"

/** The origin moves in steps of the size of the biggest tile that is built from exact numbers */
static constexpr double origin_step = 1 << 14;

/** Difference between two directions in degrees, from -180 to 180 */
static double angle_difference(double from, double to) { return std::remainder(to - from, 360.0); }

static double normalize_angle(double angle) {
    const double ret = std::fmod(angle, 360.0);
    return ret < 0 ? ret + 360 : ret;
}

/** Time in milliseconds until the core gets to know that the center has changed */
static constexpr int center_delay = 200;

/** In seconds, how long the camera needs back to a vehicle that is still in view, and to one that is #max_flight away
 */
static constexpr double shortest_flight = 1, longest_flight = 2;
/** As a part of the diagonal of the view. Nothing could be recognized on the way from further away. */
static constexpr double max_flight = 2;
/** The same for the zoom, in levels */
static constexpr double max_flight_zoom = 4;

/** Per second, how fast the vehicle gets to the middle of the free part of the map. A drawer needs 0.25 s to open. */
static constexpr double shift_stiffness = 14;
/** In seconds. The picture in which a drawer opens can take longer than the other ones, the map would jump after it. */
static constexpr double max_shift_step = 1 / 30.;

/** Part of the way that is covered in a frame, independent of the frame rate */
static double ease(double seconds, double duration) { return 1 - std::exp(-seconds * 4 / duration); }

MapCameraController::MapCameraController(QObject *parent) : QObject(parent) {
    m_center_timer.setSingleShot(true);
    m_center_timer.setInterval(center_delay);
    connect(&m_center_timer, &QTimer::timeout, this, &MapCameraController::sendCenter);
}

/** The next start of Navit shows it again, and another view of the map begins there */
void MapCameraController::sendCenter() const {
    if (!m_navit) return;
    /* a view that was just replaced still exists for a moment, and the new one has its own place already */
    if (const auto *view = qobject_cast<const QQuickItem *>(parent()); view && !view->window()) return;
    const QPoint center = m_camera.center.toPoint();
    struct pcoord position = {projection_mg, center.x(), center.y()};
    m_navit->getNavit().set_center(&position, 0);
}

void MapCameraController::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_navit = navit;
    if (navit) {
        NavitInterface &core = navit->getNavit();
        Point2i center;
        long scale = 16;
        CoreThread::run(
            [&] {
                center = core.get_trans()->center();
                scale = core.get_trans()->scale();
            },
            true);
        MapCamera camera = m_camera;
        camera.center = QPointF(center.x, center.y);
        camera.zoom = std::clamp(14 - std::log2(scale / 16.0), MapCamera::min_zoom, MapCamera::max_zoom);
        m_target_zoom = camera.zoom;
        setCamera(camera);

        m_director.setMode(core.isFollowingVehicle() ? CameraDirector::Mode::Cruise : CameraDirector::Mode::Free);
        m_orientation = core.getOrientation();
        m_tracking = core.isTracking();
        navit->setMapMoved(!followVehicle());
        if (!followVehicle()) saveSettings();
        emit settingsChanged();

        connect(&core.getSignals(), &NavitSignals::vehicleMoved, this, &MapCameraController::readVehicle);
        readVehicle();
    }
    emit navitChanged();
}

void MapCameraController::setCamera(MapCamera camera) {
    camera.zoom = std::clamp(camera.zoom, MapCamera::min_zoom, MapCamera::max_zoom);
    camera.pitch = std::clamp(camera.pitch, 0.0, MapCamera::max_pitch);
    camera.yaw = normalize_angle(camera.yaw);
    const double limit = 20000000;
    camera.center = {std::clamp(camera.center.x(), -limit, limit), std::clamp(camera.center.y(), -limit, limit)};
    if (camera == m_camera) return;
    if (m_navit && camera.center != m_camera.center && !m_center_timer.isActive()) m_center_timer.start();
    m_camera = camera;
    if (m_navit) {
        const QPoint center = camera.center.toPoint();
        m_navit->setMapCenter({{center.x(), center.y()}, projection_mg});
    }

    const QPointF offset = camera.center - m_origin;
    const double step = std::max(origin_step, std::exp2(std::ceil(std::log2(camera.distance()))));
    if (std::max(std::abs(offset.x()), std::abs(offset.y())) > 2 * step || (m_origin.isNull() && !offset.isNull())) {
        m_origin = {std::round(camera.center.x() / step) * step, std::round(camera.center.y() / step) * step};
        emit originChanged();
        /* everything in the scene has another position */
        if (m_ticking) m_told.camera.viewport = {};
        emit vehicleChanged();
    }
    if (m_ticking) return;
    if (m_calm && m_watched) return setAnimating(true);
    tellMoved(true);
}

/** How far the screen has moved since somebody was told about it */
double MapCameraController::movedPixels() const {
    constexpr double much = 1e6;
    if (m_told.camera.viewport != m_camera.viewport) return much;
    double ret = 0;
    const auto add = [&](std::optional<QPointF> from, std::optional<QPointF> to) {
        ret = std::max(ret, from && to ? std::hypot(to->x() - from->x(), to->y() - from->y()) : much);
    };
    if (m_told.camera != m_camera) {
        const double width = m_camera.viewport.width(), height = m_camera.viewport.height();
        for (const QPointF corner : {QPointF(0, 0), QPointF(width, 0), QPointF(0, height), QPointF(width, height)}) {
            const QPointF position = m_told.camera.movablePosition(corner);
            const std::optional<QPointF> place = m_told.camera.screenToGround(position);
            add(position, place ? m_camera.groundToScreen(*place) : std::nullopt);
        }
    }
    if (m_told.vehicle.position != m_vehicle.position || m_told.vehicle.heading != m_vehicle.heading) {
        const auto place = [](const MapCamera &camera, const VehicleMotion::Sample &vehicle) {
            return camera.groundToScreen(vehicle.position);
        };
        /* it is behind the camera if there is no place, and has to be seen when it comes from there */
        if (const auto from = place(m_told.camera, m_told.vehicle), to = place(m_camera, m_vehicle); from || to)
            add(from, to);
        /* the tip of the arrow */
        constexpr double size = 30, radian = std::numbers::pi / 180;
        ret = std::max(ret, std::abs(angle_difference(m_told.vehicle.heading, m_vehicle.heading)) * radian * size);
    }
    return ret;
}

/** @param always Also if it can hardly be seen */
void MapCameraController::tellMoved(bool always) {
    const bool camera_moved = m_told.camera != m_camera, vehicle_moved = !(m_told.vehicle == m_vehicle);
    if (!camera_moved && !vehicle_moved) return;
    if (!always && m_smallest_step > 0 && movedPixels() < m_smallest_step) return;
    m_told = {m_camera, m_vehicle};
    if (vehicle_moved) emit vehicleChanged();
    if (camera_moved) emit cameraChanged();
}

void MapCameraController::setSmallestStep(double pixels) {
    if (m_smallest_step == pixels) return;
    m_smallest_step = pixels;
    emit settingsChanged();
}

void MapCameraController::setWatched(bool watched) {
    if (m_watched == watched) return;
    m_watched = watched;
    settle();
}

/** Show everything where it belongs now, nobody sees how it gets there */
void MapCameraController::settle() {
    if (m_vehicle.moving) m_vehicle = m_motion.sample(m_clock());
    MapCamera camera = m_camera;
    if (vehicleValid() && followVehicle()) {
        if (m_orientation == -1) m_target_yaw = vehicleHeading();
        updateScene();
        m_director.showAtOnce();
        m_director.advance(0, m_scene);
        if (const std::optional<double> zoom = m_director.zoom()) setTargetZoom(*zoom);
        if (const std::optional<double> pitch = m_director.pitch()) m_target_pitch = *pitch;
    }
    m_flight.reset();
    m_lead = targetLead();
    camera.pitch = m_target_pitch;
    camera.yaw = m_target_yaw;
    if (camera.zoom != m_target_zoom) {
        const std::optional<QPointF> fixed = m_zoom_at_position ? camera.screenToGround(m_zoom_position) : std::nullopt;
        camera.zoom = m_target_zoom;
        if (fixed) camera.moveTo(*fixed, m_zoom_position);
    }
    if (m_target_center) camera.center = m_target_center->coordinate;
    m_target_center.reset();
    if (camera.shift != targetShift()) {
        const QPointF position = m_held.value_or(QPointF(camera.viewport.width(), camera.viewport.height()) / 2);
        const std::optional<QPointF> fixed = followVehicle() ? std::nullopt : camera.screenToGround(position);
        resetShift(camera);
        if (fixed) camera.moveTo(*fixed, position);
    }
    if (vehicleValid() && followVehicle()) followPosition(camera);
    m_ticking = true;
    setCamera(camera);
    m_ticking = false;
    tellMoved(true);
    setAnimating(m_vehicle.moving);
}

void MapCameraController::setViewport(QSizeF viewport) {
    if (viewport.isEmpty()) return;
    MapCamera camera = m_camera;
    camera.viewport = viewport;
    setCamera(camera);
    /* nothing else moves a parked vehicle to its place, and the free area may have changed before the size */
    if (targetShift() != m_camera.shift || isVehicleOffPlace()) setAnimating(true);
    changeScene();
    if (mode() == CameraDirector::Mode::Overview) emit routeAreaRequested();
}

void MapCameraController::setFreeArea(const QRectF &area) {
    if (freeArea() == area) return;
    m_scene.free = area;
    emit settingsChanged();
    if (mode() == CameraDirector::Mode::Overview) emit routeAreaRequested();
    if (targetShift() != m_camera.shift) setAnimating(true);
    changeScene();
}

void MapCameraController::setCoveredTop(double height) {
    if (coveredTop() == height) return;
    m_scene.covered = height;
    emit settingsChanged();
    changeScene();
}

/** A vehicle that stands before a junction doesn't send anything new, but the view has to fit again */
void MapCameraController::changeScene() {
    if (m_flight && m_flight->passed == 0) {
        /* A panel closes when the map goes back to the vehicle, and that is told in any order. The view was chosen for
         * the space beside the panel then. */
        m_director.showAtOnce();
        flyToVehicle();
        return;
    }
    if (m_director.mode() == CameraDirector::Mode::Approach) setAnimating(true);
}

void MapCameraController::setCenter(const GeoCoord &center) {
    setFollowVehicle(false);
    MapCamera camera = m_camera;
    resetShift(camera);
    camera.center = mercator_from_geo(center);
    setCamera(camera);
}

void MapCameraController::setZoomLevel(double zoom) {
    MapCamera camera = m_camera;
    camera.zoom = zoom;
    setCamera(camera);
    m_target_zoom = m_camera.zoom;
}

void MapCameraController::setYaw(double yaw) {
    m_flight.reset();
    MapCamera camera = m_camera;
    camera.yaw = yaw;
    setCamera(camera);
    m_target_yaw = m_camera.yaw;
    if (m_orientation != qRound(m_camera.yaw)) {
        m_orientation = qRound(m_camera.yaw);
        emit settingsChanged();
    }
    if (targetLead() != m_lead) setAnimating(true);
}

void MapCameraController::setPitch(double pitch) {
    pitch = std::clamp(pitch, 0.0, MapCamera::max_pitch);
    m_flight.reset();
    m_director.setAutoPitch(pitch > 0);
    if (m_settings) {
        m_settings->pitch = pitch;
        m_settings->auto_pitch = pitch > 0;
    }
    m_target_pitch = pitch;
    if (m_pitch != pitch) {
        m_pitch = pitch;
        emit settingsChanged();
    }
    setAnimating(true);
}

void MapCameraController::rotateTo(double yaw) {
    m_target_yaw = normalize_angle(yaw);
    if (m_target_yaw != m_camera.yaw) setAnimating(true);
}

void MapCameraController::setOrientation(int orientation) {
    if (orientation != -1) orientation = qRound(normalize_angle(orientation));
    m_flight.reset();
    if (m_settings) m_settings->orientation = orientation;
    if (m_orientation != orientation) {
        m_orientation = orientation;
        emit settingsChanged();
    }
    if (orientation != -1)
        rotateTo(orientation);
    else if (vehicleValid())
        rotateTo(vehicleHeading());
    if (targetLead() != m_lead) setAnimating(true);
}

void MapCameraController::setFollowVehicle(bool follow) {
    setMode(follow ? CameraDirector::Mode::Cruise : CameraDirector::Mode::Free);
}

void MapCameraController::setMode(CameraDirector::Mode mode) {
    const bool followed = followVehicle();
    m_director.setMode(mode);
    if (m_navit) m_navit->setMapMoved(mode == CameraDirector::Mode::Free);
    if (mode != CameraDirector::Mode::Overview) m_target_center.reset();
    if (followVehicle()) m_held.reset();
    if (targetShift() != m_camera.shift) setAnimating(true);
    if (followVehicle() == followed) return;
    if (followed) {
        saveSettings();
        if (m_flight) {
            /* the user stops it, and sees what is there now */
            m_target_zoom = m_camera.zoom;
            m_target_yaw = m_camera.yaw;
            m_target_pitch = m_camera.pitch;
            m_flight.reset();
        }
    }
    else {
        m_director.resumeZoom();
        restoreSettings();
        flyToVehicle();
    }
    emit settingsChanged();
}

void MapCameraController::saveSettings() {
    m_settings = {
        .orientation = m_orientation,
        .yaw = m_target_yaw,
        .pitch = m_pitch,
        .auto_pitch = m_director.autoPitch(),
        .zoom = m_target_zoom};
}

void MapCameraController::restoreSettings() {
    if (!m_settings) return;
    m_orientation = m_settings->orientation;
    m_target_yaw = m_orientation == -1 ? m_settings->yaw : m_orientation;
    m_pitch = m_target_pitch = m_settings->pitch;
    m_director.setAutoPitch(m_settings->auto_pitch);
    setTargetZoom(m_settings->zoom);
    m_settings.reset();
    /* there is no flight if nobody knows where the vehicle is, but the map has to look like that again */
    setAnimating(true);
}

void MapCameraController::returnToVehicle() {
    if (!followVehicle()) {
        setMode(CameraDirector::Mode::Cruise);
        return;
    }
    if (!m_director.zoomPaused()) return;
    m_director.resumeZoom();
    flyToVehicle();
    emit settingsChanged();
}

/**
 * Begin with the way to where the vehicle is followed
 *
 * All parts of the view get there at the same time. The usual way to follow it is faster, and each part would be there
 * at another time.
 */
void MapCameraController::flyToVehicle() {
    m_flight.reset();
    if (!vehicleValid()) return;
    updateScene();
    m_director.advance(0, m_scene);
    if (const std::optional<double> zoom = m_director.zoom()) setTargetZoom(*zoom);
    MapCamera camera = m_camera;
    followPosition(camera);
    const QPointF offset = (m_camera.center - camera.center) / m_camera.resolution();
    camera.zoom = std::min(m_camera.zoom, m_target_zoom);
    const double pixels = std::hypot(offset.x(), offset.y()) * m_camera.resolution() / camera.resolution();
    const double part = pixels / std::hypot(m_camera.viewport.width(), m_camera.viewport.height()) / max_flight;
    const bool is_far = part > 1 || std::abs(m_target_zoom - m_camera.zoom) > max_flight_zoom;
    m_flight = {
        .from = m_camera,
        .lead = m_lead,
        .offset = offset,
        .turn = 0,
        .duration = is_far ? 0 : std::lerp(shortest_flight, longest_flight, part)};
    setAnimating(true);
}

void MapCameraController::setAutoZoom(bool auto_zoom) {
    if (autoZoom() == auto_zoom && !m_director.zoomPaused()) return;
    m_flight.reset();
    /* the user wants to keep the one that is shown now */
    if (m_settings && !auto_zoom) m_settings->zoom = m_target_zoom;
    m_director.setAutoZoom(auto_zoom);
    updateScene();
    m_director.advance(0, m_scene);
    emit settingsChanged();
    if (followVehicle() && vehicleValid()) setAnimating(true);
}

void MapCameraController::setTracking(bool tracking) {
    if (m_tracking == tracking) return;
    m_tracking = tracking;
    if (m_navit) {
        CoreThread::post([navit = m_navit, tracking] {
            if (navit) navit->getNavit().setTracking(tracking);
        });
    }
    emit settingsChanged();
}

void MapCameraController::setAnimating(bool animating) {
    if (m_animating == animating) return;
    m_animating = animating;
    emit animatingChanged();
}

/** There is only more space ahead of the vehicle if this is always above it */
double MapCameraController::targetLead() const { return m_orientation == -1 ? m_director.lead() : 0; }

/** Only a map that follows the vehicle makes space for something else, the user has chosen the place of any other */
double MapCameraController::targetShift() const {
    return vehicleValid() && followVehicle() ? CameraDirector::shiftFor(freeArea(), m_camera.viewport) : 0;
}

/**
 * @brief Move the vehicle to the middle of the part that isn't covered, or back
 *
 * @return Whether something has changed
 */
bool MapCameraController::moveToFreeArea(MapCamera &camera, double seconds) {
    const double target = targetShift();
    if (camera.shift == target && m_shift_change == 0) return false;
    /* one place of a map that doesn't follow the vehicle stays where it is */
    const QPointF position = m_held.value_or(QPointF(camera.viewport.width(), camera.viewport.height()) / 2);
    const std::optional<QPointF> fixed = followVehicle() ? std::nullopt : camera.screenToGround(position);
    CameraDirector::follow(camera.shift, m_shift_change, target, shift_stiffness, std::min(seconds, max_shift_step));
    /* less than a tenth of a pixel */
    if (std::abs(camera.shift - target) < 5e-5 && std::abs(m_shift_change) < 1e-3) {
        camera.shift = target;
        m_shift_change = 0;
    }
    if (fixed) camera.moveTo(*fixed, position);
    return true;
}

/** The map is shown at another place at once, nothing has to glide there */
void MapCameraController::resetShift(MapCamera &camera) {
    camera.shift = targetShift();
    m_shift_change = 0;
}

void MapCameraController::followPosition(MapCamera &camera) const {
    camera.moveTo(vehicleCoordinate(), CameraDirector::placeOfVehicle(camera, m_lead));
}

/** Find out where the next maneuvers are from the vehicle that is shown. It moves between two positions. */
void MapCameraController::updateScene() {
    const QPointF vehicle = vehicleCoordinate();
    m_scene.heading = vehicleHeading();
    m_scene.meter = mercator_scale(vehicle.y());
    m_scene.viewport = m_camera.viewport;
    m_scene.heading_up = m_orientation == -1;
    m_scene.yaw = m_scene.heading_up ? m_scene.heading : m_target_yaw;
    m_scene.pitch = m_target_pitch;
    const std::optional<RouteProgress> &progress = m_vehicle.progress;
    m_scene.on_route = vehicleValid() && progress && progress->route == m_maneuver_route;
    m_scene.junctions.clear();
    if (!m_scene.on_route) return;
    const double left = progress->remainingDistance - m_vehicle.ahead / m_scene.meter;
    for (const ManeuverPlace &maneuver : m_maneuvers) {
        m_scene.junctions.push_back(
            {.position = QPointF(maneuver.position.x, maneuver.position.y) - vehicle,
             .distance = left - maneuver.remainingDistance,
             .begin = static_cast<double>(maneuver.announceDistance)});
    }
}

/** Whether the vehicle isn't shown where it belongs, by more than can be seen */
bool MapCameraController::isVehicleOffPlace() const {
    if (!vehicleValid() || !followVehicle()) return false;
    MapCamera camera = m_camera;
    followPosition(camera);
    const QPointF distance = camera.center - m_camera.center;
    return std::hypot(distance.x(), distance.y()) > 0.01 * camera.resolution();
}

/** Move each part of the view closer to where it should be, return whether something is left */
bool MapCameraController::moveToTargets(MapCamera &camera, double seconds) {
    bool active = false;
    if (const double difference = targetLead() - m_lead; difference != 0) {
        m_lead = std::abs(difference) < 0.0005 ? targetLead() : m_lead + difference * ease(seconds, 0.6);
        active = true;
    }
    if (const double difference = m_target_pitch - camera.pitch; difference != 0) {
        camera.pitch = std::abs(difference) < 0.01 ? m_target_pitch : camera.pitch + difference * ease(seconds, 0.6);
        active = true;
    }
    if (const double difference = angle_difference(camera.yaw, m_target_yaw); std::abs(difference) > 1e-9) {
        camera.yaw =
            std::abs(difference) < 0.05 ? m_target_yaw : normalize_angle(camera.yaw + difference * ease(seconds, 0.6));
        active = true;
    }
    const double before = camera.resolution();
    if (const double difference = m_target_zoom - camera.zoom; difference != 0) {
        const std::optional<QPointF> fixed = m_zoom_at_position ? camera.screenToGround(m_zoom_position) : std::nullopt;
        camera.zoom = std::abs(difference) < 0.002 ? m_target_zoom : camera.zoom + difference * ease(seconds, 0.5);
        if (fixed) camera.moveTo(*fixed, m_zoom_position);
        active = true;
    }
    if (m_target_center) {
        const QPointF step = m_target_center->coordinate - camera.center;
        const double target = std::exp2(14 - m_target_zoom), zoom_left = before - target;
        const bool with_zoom = m_target_center->with_zoom && zoom_left != 0;
        if (std::hypot(step.x(), step.y()) < 0.5 * camera.resolution() && !with_zoom) {
            camera.center = m_target_center->coordinate;
            m_target_center.reset();
        }
        else {
            /* one place stays where it is on the screen if this is the same part as the one of the resolution */
            camera.center += step * (with_zoom ? (before - camera.resolution()) / zoom_left : ease(seconds, 0.5));
        }
        active = true;
    }
    if (vehicleValid() && followVehicle()) {
        const QPointF last = camera.center;
        followPosition(camera);
        /* get there quickly if the vehicle isn't in view yet, and stay on it afterwards */
        const QPointF step = camera.center - last;
        const double pixels = std::hypot(step.x(), step.y()) / camera.resolution();
        if (pixels > 40 && pixels < 5000) {
            camera.center = last + step * ease(seconds, 0.5);
            active = true;
        }
    }
    return active;
}

/** Go on with the way back. The vehicle can drive and turn meanwhile, and the zoom that is needed can change. */
void MapCameraController::advanceFlight(MapCamera &camera, double seconds) {
    Flight &flight = *m_flight;
    flight.passed += seconds;
    const double part = flight.passed < flight.duration ? flight.passed / flight.duration : 1;
    const double t = part * part * (3 - 2 * part); /* it starts and stops smoothly */
    flight.turn += angle_difference(flight.from.yaw + flight.turn, m_target_yaw);
    camera.zoom = std::lerp(flight.from.zoom, m_target_zoom, t);
    camera.pitch = std::lerp(flight.from.pitch, m_target_pitch, t);
    camera.yaw = part < 1 ? normalize_angle(flight.from.yaw + flight.turn * t) : m_target_yaw;
    m_lead = std::lerp(flight.lead, targetLead(), t);
    followPosition(camera);
    camera.center += flight.offset * ((1 - t) * camera.resolution());
    if (part >= 1) m_flight.reset();
}

void MapCameraController::tick(double seconds) {
    if (!m_animating || !m_watched) return;
    seconds = std::clamp(seconds, 0.0, 0.25);
    m_ticking = true;
    MapCamera camera = m_camera;
    bool active = false;

    if (m_vehicle.moving) {
        showVehicle(m_motion.sample(nextFrameTime()));
        active = m_vehicle.moving;
    }
    if (vehicleValid() && followVehicle()) {
        if (m_orientation == -1) m_target_yaw = vehicleHeading();
        updateScene();
        if (m_director.advance(seconds, m_scene)) active = true;
        if (const std::optional<double> zoom = m_director.zoom()) setTargetZoom(*zoom);
        if (const std::optional<double> pitch = m_director.pitch()) m_target_pitch = *pitch;
    }

    if (moveToFreeArea(camera, seconds)) active = true;
    if (m_flight) {
        advanceFlight(camera, seconds);
        active = true;
    }
    else if (moveToTargets(camera, seconds)) {
        active = true;
    }
    setCamera(camera);
    m_ticking = false;
    /* what was too little for a picture until now is there with the last one */
    tellMoved(!active || m_calm);
    setAnimating(active);
}

QPoint MapCameraController::coordinateAt(double x, double y) const {
    return m_camera.screenToGround({x, y}).value_or(m_camera.center).toPoint();
}

GeoCoord MapCameraController::geoAt(double x, double y) const {
    return geo_from_mercator(m_camera.screenToGround({x, y}).value_or(m_camera.center));
}

/** Everything above this is too far away to be moved in a useful way */
static QPointF grab_position(const MapCamera &camera, QPointF position) {
    if (camera.pitch > 30) position.setY(std::max(position.y(), camera.viewport.height() * 0.15));
    return camera.movablePosition(position);
}

void MapCameraController::grab(QPointF position) {
    m_grabbed = m_camera.screenToGround(grab_position(m_camera, position)).value_or(m_camera.center);
}

void MapCameraController::moveGrabbed(QPointF position) {
    setFollowVehicle(false);
    MapCamera camera = m_camera;
    hold(grab_position(camera, position));
    camera.moveTo(m_grabbed, *m_held);
    setCamera(camera);
}

void MapCameraController::transformAt(QPointF position, double zoom, double rotation) {
    if (rotation != 0) setFollowVehicle(false);
    leaveOverview();
    if (zoom != 0) pauseZoom();
    MapCamera camera = m_camera;
    position = camera.movablePosition(position);
    const std::optional<QPointF> fixed = camera.screenToGround(position);
    camera.zoom = std::clamp(camera.zoom + zoom, MapCamera::min_zoom, MapCamera::max_zoom);
    camera.yaw += rotation;
    if (fixed && !followVehicle()) {
        hold(position);
        camera.moveTo(*fixed, position);
    }
    setCamera(camera);
    m_target_zoom = m_camera.zoom;
    if (rotation != 0) setYaw(m_camera.yaw);
    if (isVehicleOffPlace()) setAnimating(true);
}

void MapCameraController::changePitch(double degrees) {
    /* a gesture that only rotates the map also calls this */
    if (degrees == 0) return;
    m_flight.reset();
    leaveOverview();
    MapCamera camera = m_camera;
    camera.pitch += degrees;
    setCamera(camera);
    m_pitch = m_target_pitch = m_camera.pitch;
    m_director.setAutoPitch(false);
    emit settingsChanged();
    /* a parked vehicle doesn't send its position, and would leave the view */
    if (isVehicleOffPlace()) setAnimating(true);
}

void MapCameraController::changeYaw(double degrees) {
    if (degrees == 0) return;
    setFollowVehicle(false);
    setYaw(m_camera.yaw + degrees);
}

void MapCameraController::setTargetZoom(double zoom) {
    m_target_zoom = std::clamp(zoom, MapCamera::min_zoom, MapCamera::max_zoom);
    m_zoom_at_position = false;
    if (m_target_zoom != m_camera.zoom) setAnimating(true);
}

/** The user looks at a part of the route, it isn't moved away by the next one */
void MapCameraController::leaveOverview() {
    if (mode() != CameraDirector::Mode::Overview) return;
    setMode(CameraDirector::Mode::Free);
    m_target_zoom = m_camera.zoom;
}

void MapCameraController::zoomByHand(double levels) {
    /* several steps can follow each other quickly, only what was left of the way to the route isn't used any more */
    leaveOverview();
    pauseZoom();
    setTargetZoom(m_target_zoom + levels);
}

/** The user zooms. This is only for as long as the map is used, see returnToVehicle(). */
void MapCameraController::pauseZoom() {
    m_flight.reset();
    if (!followVehicle() || !autoZoom() || m_director.zoomPaused()) return;
    m_director.pauseZoom();
    emit settingsChanged();
}

void MapCameraController::zoomIn(int factor) { zoomByHand(std::log2(std::max(factor, 1))); }

void MapCameraController::zoomOut(int factor) { zoomByHand(-std::log2(std::max(factor, 1))); }

void MapCameraController::zoomBy(double levels, QPointF position) {
    zoomByHand(levels);
    m_zoom_position = m_camera.movablePosition(position);
    m_zoom_at_position = !followVehicle();
    if (m_zoom_at_position) hold(m_zoom_position);
}

void MapCameraController::zoomToRoute() {
    if (mode() != CameraDirector::Mode::Overview) m_overview_begins = true;
    setMode(CameraDirector::Mode::Overview);
    m_director.setAutoPitch(false);
    m_pitch = m_target_pitch = 0;
    rotateTo(0);
    emit settingsChanged();
    setAnimating(true);
    emit routeAreaRequested();
}

void MapCameraController::zoomToArea(const QRectF &area) {
    const bool begins = std::exchange(m_overview_begins, false) || mode() != CameraDirector::Mode::Overview;
    setMode(CameraDirector::Mode::Overview);
    MapCamera camera = m_camera;
    const QRectF viewport = freeArea().isEmpty() ? QRectF(QPointF(), camera.viewport) : freeArea();
    camera.zoom =
        std::clamp(CameraDirector::zoomForArea(area.size(), viewport.size()), MapCamera::min_zoom, MapCamera::max_zoom);
    const QPointF offset = viewport.center() - QRectF(QPointF(), camera.viewport).center();
    const QPointF center = area.center() + QPointF(-offset.x(), offset.y()) * camera.resolution();
    setTargetZoom(camera.zoom);
    if (!begins) {
        m_target_center = {.coordinate = center, .with_zoom = std::abs(camera.zoom - m_camera.zoom) > 0.5};
        setAnimating(true);
        return;
    }
    m_target_center.reset();
    camera = m_camera;
    resetShift(camera);
    camera.center = center;
    setCamera(camera);
}

/** Go back to a pitch with the center in the middle of the view, there would be the sky at the place that is needed */
void MapCameraController::lowerView(MapCamera &camera) {
    if (camera.pitch <= MapCamera::max_orbit && m_target_pitch <= MapCamera::max_orbit) return;
    camera.pitch = std::min(camera.pitch, MapCamera::max_orbit);
    m_pitch = m_target_pitch = std::min(m_target_pitch, MapCamera::max_orbit);
    emit settingsChanged();
}

void MapCameraController::showAt(QPoint coordinate, QPointF position) {
    setFollowVehicle(false);
    MapCamera camera = m_camera;
    resetShift(camera);
    if (camera.movablePosition(position) != position) lowerView(camera);
    camera.moveTo(coordinate, camera.movablePosition(position));
    setCamera(camera);
}

QVariant MapCameraController::positionOf(QPoint coordinate) const {
    /* it would be at the horizon, where there is hardly anything left of the map */
    if (m_camera.depth(coordinate) > m_camera.distance() * 4) return {};
    const std::optional<QPointF> position = m_camera.groundToScreen(coordinate);
    return position ? *position : QVariant();
}

void MapCameraController::centerOnPosition() {
    if (!vehicleValid()) return;
    m_flight.reset();
    /* it has faded away while the vehicle wasn't followed */
    m_lead = targetLead();
    MapCamera camera = m_camera;
    resetShift(camera);
    followPosition(camera);
    setCamera(camera);
    if (autoZoom()) setAnimating(true);
}

/**
 * Get the time that the next frame is for
 *
 * Frames are shown at regular intervals, but it depends on the other work of the thread when each one is prepared. A
 * fast vehicle would jerk if it was moved by the time that has passed between that.
 */
VehicleMotion::Time MapCameraController::nextFrameTime() {
    constexpr double smoothing = 0.1, max_error = 0.1;
    const VehicleMotion::Time now = m_clock();
    if (now == m_tick_time) return m_frame_time;
    const std::chrono::duration<double> passed = now - m_tick_time, error = now - m_frame_time;
    m_tick_time = now;
    if (std::abs(error.count()) > max_error) {
        /* the first frame, or some were left out */
        m_frame_time = now;
        m_frame_interval = {};
        return now;
    }
    if (m_frame_interval.count() == 0) m_frame_interval = passed;
    m_frame_interval += (passed - m_frame_interval) * smoothing;
    const std::chrono::duration<double> late = error - m_frame_interval;
    m_frame_time += std::chrono::duration_cast<VehicleMotion::Time::duration>(m_frame_interval + late * smoothing);
    return m_frame_time;
}

void MapCameraController::showVehicle(const VehicleMotion::Sample &vehicle) {
    if (m_vehicle == vehicle) return;
    m_vehicle = vehicle;
    if (!m_ticking) tellMoved(false);
}

void MapCameraController::readManeuvers(const NavitVehicleState &state) {
    const std::optional<uint64_t> route = state.progress ? std::optional(state.progress->route) : std::nullopt;
    if (route == m_maneuver_route && state.maneuvers == m_maneuvers) return;
    m_maneuver_route = route;
    m_maneuvers = state.maneuvers;
    /* there may be another route while the vehicle stands */
    if (followVehicle() && autoZoom()) setAnimating(true);
}

void MapCameraController::updateVehicle(const NavitVehicleState &state) {
    readManeuvers(state);
    const bool jumps = m_motion.addFix(state);
    const double passed = std::chrono::duration<double>(state.time - m_fix_time).count();
    m_fix_time = state.time;
    if (m_estimated != state.estimated) {
        m_estimated = state.estimated;
        emit vehicleChanged();
    }
    if (jumps)
        m_director.resetSpeed(state.speed);
    else
        m_director.addSpeed(state.speed, passed);
    const VehicleMotion::Sample vehicle = m_motion.sample(state.time);
    /* the next tick() shows it where it is then, there would be another picture between two of them otherwise */
    const bool is_next = m_animating && m_watched && m_vehicle.moving && vehicle.moving;
    if (jumps || !is_next) showVehicle(vehicle);
    if (!m_watched) return settle();
    /* a parked vehicle also sends its position, the view would be drawn all the time */
    if (jumps || m_vehicle.moving || isVehicleOffPlace()) setAnimating(true);
}

void MapCameraController::updateVehicle(const GeoCoord &position, double heading, double speed) {
    updateVehicle(
        {.valid = true,
         .position = {.lng = position.lng, .lat = position.lat},
         .direction = heading,
         .speed = speed,
         .time = m_clock()});
}

void MapCameraController::readVehicle() {
    if (!m_navit) return;
    const NavitVehicleState state = m_navit->getNavit().getVehicleState();
    if (state.valid) updateVehicle(state);
}
