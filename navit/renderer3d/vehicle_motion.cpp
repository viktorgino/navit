#include "vehicle_motion.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "core/coordinates.h"

/** Time in seconds in which most of an error of the position is corrected. If it was shorter, the noise of the
 * positions could be seen. If it was longer, the vehicle would be too far behind when it gets faster. */
static constexpr double position_time = 1.5;
/** The same for the distance from the way */
static constexpr double offset_time = 0.6;
/** The same for the heading */
static constexpr double turn_time = 0.25;
/** The end of a correction can't be seen, it isn't slower than this in meters or degrees per second */
static constexpr double min_correction = 0.5;
/** In meters or degrees, less can't be seen */
static constexpr double precision = 0.01;

/** In meters. A position this close to the way that was expected is on it, the coordinates are rounded. */
static constexpr double way_width = 3;
/** A vehicle doesn't drive further along the way than this many meters more than what is expected from its speed. The
 * way passes the same place again later if it turns around. */
static constexpr double max_detour = 20;
/** In meters. A point this close to a position can also be the same place, there would be a kink. */
static constexpr double rounding = 0.3;
/** In meters, how much of the way is kept behind the vehicle */
static constexpr double way_behind = 10;
/** In meters, the heading is the one of the way this far before and after the vehicle */
static constexpr double heading_length = 4;

/** In meters. The positions of a parked vehicle are this far away from each other. */
static constexpr double parked_distance = 5;
/** A vehicle that is this many meters and seconds too far ahead is moved back, it would have to wait too long */
static constexpr double max_ahead = 10, max_wait = 3;
/** The same if it was only estimated where it is, that is often wrong by more. A way back would look like a mistake of
 * the driver. */
static constexpr double max_wait_after_estimate = 15;
/** In meters per second, more is an error of the receiver */
static constexpr double max_speed = 100;
/** In meters per square second, a car can't brake harder */
static constexpr double max_acceleration = 8;
/** How long the speed goes on to change, in seconds. This is until the next position in most cases. */
static constexpr double acceleration_time = 1;
/** In seconds. The speed from one position to the next is unknown if there is more time between them. */
static constexpr double max_interval = 5;
/** In seconds. If there is less time between two positions, the noise is too big to calculate a speed from them. */
static constexpr double min_interval = 0.8;
/** In meters per second. The positions of a parked vehicle can also move slowly into one direction. */
static constexpr double min_unreported_speed = 5;
/** In meters, more than a vehicle can be moved without another position */
static constexpr double longest_prediction =
    (max_speed + max_acceleration) * (VehicleMotion::prediction_time + VehicleMotion::stopping_time);

static double length(QPointF p) { return std::hypot(p.x(), p.y()); }

static double angle_difference(double from, double to) { return std::remainder(to - from, 360.0); }

static double normalize_angle(double angle) {
    const double ret = std::fmod(angle, 360.0);
    return ret < 0 ? ret + 360 : ret;
}

static double direction_of(QPointF line) { return std::atan2(line.x(), line.y()) * 180 / std::numbers::pi; }

static QPointF unit_vector(double direction) {
    const double angle = direction * std::numbers::pi / 180;
    return {std::sin(angle), std::cos(angle)};
}

static double to_seconds(VehicleMotion::Time time) {
    return std::chrono::duration<double>(time.time_since_epoch()).count();
}

/** What is left of an error after some seconds, it gets to 0 */
static double fade(double error, double seconds, double duration, double scale = 1) {
    const double size = std::abs(error);
    const double left = std::min(size * std::exp(-seconds / duration), size - min_correction * scale * seconds);
    return left < precision * scale ? 0 : std::copysign(left, error);
}

/** Find the place on the way that is closest to a position. The way can pass it several times, for example if it turns
 * around. The place where the vehicle is expected is used then.
 *
 * @param reach How far the place can be away from the last position, its offset is infinite if there is none */
