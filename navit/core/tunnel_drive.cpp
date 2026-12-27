#include "core/tunnel_drive.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

#include "core/coordinates.h"
#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

using Seconds = std::chrono::duration<double>;

/** In m/s², how the vehicle gets slower at the end of the tunnel. Like before a red light that can be seen. */
constexpr double kBraking = 2;
/** In m/s², nobody brakes harder without a danger */
constexpr double kHardBraking = 5;
/** In meters, it waits so far before the end */
constexpr double kBeforeExit = 5;
/** In meters, how wrong a good position can be */
constexpr double kNoise = 10;
/** In meters. A position that is so far beside the way isn't on it. The other half of a motorway is closer. */
constexpr double kBeside = 40;
/** In meters, the line on the map may already be in the tunnel when the sky can still be seen */
constexpr double kAtPortal = 30;
/** In meters and m/s, how much further and faster than expected a vehicle can be when it leaves the tunnel */
constexpr double kFurther = 100, kFaster = 30 / 3.6;
/** So many positions in a row have to fit together if nothing else tells that they are right */
constexpr int kEnough = 3;
/** The same for a vehicle that stands somewhere */
constexpr std::chrono::milliseconds kStandingTime{10000};

double distance(const GeoCoord &a, const GeoCoord &b) {
    const std::optional<Point2i> from = from_geo(projection_mg, a), to = from_geo(projection_mg, b);
    return from && to ? map_distance(projection_mg, *from, *to) : std::numeric_limits<double>::infinity();
}

/**
 * The seconds between two positions
 *
 * The clock of the receiver is right for a recorded track that is played faster, but it may only have whole seconds.
 */
double seconds_between(const VehicleFix &from, const VehicleFix &to, TunnelDrive::Time passed) {
    const double ours = std::max(Seconds(passed).count(), 0.0);
    if (from.timestampSecs <= 0 || to.timestampSecs <= from.timestampSecs) return ours;
    const auto reported = static_cast<double>(to.timestampSecs - from.timestampSecs);
    return std::abs(reported - ours) < 0.9 ? ours : reported;
}

double length_of(const PointList &line) {
    double ret = 0;
    for (std::size_t i = 1; i < line.size(); i++) ret += map_distance(projection_mg, line[i - 1], line[i]);
    return ret;
}

}  // namespace

/** Find the first tunnel of a way that is close enough. Tunnels with only a short gap between them are one. */
TunnelDrive::Way TunnelDrive::withTunnel(OnlyWay way) {
    Way ret{.way = std::move(way)};
    double begin = 0;
    for (const OnlyWay::Street &street : ret.way.streets) {
        const double end = begin + length_of(street.line);
        const bool isTunnel = street.flags & AF_UNDERGROUND;
        if (!ret.hasTunnel()) {
            if (begin > reach) return ret;
            if (isTunnel) ret.entrance = begin, ret.exit = end;
        }
        else if (isTunnel && begin - ret.exit <= shortGap) {
            ret.exit = end;
        }
        else if (!isTunnel && end - ret.exit > shortGap) {
            ret.hasExit = true;
            return ret;
        }
        begin = end;
    }
    /* It isn't known how it goes on. With only the last few meters missing, this is still the end of the tunnel. */
    if (ret.hasTunnel()) ret.hasExit = begin > ret.exit;
    return ret;
}

void TunnelDrive::setWay(OnlyWay way, Time now, double speed) {
    m_way = withTunnel(std::move(way));
    m_way_time = now;
    m_way_speed = speed;
}

const TunnelDrive::Way &TunnelDrive::way(const FindWay &findWay) {
    if (!m_way) setWay(findWay(), m_last->time, m_last->fix.speed / 3.6);
    return *m_way;
}

void TunnelDrive::changeWay(Time now, const FindWay &findWay) {
    if (!m_estimating || !m_way) return;
    /* it may already be waiting, or get slower */
    setWay(findWay(), now, drivenUntil(now).speed);
}

