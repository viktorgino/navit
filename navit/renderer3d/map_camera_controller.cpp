#include "map_camera_controller.h"

#include <algorithm>
#include <cmath>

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

/** Part of the way that is covered in a frame, independent of the frame rate */
static double ease(double seconds, double duration) { return 1 - std::exp(-seconds * 4 / duration); }

MapCameraController::MapCameraController(QObject *parent) : QObject(parent) {
    m_center_timer.setSingleShot(true);
    m_center_timer.setInterval(center_delay);
    connect(&m_center_timer, &QTimer::timeout, this, &MapCameraController::sendCenter);
}

/** The core searches for places around the center, and the next start of Navit shows it again */
void MapCameraController::sendCenter() const {
    if (!m_navit) return;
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

    const QPointF offset = camera.center - m_origin;
    const double step = std::max(origin_step, std::exp2(std::ceil(std::log2(camera.distance()))));
    if (std::max(std::abs(offset.x()), std::abs(offset.y())) > 2 * step || (m_origin.isNull() && !offset.isNull())) {
        m_origin = {std::round(camera.center.x() / step) * step, std::round(camera.center.y() / step) * step};
        emit originChanged();
        emit vehicleChanged();
    }
    emit cameraChanged();
}

void MapCameraController::setViewport(QSizeF viewport) {
    if (viewport.isEmpty()) return;
    MapCamera camera = m_camera;
    camera.viewport = viewport;
    setCamera(camera);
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
    if (m_director.mode() == CameraDirector::Mode::Approach) setAnimating(true);
}

void MapCameraController::setCenter(const GeoCoord &center) {
    setFollowVehicle(false);
    MapCamera camera = m_camera;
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
    m_director.setAutoPitch(pitch > 0);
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
    if (followVehicle() == followed) return;
    updateScene();
    m_director.advance(0, m_scene);
    emit settingsChanged();
    if (followVehicle() && vehicleValid()) setAnimating(true);
}

void MapCameraController::setAutoZoom(bool auto_zoom) {
    if (autoZoom() == auto_zoom) return;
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

void MapCameraController::followPosition(MapCamera &camera) const {
    camera.moveTo(vehicleCoordinate(), CameraDirector::placeOfVehicle(camera.pitch, m_lead, camera.viewport));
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

void MapCameraController::tick(double seconds) {
    if (!m_animating) return;
    seconds = std::clamp(seconds, 0.0, 0.25);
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
    if (const double difference = m_target_zoom - camera.zoom; difference != 0) {
        const std::optional<QPointF> fixed = m_zoom_at_position ? camera.screenToGround(m_zoom_position) : std::nullopt;
        camera.zoom = std::abs(difference) < 0.002 ? m_target_zoom : camera.zoom + difference * ease(seconds, 0.5);
        if (fixed) camera.moveTo(*fixed, m_zoom_position);
        active = true;
    }
    if (vehicleValid() && followVehicle()) {
        const QPointF before = camera.center;
        followPosition(camera);
        /* get there quickly if the vehicle isn't in view yet, and stay on it afterwards */
        const QPointF step = camera.center - before;
        const double pixels = std::hypot(step.x(), step.y()) / camera.resolution();
        if (pixels > 40 && pixels < 5000) {
            camera.center = before + step * ease(seconds, 0.5);
            active = true;
        }
    }
    setCamera(camera);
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
    camera.moveTo(m_grabbed, grab_position(camera, position));
    setCamera(camera);
}

void MapCameraController::transformAt(QPointF position, double zoom, double rotation) {
    setAutoZoom(false);
    MapCamera camera = m_camera;
    position = camera.movablePosition(position);
    const std::optional<QPointF> fixed = camera.screenToGround(position);
    camera.zoom = std::clamp(camera.zoom + zoom, MapCamera::min_zoom, MapCamera::max_zoom);
    camera.yaw += rotation;
    if (fixed && !followVehicle()) camera.moveTo(*fixed, position);
    setCamera(camera);
    m_target_zoom = m_camera.zoom;
    if (rotation != 0) setYaw(m_camera.yaw);
    if (isVehicleOffPlace()) setAnimating(true);
}

void MapCameraController::changePitch(double degrees) {
    /* a gesture that only rotates the map also calls this */
    if (degrees == 0) return;
    MapCamera camera = m_camera;
    camera.pitch += degrees;
    setCamera(camera);
    m_pitch = m_target_pitch = m_camera.pitch;
    m_director.setAutoPitch(false);
    emit settingsChanged();
    /* a parked vehicle doesn't send its position, and would leave the view */
    if (isVehicleOffPlace()) setAnimating(true);
}

void MapCameraController::changeYaw(double degrees) { setYaw(m_camera.yaw + degrees); }

void MapCameraController::setTargetZoom(double zoom) {
    m_target_zoom = std::clamp(zoom, MapCamera::min_zoom, MapCamera::max_zoom);
    m_zoom_at_position = false;
    if (m_target_zoom != m_camera.zoom) setAnimating(true);
}

void MapCameraController::zoomByHand(double levels) {
    if (followVehicle()) setAutoZoom(false);
    setTargetZoom(m_target_zoom + levels);
}

void MapCameraController::zoomIn(int factor) { zoomByHand(std::log2(std::max(factor, 1))); }

void MapCameraController::zoomOut(int factor) { zoomByHand(-std::log2(std::max(factor, 1))); }

void MapCameraController::zoomBy(double levels, QPointF position) {
    setAutoZoom(false);
    setTargetZoom(m_target_zoom + levels);
    m_zoom_position = m_camera.movablePosition(position);
    m_zoom_at_position = !followVehicle();
}

void MapCameraController::zoomToRoute() { emit routeAreaRequested(); }

void MapCameraController::zoomToArea(const QRectF &area) {
    setMode(CameraDirector::Mode::Overview);
    MapCamera camera = m_camera;
    camera.center = area.center();
    setCamera(camera);
    setTargetZoom(CameraDirector::zoomForArea(area.size(), camera.viewport));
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
    /* it has faded away while the vehicle wasn't followed */
    m_lead = targetLead();
    MapCamera camera = m_camera;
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
    emit vehicleChanged();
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
    if (jumps)
        m_director.resetSpeed(state.speed);
    else
        m_director.addSpeed(state.speed, passed);
    showVehicle(m_motion.sample(state.time));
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