VehicleMotion::Place VehicleMotion::closest(QPointF position, double expected, double reach) const {
    constexpr double infinity = std::numeric_limits<double>::infinity();
    Place ret{0, m_way.size() == 1 ? length(position - m_way.front()) : infinity};
    double lowest = infinity;
    for (std::size_t i = 0; i + 1 < m_way.size(); i++) {
        const QPointF line = m_way[i + 1] - m_way[i];
        const double line_length = m_lengths[i + 1] - m_lengths[i];
        const double part =
            std::clamp(QPointF::dotProduct(position - m_way[i], line) / (line_length * line_length), 0.0, 1.0);
        const Place place{m_lengths[i] + line_length * part, length(position - m_way[i] - line * part)};
        if (std::abs(place.distance - m_fix_distance) > reach) continue;
        const double cost = place.offset + 0.1 * std::abs(place.distance - expected);
        if (cost >= lowest) continue;
        lowest = cost;
        ret = place;
    }
    return ret;
}

QPointF VehicleMotion::pointAt(double distance) const {
    const auto next = std::ranges::upper_bound(m_lengths, distance);
    if (next == m_lengths.begin()) return m_way.front();
    if (next == m_lengths.end()) return m_way.back();
    const auto i = static_cast<std::size_t>(next - m_lengths.begin());
    const double part = (distance - m_lengths[i - 1]) / (m_lengths[i] - m_lengths[i - 1]);
    return m_way[i - 1] + (m_way[i] - m_way[i - 1]) * part;
}

double VehicleMotion::headingAt(double distance) const {
    if (!m_has_line) return m_fix.direction;
    const QPointF line =
        pointAt(distance + heading_length * m_scale) - pointAt(std::max(0.0, distance - heading_length * m_scale));
    return length(line) < m_scale ? m_fix.direction : direction_of(line);
}

/** Where the vehicle is at a time, if it goes on like at the last position */
double VehicleMotion::predict(double time) const {
    const double passed = std::max(0.0, time - m_fix_time);
    double changing = std::min(passed, acceleration_time);
    if (m_fix.acceleration < 0) changing = std::min(changing, -m_fix.speed / m_fix.acceleration);
    const double speed = m_fix.speed + m_fix.acceleration * changing;
    const double steady = std::min(passed, prediction_time) - changing;
    const double stopping = std::clamp(passed - prediction_time, 0.0, stopping_time);
    const double driven = (m_fix.speed + speed) / 2 * changing + speed * steady +
                          speed * (stopping - stopping * stopping / (2 * stopping_time));
    return std::min(m_fix_distance + driven * m_scale, m_lengths.back());
}

/**
 * Whether a position doesn't tell anything about how the vehicle moves
 *
 * That is only possible with a speed of 0. The vehicle is parked then and this is noise, or its receiver doesn't know
 * the speed and the last position was so close that it can't be calculated.
 *
 * @param seconds Since the last position that was used
 */
bool VehicleMotion::isTooClose(const Fix &fix, double seconds) const {
    if (fix.speed != 0 || m_reported_speed != 0) return false;
    if (seconds < min_interval) return true;
    if (length(fix.position - m_fix.position) >= parked_distance * m_scale) return false;
    /* it has stopped if it should have got further than that */
    return seconds * m_fix.speed < 1.5 * parked_distance;
}

/** A receiver that doesn't know the speed doesn't know the direction, either, so it can be the wrong one of the street
 */
static void check_ahead(
    std::vector<QPointF> &ahead, std::optional<RouteProgress> &progress, QPointF position, QPointF moved) {
    if (ahead.empty() || QPointF::dotProduct(ahead.front() - position, moved) >= 0) return;
    ahead.clear();
    progress.reset();
}

/**
 * Find out how fast the vehicle drives, and where to
 *
 * A receiver that never reports a speed is only helped if its positions get here. The Tracking doesn't pass on those
 * that are closer than VehicleProfile::static_distance to the last one if the speed is 0. In a city there are some
 * seconds between two of them then, and the vehicle is shown less exactly.
 *
 * @param fix With what the vehicle has reported, it is changed if that can't be right
 * @param moved From the last position to this one
 * @param passed Seconds since the last position
 * @param backwards Whether the position is behind the last one on the way
 */
