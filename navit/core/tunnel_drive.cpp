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
/** In m/s², no car can brake harder */
constexpr double kHardestBraking = 10;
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
/** In seconds and meters, how far they are apart, and how long all of them are. A receiver can have ten per second. */
constexpr double kStep = 0.8, kEnoughMeters = 15;
/** The same for a vehicle that stands somewhere */
constexpr std::chrono::milliseconds kStandingTime{10000};
/** In meters and seconds, how long the trail is that a new position is compared with, and for how long at least */
constexpr double kTrail = 30, kTrailTime = 0.8;
/** In meters, a shorter move has no direction */
constexpr double kDirection = 3;
/** In degrees, how much the direction of a vehicle can differ from the one of its street, or of its last move */
constexpr double kSameDirection = 60;

double distance(const GeoCoord &a, const GeoCoord &b) {
    const std::optional<Point2i> from = from_geo(projection_mg, a), to = from_geo(projection_mg, b);
    return from && to ? map_distance(projection_mg, *from, *to) : std::numeric_limits<double>::infinity();
}

/** How much two directions differ, from 0 to 180 */
double turn_between(double a, double b) { return std::abs(std::remainder(a - b, 360)); }

/** The direction from one position to another one that isn't the same */
double direction_of(const VehicleFix &from, const VehicleFix &to) {
    return bearing(*from_geo(projection_mg, from.coord), *from_geo(projection_mg, to.coord));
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
    std::vector<Known> trail = m_estimating ? std::vector<Known>() : std::exchange(m_trail, {});
    *this = TunnelDrive();
    m_last = {.fix = fix, .time = now, .followsRoute = followsRoute};
    trail.push_back(*m_last);
    /* the first one is the last one that is far enough away */
    const auto isLongEnough = [&](const Known &known) {
        const Move move = moveBetween(known.fix, fix, now - known.time);
        return move.expected >= kTrail && move.time.least >= kTrailTime;
    };
    const auto first = std::ranges::find_if(trail.rbegin(), trail.rend(), isLongEnough);
    if (first != trail.rend()) trail.erase(trail.begin(), std::prev(first.base()));
    m_trail = std::move(trail);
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
                const Point2i a = street.line[closest->segment];
                const std::size_t next = std::min(std::size_t(closest->segment) + 1, street.line.size() - 1);
                ret = {.distance = driven, .offset = offset, .direction = bearing(a, street.line[next])};
            }
        }
        begin += length_of(street.line);
    }
    return ret;
}

/**
 * The time between two positions
 *
 * The clock of the receiver is right for a recorded track that is played faster, but it may only have whole seconds.
 * Ten positions per second and a track that is ten times as fast look the same until a second has passed.
 */
TunnelDrive::Span TunnelDrive::spanBetween(const VehicleFix &from, const VehicleFix &to, Time passed) {
    const double ours = std::max(Seconds(passed).count(), 0.0);
    if (from.timestampSecs <= 0 || to.timestampSecs <= from.timestampSecs) return {.least = ours, .most = ours};
    const auto reported = static_cast<double>(to.timestampSecs - from.timestampSecs);
    if (std::abs(reported - ours) < 1.1) return {.least = std::min(ours, reported), .most = std::max(ours, reported)};
    return {.least = reported, .most = reported};
}

TunnelDrive::Move TunnelDrive::moveBetween(const VehicleFix &from, const VehicleFix &to, Time passed) {
    Move ret{.distance = distance(from.coord, to.coord), .time = spanBetween(from, to, passed)};
    ret.expected = (from.speed + to.speed) / 2 / 3.6 * ret.time.least;
    ret.forward = ret.distance;
    if (std::isfinite(ret.distance) && ret.distance >= kDirection) {
        /* it can have turned round, but then it moves to the side */
        const double direction = direction_of(from, to);
        if (turn_between(direction, from.direction) > 120 && turn_between(direction, to.direction) > 120)
            ret.forward = 0;
    }
    return ret;
}

