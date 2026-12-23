#include "camera_director.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

#include "map_camera.h"

/** In km/h, a vehicle that is slower stands. The speed of a receiver isn't exactly 0 then. */
static constexpr double standing_speed = 3;
/** Time in seconds in which the speed follows the one of the positions. That one isn't exact, the one of the demo
 * vehicle changes by up to 10 km/h from one position to the next. */
static constexpr double speed_time = 2;
/** In km/h. The view stays as it is if the vehicle is only this much slower. */
static constexpr double tolerance = 5;
/** In seconds, how long the vehicle has to be slower until the view comes closer. Only the time at a steady speed
 * counts, nobody knows how fast the vehicle will be after braking or accelerating. */
static constexpr double slower_time = 12;
/** In km/h. The vehicle is much slower than what is shown, like on the way out of a motorway. */
static constexpr double much_slower = 50;
/** The same as #slower_time for that. The time while braking counts as well, so that the junction at the end of the
 * exit is shown from close. Braking for a red light on other streets takes less. */
static constexpr double much_slower_time = 5;
/** The same two if the vehicle was that slow shortly before without staying so, like in stop-and-go traffic */
static constexpr double slower_time_in_wave = 30;
static constexpr double much_slower_time_in_wave = 15;
/** In seconds of driving, how long it takes to forget that */
static constexpr double calm_time = 120;
/** In km/h. A wave that began at another speed than now by more than this was on another road, or before the exit. */
static constexpr double wave_tolerance = 40;
/** In seconds. Nothing is known about the time without positions if they are further apart than this. */
static constexpr double max_interval = 5;
/** Time in seconds in which the view comes closer. It is slower than what can happen while accelerating. */
static constexpr double closer_time = 6;
/** Per second, how fast the shown speed follows. There is a new speed only once per second, that can't be seen. */
static constexpr double stiffness = 1.5;

/** In km/h, the ones with the closest view and the one that is furthest away */
static constexpr double slowest = 30, fastest = 120;

/** In meters. A maneuver is shown until the vehicle is this far behind it. */
static constexpr double after_junction = 30;
/** In meters, two maneuvers that are this close are shown together */
static constexpr double pair_distance = 150;
/** In meters, how much of the street behind a maneuver is shown. The shape of the junction can't be seen otherwise. */
static constexpr double behind_junction = 25;
/** In meters and in seconds. The view doesn't come closer if the way ahead would be shorter than one of them. A turn is
 * seen too late otherwise, and a fast vehicle would leave the view too soon. */
static constexpr double min_way = 60, min_way_time = 4;
/** In meters and in seconds. The next maneuver belongs to the same approach if it is closer than one of them. */
static constexpr double next_distance = 300, next_time = 20;
/** In km/h, this is two thirds of a level of the zoom. The view moves out for the next maneuver by this much less than
 * what would be needed, and waits until the vehicle is closer to it. In a city, it doesn't move out at all then. */
static constexpr double hold_tolerance = 20;
/** In seconds. A vehicle that has missed a turn gets another route by then, which may begin with a maneuver. */
static constexpr double lost_time = 5;
/** In km/h per second. This is a level of the zoom in about 3 s. */
static constexpr double limit_change = 9;
/** Parts of the viewport at its edges, a maneuver isn't shown there */
static constexpr double side_margin = 0.08, upper_margin = 0.06, lower_margin = 0.15;

/** Part of the way that is covered in some seconds */
static double ease(double seconds, double duration) { return 1 - std::exp(-seconds / duration); }

CameraDirector::View CameraDirector::viewForSpeed(double speed) {
    /* a street with houses up to 30 km/h, the next kilometers on a motorway from 120 km/h */
    const double part = std::clamp((speed - slowest) / (fastest - slowest), 0.0, 1.0);
    return {
        .zoom = std::lerp(17., 14., part),
        /* the fog begins at the upper edge of the view if the pitch is higher than that */
        .pitch = std::lerp(45., 65., part),
        .lead = std::lerp(0., 0.2, part)};
}