void VehicleMotion::checkSpeed(Fix &fix, QPointF moved, double passed, bool backwards) {
    const bool is_recent = passed > 0 && passed <= max_interval;
    /* the speed isn't exact, it is only getting higher or lower if two positions in a row agree about that */
    const double change = is_recent ? (fix.speed - m_reported_speed) / passed : 0;
    if (change * m_change > 0)
        fix.acceleration = std::copysign(std::min({std::abs(change), std::abs(m_change), max_acceleration}), change);

    /* There are receivers that don't know the speed. One position can also be wrong, but not two in one direction. */
    const bool unreported = fix.speed == 0 && m_reported_speed == 0 && length(moved) >= parked_distance * m_scale;
    m_change = change;
    m_reported_speed = fix.speed;
    const double unreported_speed = is_recent ? length(moved) / m_scale / passed : 0;
    if (unreported && unreported_speed >= min_unreported_speed && QPointF::dotProduct(moved, m_unreported) > 0) {
        fix.speed = std::min(unreported_speed, max_speed);
        fix.direction = normalize_angle(direction_of(moved));
        check_ahead(fix.ahead, fix.progress, fix.position, moved);
    }
    m_unreported = unreported ? moved : QPointF();

    m_backwards = backwards ? m_backwards + 1 : 0;
    /* it isn't known where it goes then */
    if (backwards) fix.speed = fix.acceleration = 0;
}

/** Make the way from what is behind the vehicle, and what is ahead of the position */
void VehicleMotion::setWay(const Fix &fix, std::vector<QPointF> behind) {
    m_way = std::move(behind);
    m_has_line = !fix.ahead.empty() || (fix.progress && !m_way.empty());
    if (m_way.empty() || m_way.back() != fix.position) m_way.push_back(fix.position);
    const std::size_t index = m_way.size() - 1;
    for (const QPointF &p : fix.ahead) {
        if (p != m_way.back()) m_way.push_back(p);
    }
    if (!fix.progress) {
        /* it isn't known where the vehicle goes at the end of the street, straight on is the best guess */
        const QPointF line =
            m_way.size() > index + 1 ? m_way.back() - m_way[m_way.size() - 2] : unit_vector(fix.direction);
        m_way.push_back(m_way.back() + line * (longest_prediction * m_scale / length(line)));
    }
    m_lengths.assign(1, 0);
    for (std::size_t i = 1; i < m_way.size(); i++)
        m_lengths.push_back(m_lengths.back() + length(m_way[i] - m_way[i - 1]));
    m_fix_distance = m_lengths[index];
}