/** With the same speed up to where the vehicle has to brake, or slower from the start if there isn't enough space */
TunnelDrive::Driven TunnelDrive::drivenUntil(Time now) const {
    const double end = std::max(m_way->exit - kBeforeExit, 0.0), speed = m_way_speed;
    if (speed <= 0 || end <= 0) return {.distance = 0, .speed = 0};
    const double braking = std::max(kBraking, speed * speed / (2 * end));
    const double steady = (end - speed * speed / (2 * braking)) / speed, seconds = Seconds(now - m_way_time).count();
    if (seconds <= steady) return {.distance = speed * std::max(seconds, 0.0), .speed = speed};
    const double left = std::max(steady + speed / braking - seconds, 0.0); /* until it stands */
    return {.distance = end - braking * left * left / 2, .speed = braking * left};
}

void TunnelDrive::setPosition(const VehicleFix &fix, Time now, bool followsRoute) {
    *this = TunnelDrive();
    m_last = {.fix = fix, .time = now, .followsRoute = followsRoute};
}

/** The place on the way that is closest to a position */
std::optional<TunnelDrive::Place> TunnelDrive::placeOn(const OnlyWay &way, Point2i position) {
    std::optional<Place> ret;
    double begin = 0;
    for (const OnlyWay::Street &street : way.streets) {
        if (const std::optional<ClosestPoint> closest = closest_point(street.line, position)) {
            const double offset = map_distance(projection_mg, position, closest->point);
            if (!ret || offset < ret->offset) {
                double driven = begin;
                for (int i = 1; i <= closest->segment; i++)
                    driven += map_distance(projection_mg, street.line[i - 1], street.line[i]);
                driven += map_distance(projection_mg, street.line[closest->segment], closest->point);
                ret = {.distance = driven, .offset = offset};
            }
        }
        begin += length_of(street.line);
    }
    return ret;
}

/** Whether the vehicle can have got from the last position to this one. A receiver that repeats the last one tells that
 * it has stopped at once. */
bool TunnelDrive::isPossible(const VehicleFix &fix, Time now) const {
    const double seconds = seconds_between(m_last->fix, fix, now - m_last->time);
    const double speed = m_last->fix.speed / 3.6, moved = distance(m_last->fix.coord, fix.coord);
    const double braking = std::min(seconds, speed / kHardBraking);
    const double least = speed * braking - kHardBraking * braking * braking / 2;
    const double most = std::max(speed * 1.5, speed + kFaster) * (seconds + 1);
    return moved >= least - kNoise && moved <= most + kFurther;
}

/** Whether a position can be right although it was lost: the vehicle has left the tunnel, it is still before it, or it
 * is where it was expected */
bool TunnelDrive::isOnWay(const VehicleFix &fix, Time now) const {
    const std::optional<Point2i> position = from_geo(projection_mg, fix.coord);
    const std::optional<Place> place = m_way && position ? placeOn(m_way->way, *position) : std::nullopt;
    if (!place || place->offset > kBeside) return false;
    const double seconds = Seconds(now - m_way_time).count();
    if (place->distance > std::max(m_way_speed * 1.5, m_way_speed + kFaster) * seconds + kFurther) return false;
    if (m_way->hasExit && place->distance >= m_way->exit - kAtPortal) return true;
    if (!isPossible(fix, now)) return false;
    return place->distance < m_way->entrance - kNoise ||
           (place->offset <= 2 * kNoise && std::abs(place->distance - drivenUntil(now).distance) <= 5 * kNoise &&
            fix.speed / 3.6 >= 0.6 * m_way_speed);
}

/** Look at the positions that weren't used, and at the next one. They are right if they are like the ones of a real
 * vehicle for some time: another street than the one that was expected, or a tunnel with a receiver that works there.
 */