double CameraDirector::zoomForArea(QSizeF area, QSizeF viewport) {
    const double units =
        std::max({area.width() / viewport.width(), area.height() / viewport.height(), std::exp2(14 - 17.0)});
    return 14 - std::log2(units * 1.2);
}

QPointF CameraDirector::placeOfVehicle(double pitch, double lead, QSizeF viewport) {
    const double t = std::min(1.0, pitch / 60);
    /* it would be small and far away if it stayed there while the view is raised to the horizon */
    const double raised = std::clamp((pitch - 60) / 30, 0.0, 1.0);
    return {viewport.width() / 2, viewport.height() * (0.5 + std::max(0.25 * t + 0.1 * raised, lead))};
}

/** The camera has another way to go from what was shown until now, it doesn't have to be a slow one */
void CameraDirector::showAtOnce() {
    m_shown_speed = m_view_speed;
    m_shown_change = 0;
    m_limit = no_limit;
    m_at_once = true;
}

void CameraDirector::setMode(Mode mode) {
    if (mode == Mode::Cruise) {
        if (followsVehicle()) return;
        showAtOnce();
    }
    m_mode = mode;
}

void CameraDirector::setAutoZoom(bool auto_zoom) {
    if (auto_zoom && !m_auto_zoom) showAtOnce();
    m_auto_zoom = auto_zoom;
    if (!auto_zoom && m_mode == Mode::Approach) m_mode = Mode::Cruise;
}

void CameraDirector::resetSpeed(double speed) {
    m_speed = m_view_speed = m_lowest = m_highest = speed;
    m_slower = m_much_slower = 0;
    m_closer = false;
    if (m_mode == Mode::Approach) m_mode = Mode::Cruise;
    showAtOnce();
}

void CameraDirector::addSpeed(double speed, double seconds) {
    seconds = std::clamp(seconds, 0.0, max_interval);
    m_at_once = false;
    m_speed += (speed - m_speed) * ease(seconds, speed_time);
    /* this goes on while the vehicle stands, it would stop half way at a red light otherwise */
    const bool accelerating = speed > m_speed + tolerance;
    if (m_closer && !accelerating && m_speed < m_view_speed - tolerance)
        m_view_speed += (m_speed + tolerance - m_view_speed) * ease(seconds, closer_time);
    /* it will most likely be as fast as before when it goes on */
    if (speed < standing_speed) return;

    const bool knows_wave = m_since_wave < calm_time && std::abs(m_highest - m_wave_start) < wave_tolerance;
    m_since_wave = knows_wave && m_speed <= m_wave_speed + tolerance ? 0 : m_since_wave + seconds;
    m_lowest = std::min(m_lowest, m_speed);
    /* the view only gets closer and closer to the speed, it doesn't have to get there exactly */
    if (m_speed >= m_view_speed - tolerance - (m_closer ? 1 : 0)) {
        /* it has been slower for a while, it may be the first of several times */
        if (m_closer || m_slower > slower_time / 2) {
            m_wave_speed = knows_wave ? std::min(m_wave_speed, m_lowest) : m_lowest;
            m_wave_start = knows_wave ? std::max(m_wave_start, m_highest) : m_highest;
            m_since_wave = 0;
        }
        m_view_speed = std::max(m_view_speed, m_speed);
        m_lowest = m_speed;
        m_highest = m_view_speed;
        m_slower = m_much_slower = 0;
        m_closer = false;
        return;
    }
    const bool braking = speed < m_speed - tolerance;
    if (!accelerating && !braking) m_slower += seconds;
    if (m_speed > m_view_speed - much_slower)
        m_much_slower = 0;
    else if (!accelerating)
        m_much_slower += seconds;
    /* a speed that is even lower than the one of the wave is something else */
    const bool in_wave = knows_wave && m_speed > m_wave_speed - tolerance;
    if (m_slower > (in_wave ? slower_time_in_wave : slower_time) ||
        m_much_slower > (in_wave ? much_slower_time_in_wave : much_slower_time))
        m_closer = true;
}