bool VehicleMotion::addFix(const NavitVehicleState &state) {
    const double time = to_seconds(state.time);
    Fix fix{
        .position = mercator_from_geo({.lat = state.position.lat, .lng = state.position.lng}),
        .direction = std::isfinite(state.direction) ? normalize_angle(state.direction) : m_fix.direction,
        .speed = std::isfinite(state.speed) ? std::clamp(state.speed / 3.6, 0.0, max_speed) : 0,
        .progress = state.progress};
    for (const Point2i &p : state.ahead) fix.ahead.emplace_back(p.x, p.y);
    m_scale = mercator_scale(fix.position.y());
    if (fix.progress) fix.lead = state.lead * m_scale;

    /* the vehicle that is shown has got there when the position is received */
    const Sample shown = m_valid ? sample(state.time) : Sample();
    if (!m_valid || length(fix.position - shown.position) > jump_distance * m_scale) {
        m_valid = true;
        m_reported_speed = fix.speed;
        m_change = 0;
        m_unreported = {};
        m_backwards = 0;
        setWay(fix, {});
        m_fix = std::move(fix);
        m_time = m_fix_time = time;
        m_distance = m_fix_distance;
        m_offset = {};
        m_turn = 0;
        m_returning = false;
        m_estimated = state.estimated;
        m_wait_long = false;
        return true;
    }

    const bool was_estimated = m_estimated && !state.estimated;
    m_estimated = state.estimated;
    m_wait_long = was_estimated || (m_wait_long && m_distance > m_fix_distance);
    const bool is_close = isTooClose(fix, time - m_fix_time);
    const bool is_other_route = fix.progress && (!m_fix.progress || fix.progress->route != m_fix.progress->route);
    if (is_close) {
        m_change = 0;
        m_backwards = 0;
        /* It goes on like before. All of the last position is kept, its place on the route belongs to it. */
        if (!is_other_route) return false;
    }
    if (fix.speed == 0 && m_reported_speed == 0 && length(fix.position - m_fix.position) < parked_distance * m_scale) {
        /* it hasn't turned around on the spot */
        fix.direction = m_fix.direction;
        if (m_fix.speed > 0) check_ahead(fix.ahead, fix.progress, fix.position, unit_vector(fix.direction));
    }
    const double driven = std::max(length(fix.position - m_fix.position), fix.speed * m_scale * (time - m_fix_time));
    const Place place = closest(fix.position, predict(m_time), 1.5 * driven + max_detour * m_scale);
    const bool on_way = place.offset <= way_width * m_scale;
    if (is_close || time == m_fix_time) {
        fix.speed = m_fix.speed;
        fix.acceleration = m_fix.acceleration;
    }
    else {
        const QPointF moved = fix.position - m_fix.position;
        const double noise = way_width * m_scale;
        const bool backwards = was_estimated ? false
                               : on_way
                                   ? place.distance < m_fix_distance - noise
                                   : length(moved) > noise &&
                                         QPointF::dotProduct(moved, unit_vector(fix.direction)) < -0.7 * length(moved);
        checkSpeed(fix, moved, time - m_fix_time, backwards);
    }
    m_fix_time = time;

    std::vector<QPointF> behind;
    double after_fix = 0;
    if (on_way) {
        /* keep the way up to there, the vehicle that is shown may still be on it */
        const double start = std::min(m_distance, place.distance) - way_behind * m_scale;
        for (std::size_t i = 0; i < m_way.size() && m_lengths[i] < place.distance - rounding * m_scale; i++) {
            if (i + 1 == m_way.size() || m_lengths[i + 1] >= start) behind.push_back(m_way[i]);
        }
        after_fix = m_distance - place.distance;
    }
    const QPointF line = fix.ahead.empty() ? unit_vector(fix.direction) : fix.ahead.front() - fix.position;
    if (behind.empty() && !line.isNull()) {
        /* it isn't known how it has got there, but it came from behind */
        const double distance = length(fix.position - shown.position) + way_behind * m_scale;
        behind.push_back(fix.position - line * (distance / length(line)));
    }
    setWay(fix, std::move(behind));
    m_fix = std::move(fix);

    /* go on from the place that is shown */
    m_distance = closest(shown.position, m_fix_distance + after_fix, std::numeric_limits<double>::infinity()).distance;
    m_offset = shown.position - pointAt(m_distance);
    m_turn = angle_difference(headingAt(m_distance), shown.heading);
    const double too_far = m_distance - predict(m_time);
    const double wait = m_wait_long ? max_wait_after_estimate : max_wait;
    m_returning = m_backwards >= 2 || too_far > max_ahead * m_scale + wait * m_fix.speed * m_scale ||
                  (m_returning && m_fix.speed == 0 && too_far > 0);
    return false;
}

VehicleMotion::Sample VehicleMotion::sample(Time time) {
    const double next_time = std::max(m_time, to_seconds(time)), passed = next_time - m_time;
    const double before = predict(m_time), after = predict(next_time);
    const bool stopped = after == predict(m_fix_time + prediction_time + stopping_time);
    m_time = next_time;

    double error = m_distance - before;
    if (stopped)
        error = fade(error, passed, position_time, m_scale);
    else
        error *= std::exp(-passed / position_time);
    /* it isn't moved backwards, but waits until its position gets there */
    if (after + error >= m_distance || m_returning)
        m_distance = after + error;
    else
        error = m_distance - after;
    if (error <= 0) m_returning = false;

    if (const double offset = length(m_offset); offset > 0)
        m_offset *= fade(offset, passed, offset_time, m_scale) / offset;
    m_turn = fade(m_turn, passed, turn_time);

    Sample ret{
        .position = pointAt(m_distance) + m_offset,
        .heading = normalize_angle(headingAt(m_distance) + m_turn),
        .progress = m_fix.progress,
        .moving = !stopped || error < 0 || m_returning || !m_offset.isNull() || m_turn != 0};
    if (ret.progress) ret.ahead = m_distance - m_fix_distance - m_fix.lead;
    return ret;
}