/** In meters, what a vehicle needs until it stands or until the time is over. The speed is in m/s. */
double TunnelDrive::leastDistance(double speed, double seconds) {
    const double braking = std::min(seconds, speed / kHardestBraking);
    return speed * braking - kHardestBraking * braking * braking / 2;
}

bool TunnelDrive::isTooFar(const VehicleFix &fix, Time now) const {
    const Move move = moveBetween(m_last->fix, fix, now - m_last->time);
    const double speed = m_last->fix.speed / 3.6;
    return move.distance > std::max(speed * 1.5, speed + kFaster) * (move.time.most + 1) + kFurther;
}

/** Whether the vehicle can have got from the last position to this one, and at least with half of the speeds that the
 * receiver tells. It has to come some meters further even if it stops. */
bool TunnelDrive::isPossible(const VehicleFix &fix, Time now) const {
    const Move move = moveBetween(m_last->fix, fix, now - m_last->time);
    if (isTooFar(fix, now) || move.forward < leastDistance(m_last->fix.speed / 3.6, move.time.least)) return false;
    return fix.speed < minSpeed || !move.isTooShort();
}

/** A receiver that has lost its position can repeat the last one and tell that the vehicle stands */
bool TunnelDrive::stopsTooSuddenly(const VehicleFix &fix, Time now) const {
    const Move move = moveBetween(m_last->fix, fix, now - m_last->time);
    const double speed = m_last->fix.speed / 3.6;
    /* The speed isn't exact. With many positions per second the way between two of them isn't either. */
    if (speed - fix.speed / 3.6 > kHardestBraking * move.time.least + 1) return true;
    return fix.speed < minSpeed && move.time.least >= kStep / 2 && move.forward < leastDistance(speed, move.time.least);
}

/**
 * It can also repeat the last one together with its speed, or invent something close to it
 *
 * @return The one of the trail from where the vehicle seems to stay at the same place although it drives
 */
const TunnelDrive::Known *TunnelDrive::findStall(const VehicleFix &fix, Time now) const {
    if (fix.speed < minSpeed) return nullptr;
    const auto it = std::ranges::find_if(m_trail, [&](const Known &known) {
        const Move move = moveBetween(known.fix, fix, now - known.time);
        return move.expected >= kNoise && move.time.least >= kTrailTime && move.isTooShort();
    });
    return it == m_trail.end() ? nullptr : &*it;
}

/** The positions behind it on the trail were used, too, but they were wrong */
void TunnelDrive::goBackTo(const Known &right, const FindWay &findWay) {
    /* the way begins at the last one that was used, the vehicle was there earlier than the receiver says */
    const Known &used = m_trail.back();
    const double speed = right.fix.speed / 3.6;
    const Seconds driven(moveBetween(right.fix, used.fix, used.time - right.time).forward / speed);
    setWay(findWay(), std::min(right.time + std::chrono::duration_cast<Time>(driven), used.time), speed);
    m_last = right;
}

bool TunnelDrive::isBeforeTheTunnel(const VehicleFix &fix) const {
    const std::optional<Point2i> position = from_geo(projection_mg, fix.coord);
    const std::optional<Place> place = m_way && position ? placeOn(m_way->way, *position) : std::nullopt;
    return place && place->offset <= kBeside && place->distance < m_way->entrance - kNoise;
}

/** Whether it is still the last one, and the vehicle was in a tunnel since then */
bool TunnelDrive::isRepeated(const VehicleFix &fix) const {
    return m_way && m_way->hasTunnel() && !m_trail.empty() && distance(m_trail.back().fix.coord, fix.coord) < 1;
}

/** Whether a position can be right although it was lost: the vehicle has left the tunnel, it is still before it, or it
 * is where it was expected */