/** Get the maneuver that has to be shown now, and the one after it if they belong together */
std::span<const CameraDirector::Junction> CameraDirector::findJunctions(const Scene &scene) const {
    const auto first =
        std::ranges::find_if(scene.junctions, [](const Junction &j) { return j.distance > -after_junction; });
    if (first == scene.junctions.end()) return {};
    auto end = first + 1;
    if (end != scene.junctions.end() && end->distance - first->distance <= pair_distance) ++end;
    const std::span<const Junction> ret(first, end);
    if (std::ranges::any_of(ret, [](const Junction &j) { return j.distance <= j.begin; })) return ret;
    if (m_mode == Mode::Approach && first->distance <= std::max(next_distance, next_time * m_speed / 3.6)) return ret;
    return {};
}

/** Whether some places can be seen in the view for a speed. They are relative to the vehicle, in Mercator units. */
bool CameraDirector::shows(double speed, const Scene &scene, std::span<const QPointF> places) const {
    const View view = viewForSpeed(speed);
    MapCamera camera{
        .zoom = view.zoom,
        .yaw = scene.yaw,
        .pitch = m_auto_pitch ? view.pitch : scene.pitch,
        .viewport = scene.viewport};
    camera.moveTo({0, 0}, placeOfVehicle(camera.pitch, scene.heading_up ? view.lead : 0, scene.viewport));
    const double width = scene.viewport.width(), height = scene.viewport.height();
    /* what is above that is in the fog */
    const double top = camera.movablePosition({0, scene.covered + upper_margin * height}).y();
    return std::ranges::all_of(places, [&](QPointF place) {
        const std::optional<QPointF> p = camera.groundToScreen(place);
        return p && p->x() >= side_margin * width && p->x() <= (1 - side_margin) * width && p->y() >= top &&
               p->y() <= (1 - lower_margin) * height;
    });
}

/**
 * @brief Get the lowest speed whose view still shows the way ahead
 *
 * @param way In meters. This much has to be visible as if it went straight on.
 * @param junctions These also have to be visible
 * @param highest It isn't more than this, also if the view is too close then
 */
double CameraDirector::speedFor(
    const Scene &scene, double way, std::span<const Junction> junctions, double highest) const {
    const double angle = scene.heading * std::numbers::pi / 180;
    const QPointF ahead(std::sin(angle), std::cos(angle));
    std::array<QPointF, 3> places{ahead * (way * scene.meter)};
    std::size_t count = 1;
    for (const Junction &junction : junctions) {
        if (junction.distance <= 0) continue;
        /* a place that is behind the vehicle now will be ahead later, it is only shown if it is beside it */
        const double behind = std::min(0.0, QPointF::dotProduct(junction.position, ahead));
        places[count++] = junction.position - ahead * behind;
    }
    double low = slowest, high = std::clamp(highest, slowest, fastest);
    const std::span<const QPointF> shown(places.data(), count);
    if (low == high || shows(low, scene, shown)) return low;
    if (!shows(high, scene, shown)) return high;
    /* this is more exact than what can be seen */
    while (high - low > 0.05) {
        const double middle = (low + high) / 2;
        (shows(middle, scene, shown) ? high : low) = middle;
    }
    return high;
}

/** A vehicle that has only just left the route comes back, or gets another one */
bool CameraDirector::isLost() const { return m_lost >= lost_time; }

/** Go to another value at the speed that is used for the maneuvers */
static double move(double value, double target, double seconds) {
    return value + std::clamp(target - value, -limit_change * seconds, limit_change * seconds);
}

/** Find out how close the view may be, so that there is enough time to see a turn */
void CameraDirector::findClosest(double seconds, const Scene &scene) {
    if (!scene.on_route && !isLost()) return;
    const double speed = scene.on_route ? speedFor(scene, min_way, {}, fastest) : slowest;
    m_closest = m_at_once ? speed : move(std::max(m_closest, slowest), speed, seconds);
    if (m_closest <= slowest) m_closest = 0;
}