bool TunnelDrive::fitsToTheLast(const VehicleFix &fix, Time now) {
    const std::optional<Doubtful> last = std::exchange(m_doubtful, Doubtful{.fix = fix, .time = now});
    if (!last) {
        m_moving = 1;
        return false;
    }
    const double seconds = seconds_between(last->fix, fix, now - last->time);
    const double moved = distance(last->fix.coord, fix.coord);
    const double expected = (last->fix.speed + fix.speed) / 2 / 3.6 * seconds;
    bool fits = fix.speed >= minSpeed && moved >= 3 && std::abs(moved - expected) <= kNoise + 0.4 * expected;
    if (fits && moved >= kNoise) {
        const Point2i from = *from_geo(projection_mg, last->fix.coord), to = *from_geo(projection_mg, fix.coord);
        fits = std::abs(std::remainder(bearing(from, to) - fix.direction, 360)) <= 60;
    }
    m_moving = fits ? m_moving + 1 : 1;
    if (m_moving >= kEnough) return true;

    /* Somebody has taken another way out, and stands at a red light there. A receiver that has lost its position can
     * also repeat the same one again and again, or the last one before the tunnel. */
    const bool isAtLast = distance(m_last->fix.coord, fix.coord) <= 5 * kNoise;
    if (isAtLast || fix.speed >= minSpeed || !m_standing || distance(m_standing->fix.coord, fix.coord) > 2 * kNoise) {
        m_standing = Doubtful{.fix = fix, .time = now};
        m_isStandingAlive = false;
        return false;
    }
    m_isStandingAlive = m_isStandingAlive || !(m_standing->fix.coord == fix.coord);
    return m_isStandingAlive && now - m_standing->time >= kStandingTime;
}

bool TunnelDrive::canUse(const VehicleFix &fix, Time now, const FindWay &findWay) {
    if (!m_last || m_last->fix.speed < minSpeed) return true;
    const bool isKnown = fix.valid && fix.fixType > 0;
    if (!m_estimating) {
        const bool isDoubtful = !isKnown || !isPossible(fix, now);
        if (!isDoubtful && !m_last->followsRoute) return true;
        if (now - m_last->time > longest) return true;
        /* a tunnel is rare, so most positions end here */
        const Way &ahead = way(findWay);
        if (!ahead.hasTunnel()) return true;
        if (!isDoubtful) {
            const double seconds = seconds_between(m_last->fix, fix, now - m_last->time);
            if (m_last->fix.speed / 3.6 * seconds < ahead.entrance) return true;
            const std::optional<Point2i> position = from_geo(projection_mg, fix.coord);
            const std::optional<Place> place = position ? placeOn(ahead.way, *position) : std::nullopt;
            if (place && place->offset <= kBeside) return true;
        }
        m_estimating = true;
    }
    if (now - m_last->time > longest) {
        /* it is estimated for too long, so everything is better than that */
        return true;
    }
    if (!isKnown) {
        m_doubtful.reset();
        m_standing.reset();
        m_moving = 0;
        return false;
    }
    return isOnWay(fix, now) || fitsToTheLast(fix, now);
}

std::optional<EstimatedPosition> TunnelDrive::estimate(Time now, const FindWay &findWay) {
    if (!m_last || m_last->fix.speed < minSpeed || now - m_last->time > longest || !way(findWay).hasTunnel()) {
        m_estimating = false;
        return std::nullopt;
    }
    m_estimating = true;

    const auto [driven, speed] = drivenUntil(now);
    const double end = std::max(m_way->exit - kBeforeExit, 0.0);
    EstimatedPosition ret{.speed = speed * 3.6};
    double begin = 0;
    bool isFound = false;
    for (const OnlyWay::Street &street : m_way->way.streets) {
        for (std::size_t i = 1; i < street.line.size(); i++) {
            const Point2i a = street.line[i - 1], b = street.line[i];
            const double length = map_distance(projection_mg, a, b);
            if (!isFound && begin + length >= driven) {
                const double part = length > 0 ? std::clamp((driven - begin) / length, 0.0, 1.0) : 0;
                ret.street = street.item;
                ret.streetFlags = street.flags;
                ret.streetDirection = street.direction;
                ret.begin = a;
                ret.end = b;
                ret.position = {
                    a.x + static_cast<int>(std::lround((b.x - a.x) * part)),
                    a.y + static_cast<int>(std::lround((b.y - a.y) * part))};
                isFound = true;
            }
            begin += length;
            if (!isFound) continue;
            ret.ahead.push_back(b);
            if (begin >= end) return ret;
        }
    }
    return isFound ? std::optional(ret) : std::nullopt;
}