bool TunnelDrive::isOnWay(const VehicleFix &fix, Time now) const {
    const std::optional<Point2i> position = from_geo(projection_mg, fix.coord);
    const std::optional<Place> place = m_way && position ? placeOn(m_way->way, *position) : std::nullopt;
    if (!place || place->offset > kBeside) return false;
    const double seconds = Seconds(now - m_way_time).count();
    if (place->distance > std::max(m_way_speed * 1.5, m_way_speed + kFaster) * seconds + kFurther) return false;
    /* a slow vehicle doesn't know its direction */
    if (m_way->hasExit && place->distance >= m_way->exit - kAtPortal &&
        (fix.speed < minSpeed || !fix.hasDirection || turn_between(fix.direction, place->direction) <= kSameDirection))
        return true;
    if (!isPossible(fix, now)) return false;
    if (place->distance < m_way->entrance - kNoise) return true;
    /* directly behind the last position, one that is only repeated isn't far from the expected one either */
    const double expected = drivenUntil(now).distance;
    return place->offset <= 2 * kNoise && std::abs(place->distance - expected) <= std::min(5 * kNoise, expected / 3) &&
           fix.speed / 3.6 >= 0.6 * m_way_speed;
}

/** Look at the positions that weren't used, and at the next one. They are right if they are like the ones of a real
 * vehicle for some time: another street than the one that was expected, or a tunnel with a receiver that works there.
 */
bool TunnelDrive::fitsToTheLast(const VehicleFix &fix, Time now) {
    const Doubtful current{.fix = fix, .time = now};
    /* many positions per second are so close together that their errors are larger than the way between them */
    const auto fits = [&](const Doubtful &from) {
        const Move move = moveBetween(from.fix, fix, now - from.time);
        const double most = (from.fix.speed + fix.speed) / 2 / 3.6 * move.time.most;
        return !move.isTooShort() && move.distance <= 1.4 * most + kNoise &&
               (move.distance < kNoise || !fix.hasDirection ||
                turn_between(direction_of(from.fix, fix), fix.direction) <= kSameDirection);
    };
    if (fix.speed < minSpeed) {
        m_driving.clear();
    }
    else if (m_driving.empty()) {
        m_driving = {current};
    }
    else if (spanBetween(m_driving.back().fix, fix, now - m_driving.back().time).least >= kStep) {
        if (!fits(m_driving.back())) m_driving.clear();
        m_driving.push_back(current);
        /* only a vehicle that really drives gets away from the first one */
        const Doubtful &first = m_driving.front();
        const Move move = moveBetween(first.fix, fix, now - first.time);
        if (std::ssize(m_driving) >= kEnough && move.forward >= kEnoughMeters) {
            if (move.forward >= 0.6 * move.expected) return true;
            m_driving = {current};
        }
    }

    /* Somebody has taken another way out, and stands at a red light there, or he had to stop before the tunnel at once.
     * A receiver that has lost its position can also repeat the same one again and again, or the last one before the
     * tunnel. */
    const bool isAtLast = distance(m_last->fix.coord, fix.coord) <= 5 * kNoise && !isBeforeTheTunnel(fix);
    if (isAtLast || fix.speed >= minSpeed || !m_standing || distance(m_standing->fix.coord, fix.coord) > 2 * kNoise) {
        m_standing = current;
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
        const Known *stall = isKnown ? findStall(fix, now) : nullptr;
        const bool isDoubtful = !isKnown || stall || isTooFar(fix, now) || stopsTooSuddenly(fix, now);
        if (!isDoubtful && !m_last->followsRoute) return true;
        if (now - m_last->time > longest) return !isRepeated(fix);
        if (stall) goBackTo(*stall, findWay);
        /* a tunnel is rare, so most positions end here */
        const Way &ahead = way(findWay);
        if (!ahead.hasTunnel()) return true;
        if (!isDoubtful) {
            const double seconds = spanBetween(m_last->fix, fix, now - m_last->time).most;
            if (m_last->fix.speed / 3.6 * seconds < ahead.entrance) return true;
            const std::optional<Point2i> position = from_geo(projection_mg, fix.coord);
            const std::optional<Place> place = position ? placeOn(ahead.way, *position) : std::nullopt;
            if (place && place->offset <= kBeside) return true;
        }
        m_estimating = true;
    }
    if (now - m_last->time > longest) {
        /* it is estimated for too long, so everything else is better than that */
        return !isKnown || !isRepeated(fix);
    }
    if (!isKnown) {
        m_driving.clear();
        m_standing.reset();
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