/** The view goes on from what is shown. It moves out when the vehicle gets faster, and not back to a speed from before
 * the maneuver: that may have been the one of the motorway. */
void CameraDirector::endApproach() {
    m_mode = Mode::Cruise;
    m_holds = false;
    const double speed = std::max(m_speed, m_limit);
    if (speed >= m_view_speed) return;
    m_view_speed = m_highest = speed;
    m_lowest = m_speed;
    m_slower = m_much_slower = 0;
    m_closer = false;
}

/** Find out how close the view has to be for the next maneuver */
void CameraDirector::approach(double seconds, const Scene &scene) {
    const std::span<const Junction> junctions = findJunctions(scene);
    const double cruise = std::max(m_view_speed, m_closest);
    if (junctions.empty()) {
        if (m_mode == Mode::Approach) {
            if (!scene.on_route && !isLost()) return;
            endApproach();
        }
        m_limit += limit_change * seconds;
        if (m_limit >= cruise) m_limit = no_limit;
        return;
    }
    /* In a bend, this is more than the distance to the maneuver. But the vehicle also has to be seen on the way there,
     * and the view would go back and forth. */
    const double way = std::max({min_way, min_way_time * m_speed / 3.6, junctions.back().distance + behind_junction});
    double speed = speedFor(scene, way, junctions, cruise);
    if (m_at_once) m_limit = speed;
    if (m_mode != Mode::Approach) {
        m_mode = Mode::Approach;
        m_holds = false;
        /* there is no difference between higher speeds */
        if (m_shown_speed > fastest) {
            m_shown_speed = fastest;
            m_shown_change = 0;
        }
        if (m_limit == no_limit) m_limit = std::min(std::max(m_shown_speed, speed), cruise);
    }
    if (junctions.front().distance <= 0)
        m_holds = true;
    else if (speed <= m_limit)
        m_holds = false;
    if (m_holds) speed = std::clamp(m_limit, speed - hold_tolerance, speed);
    m_limit = move(m_limit, speed, seconds);
}

bool CameraDirector::advance(double seconds, const Scene &scene) {
    if (!followsSpeed()) return false;
    /* nobody knows how long that was if nothing was shown before */
    m_lost = scene.on_route ? 0 : m_at_once ? lost_time : m_lost + seconds;
    const double limit = m_limit, closest = m_closest;
    findClosest(seconds, scene);
    approach(seconds, scene);
    const double speed = std::max(std::min(m_view_speed, m_limit), m_closest);
    if (std::exchange(m_at_once, false)) {
        m_shown_speed = speed;
        m_shown_change = 0;
    }
    const double missing = speed - m_shown_speed;
    if (std::abs(missing) < 0.01 && std::abs(m_shown_change) < 0.01) {
        m_shown_speed = speed;
        m_shown_change = 0;
        return m_limit != limit || m_closest != closest || (!scene.on_route && !isLost());
    }
    /* a spring that doesn't swing: the view starts and stops smoothly. This is exact for any time between frames. */
    const double fading = std::exp(-stiffness * seconds);
    const double rate = m_shown_change - stiffness * missing;
    m_shown_speed = speed + (-missing + rate * seconds) * fading;
    m_shown_change = (m_shown_change - stiffness * rate * seconds) * fading;
    return true;
}

std::optional<double> CameraDirector::zoom() const {
    return followsSpeed() ? std::optional(viewForSpeed(m_shown_speed).zoom) : std::nullopt;
}

std::optional<double> CameraDirector::pitch() const {
    return followsSpeed() && m_auto_pitch ? std::optional(viewForSpeed(m_shown_speed).pitch) : std::nullopt;
}

double CameraDirector::lead() const { return followsSpeed() ? viewForSpeed(m_shown_speed).lead : 0; }
