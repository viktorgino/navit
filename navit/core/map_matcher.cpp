#include "core/map_matcher.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

/* All costs are the negative logarithm of a probability, so 1 is e times less likely and 5 is 150 times. */

/** In seconds, how long the shift of a receiver stays similar */
constexpr double kShiftTime = 40;
/** In meters, the usual shift. The one that the receiver reports is only believed between the limits. */
constexpr double kShift = 5, kMinShift = 3.5, kMaxShift = 10;
/** Large errors are more frequent than a normal distribution says, so their cost grows slower beyond this one */
constexpr double kUsualCost = 4;
/** Of a position that doesn't fit to a street at all, a receiver can be wrong for a moment */
constexpr double kMaxPositionCost = 10;
/** Reflections can also begin suddenly, and stay for some seconds. The shift is up to so many meters then, more isn't
 * likely. */
constexpr double kReflection = 20;
/** For the begin of a reflection, and for its end */
constexpr double kReflectionCost = 4, kNoReflectionCost = 1;
/** In seconds. A vehicle doesn't stay beside the same house for long, so each time this long costs 1. */
constexpr double kReflectionTime = 20;
/** How much of the next difference goes into what is known about the noise, and the most in square meters */
constexpr double kNoisePart = 0.1, kMaxNoise = 36;

/** In degrees. Receivers know the direction of a fast vehicle well, but tell it late. */
constexpr double kHeadingError = 9;
constexpr double kMaxHeadingCost = 5.5;
/** The one of a slow vehicle can be from before it has turned. It decides if nothing else does: at the start, or if the
 * vehicle stands at a junction. But alone it isn't enough for RouteFollower::min_confidence. */
constexpr double kMaxOldHeadingCost = 1.3;
/** How much of a turn a receiver may not know yet, and at most in degrees */
constexpr double kLate = 0.4, kMaxLate = 40;

/** For the vehicle to be somewhere where it can't have driven */
constexpr double kJumpCost = 12;
/** The same if it was only expected at the last place, see startAt() */
constexpr double kUnexpectedCost = 2;
constexpr double kTurnAroundCost = 2.5;
/** In km/h, nobody turns around faster. So much more costs 1. */
constexpr double kTurnAroundSpeed = 20, kTurnAroundScale = 10;
constexpr double kForbiddenTurnCost = 4;
constexpr double kLeaveRouteCost = 0.75;
/** For each position beside all streets, and once for leaving or joining them there */
constexpr double kNoStreetCost = 4;
constexpr double kLeaveStreetsCost = 4;
constexpr double kJoinStreetsCost = 3;
/** For each position with a signal in a tunnel */
constexpr double kTunnelCost = 0.7;
/** A position that is so much less likely than the last one is only used if the next one is at the same place, or if
 * there are too many of them */
constexpr double kDoubtfulCost = 7;
/** In meters, how much farther than its speed allows a vehicle can seem to be */
constexpr double kTooFar = 30;
constexpr int kMaxDoubtful = 3;
/** How much farther than its speed says the vehicle can have driven, and in meters. So many more meters cost 1. */
constexpr double kFaster = 1.3, kFarther = 5, kFartherScale = 5;
/** The same beside the streets: the part of the way, and the most that a position to the side costs there */
constexpr double kBeside = 0.4, kMaxBesideCost = 6;
/** A street on which the vehicle can go on is a candidate as if the position was only so unlikely there */
constexpr double kFollowingCost = 2;
/** In meters, how far a position can be behind the last one because of noise */
constexpr double kBackwards = 20;

constexpr double kNever = std::numeric_limits<double>::infinity();

}  // namespace

void MapMatcher::reset() {
    m_last.count = m_next.count = 0;
    m_best.reset();
    m_step = 0;
    m_doubtful = 0;
    m_isExpected = false;
    m_routeProbability.reset();
    m_heading.reset();
    m_seconds = 0;
    m_noise = usual_noise;
    m_driven.reset();
    m_knowsSpeed = false;
}

void MapMatcher::startAt(const ItemRef &street, int direction, Point2i place) {
    reset();
    Candidate &candidate = m_last.candidates[0];
    candidate = {};
    candidate.ref = street;
    candidate.way = NearbyStreets::Way{0, direction};
    candidate.point = m_last.point = place;
    m_last.count = 1;
    m_isExpected = true;
}

bool MapMatcher::updateStreet(Candidate &candidate, const NearbyStreets &streets) {
    if (!candidate.way) return true;
    if (const std::optional<std::uint32_t> street = streets.find(candidate.ref)) {
        candidate.way->street = *street;
        return true;
    }
    /* another build of the map has the same line, but maybe not from the same end */
    for (std::uint32_t i = 0; i < streets.size(); ++i) {
        const NearbyStreets::Street &street = streets[i];
        if (candidate.begin == candidate.end || !street.area.contains(candidate.begin)) continue;
        const std::span<const Point2i> points = streets.points(street);
        for (std::size_t p = 0; p + 1 < points.size(); ++p) {
            const bool isSame = points[p] == candidate.begin && points[p + 1] == candidate.end;
            if (!isSame && (points[p] != candidate.end || points[p + 1] != candidate.begin)) continue;
            const double before = streets.distances(street)[p], after = streets.distances(street)[p + 1];
            candidate.way = NearbyStreets::Way{i, isSame ? candidate.way->direction : -candidate.way->direction};
            candidate.ref = street.ref;
            candidate.segment = static_cast<int>(p);
            candidate.along = isSame ? before + candidate.behind : after - candidate.behind;
            candidate.behind = candidate.along - before;
            candidate.begin = points[p];
            candidate.end = points[p + 1];
            return true;
        }
    }
    return false;
}

void MapMatcher::updateStreets(const NearbyStreets &streets) {
    int count = 0;
    for (int i = 0; i < m_last.count; ++i) {
        if (!updateStreet(m_last.candidates[i], streets)) continue;
        if (count != i) m_last.candidates[count] = m_last.candidates[i];
        ++count;
    }
    m_last.count = count;
    if (m_best && !updateStreet(*m_best, streets)) {
        /* the vehicle is somewhere else, or this is another map */
        m_best.reset();
        m_last.count = 0;
    }
}

/** Keep the ones with the lowest cost, they are in this order */
void MapMatcher::addCandidate(const Candidate &candidate) {
    int i = std::min(m_next.count, max_candidates - 1);
    if (m_next.count == max_candidates && m_next.candidates[i].cost <= candidate.cost) return;
    for (; i > 0 && m_next.candidates[i - 1].cost > candidate.cost; --i)
        m_next.candidates[i] = m_next.candidates[i - 1];
    m_next.candidates[i] = candidate;
    m_next.count = std::min(m_next.count + 1, max_candidates);
}

void MapMatcher::findCandidates(const Position &position, const NearbyStreets &streets) {
    m_next.count = 0;
    m_next.point = position.point;
    const double unit = position.metersPerUnit;
    /* Where the vehicle is without the shift that is known. In the direction of its street that is only seen after a
     * bend, but then it is known at the next junction where it has to be. */
    const Shift shift = m_last.count ? m_last.candidates[0].shift : Shift();
    const double px = position.point.x - shift.x / unit, py = position.point.y - shift.y / unit;
    const int margin = static_cast<int>(search_distance / unit) + 1, middleX = static_cast<int>(px),
              middleY = static_cast<int>(py);
    const CoordRect area{middleX - margin, middleY - margin, middleX + margin, middleY + margin};

    /* it is still the one from before the bend then */
    const double turned = std::min(m_turned * kLate, kMaxLate);
    const double headingVariance = kHeadingError * kHeadingError + turned * turned;
    const double maxHeadingCost = position.isHeadingOld ? kMaxOldHeadingCost : kMaxHeadingCost;
    /* a reflection can shift the position farther away from it than from many others */
    const auto isFollowing = [&](const NearbyStreets::Way &way) {
        return std::ranges::any_of(m_last.all(), [&](const Candidate &last) {
            return last.way && (*last.way == way || streets.isConnected(*last.way, way));
        });
    };

    for (std::uint32_t i = 0; i < streets.size(); ++i) {
        const NearbyStreets::Street &street = streets[i];
        if (!street.area.intersects(area) || (!street.isForward && !street.isBackward)) continue;
        const std::span<const Point2i> points = streets.points(street);
        const std::span<const int> angles = streets.angles(street);
        std::array<Candidate, 2> best;
        best[0].cost = best[1].cost = kNever;
        for (std::size_t p = 0; p + 1 < points.size(); ++p) {
            const double ax = (points[p].x - px) * unit, ay = (points[p].y - py) * unit;
            const double vx = (points[p + 1].x - static_cast<double>(points[p].x)) * unit,
                         vy = (points[p + 1].y - static_cast<double>(points[p].y)) * unit;
            const double length = vx * vx + vy * vy;
            if (length <= 0) continue;
            const double part = std::clamp(-(ax * vx + ay * vy) / length, 0., 1.);
            const double x = -(ax + part * vx), y = -(ay + part * vy);
            const double distance = x * x + y * y;
            if (distance > search_distance * search_distance) continue;
            const double unshifted = (x + shift.x) * (x + shift.x) + (y + shift.y) * (y + shift.y);
            const double positionCost = std::min(distance, unshifted) / (2 * kShift * kShift);
            for (const int direction : {1, -1}) {
                if (!(direction > 0 ? street.isForward : street.isBackward)) continue;
                double headingCost = 0;
                if (position.heading) {
                    const double angle = std::remainder(*position.heading - angles[p] - (direction > 0 ? 0 : 180), 360);
                    headingCost = std::min(angle * angle / (2 * headingVariance), maxHeadingCost);
                }
                Candidate &candidate = best[direction > 0 ? 0 : 1];
                if (positionCost + headingCost >= candidate.cost) continue;
                candidate.way = NearbyStreets::Way{i, direction};
                candidate.segment = static_cast<int>(p);
                candidate.begin = points[p];
                candidate.end = points[p + 1];
                candidate.behind = std::sqrt(length) * part;
                candidate.x = x + shift.x;
                candidate.y = y + shift.y;
                /* The shift along a street can't be seen, but the one behind its end can */
                candidate.isBehindEnd = part <= 0 || part >= 1;
                const double size = std::sqrt(candidate.isBehindEnd ? distance : length);
                if (!candidate.isBehindEnd) {
                    candidate.nx = vy / size;
                    candidate.ny = -vx / size;
                }
                else {
                    candidate.nx = size > 0.1 ? x / size : vy / std::sqrt(length);
                    candidate.ny = size > 0.1 ? y / size : -vx / std::sqrt(length);
                }
                candidate.point = {
                    points[p].x + static_cast<int>(part * vx / unit), points[p].y + static_cast<int>(part * vy / unit)};
                candidate.fixedCost = headingCost;
                candidate.cost = positionCost + headingCost;
            }
        }
        for (Candidate &candidate : best) {
            if (!candidate.way) continue;
            candidate.ref = street.ref;
            candidate.along = streets.distances(street)[candidate.segment] + candidate.behind;
            if (isFollowing(*candidate.way))
                candidate.cost = std::min(candidate.cost, candidate.fixedCost + kFollowingCost);
            if (((street.flags & AF_UNDERGROUND) != 0) == position.hasSignal) {
                candidate.fixedCost += kTunnelCost;
                candidate.cost += kTunnelCost;
            }
            addCandidate(candidate);
        }
    }
    /* the vehicle isn't on any street, this place is always free */
    Candidate &nowhere = m_next.candidates[m_next.count++];
    nowhere = {};
    nowhere.point = position.point;
    nowhere.fixedCost = kNoStreetCost;
}

/** Find out for each candidate from which one of the last ones the vehicle has come */
void MapMatcher::connect(const Position &position, NearbyStreets &streets) {
    const double sigma = position.accuracy > 0 ? std::clamp(position.accuracy / 1.5, kMinShift, kMaxShift) : kShift;
    const double dx = (position.point.x - static_cast<double>(m_last.point.x)) * position.metersPerUnit,
                 dy = (position.point.y - static_cast<double>(m_last.point.y)) * position.metersPerUnit;
    const double driven = m_last.count ? std::hypot(dx, dy) : 0;
    const double seconds = std::clamp(driven / std::max(position.speed / 3.6, 1.), 0.1, 60.);
    const double keep = std::exp(-seconds / kShiftTime), change = sigma * sigma * (1 - keep * keep);
    const Shift unknown{.xx = sigma * sigma, .yy = sigma * sigma};
    const Shift reflected{.xx = kReflection * kReflection, .yy = kReflection * kReflection};

    for (int i = 0; i < m_next.count; ++i) m_next.candidates[i].cost = kNever;

    const auto isReflected = [&](const Shift &shift) { return std::hypot(shift.x, shift.y) > 2 * sigma; };
    /* Set what is known about a candidate if the vehicle has come from another one, if that is the best way */
    const auto use = [&](Candidate &next, const Shift &shift, double cost) {
        cost += next.fixedCost;
        if (cost >= next.cost) return;
        if (!next.way) {
            next.cost = cost;
            next.shift = shift;
            return;
        }
        struct Observed {
            double cost;
            std::optional<double> surprise; /**< See Candidate::surprise */
            Shift after;
        };
        const auto observe = [&](const Shift &before) {
            const double expected = before.x * next.nx + before.y * next.ny;
            const double kx = before.xx * next.nx + before.xy * next.ny, ky = before.xy * next.nx + before.yy * next.ny;
            const double known = kx * next.nx + ky * next.ny, variance = known + m_noise;
            const double difference = next.x * next.nx + next.y * next.ny - expected;
            const double normalCost = difference * difference / (2 * variance);
            const Shift after{
                .x = before.x + kx * difference / variance,
                .y = before.y + ky * difference / variance,
                .xx = before.xx - kx * kx / variance,
                .xy = before.xy - kx * ky / variance,
                .yy = before.yy - ky * ky / variance};
            return Observed{
                .cost = kUsualCost * std::log1p(normalCost / kUsualCost) + 0.5 * std::log(variance / m_noise),
                .surprise = difference * difference - known,
                .after = after};
        };
        Observed best = observe(shift);
        /* reflections come and go suddenly */
        const bool wasReflected = isReflected(shift);
        for (const bool isBack : {true, false}) {
            Observed other = observe(isBack ? unknown : reflected);
            other.cost += isBack && wasReflected ? kNoReflectionCost : kReflectionCost;
            other.surprise.reset();
            if (other.cost < best.cost) best = other;
        }
        if (best.cost > kMaxPositionCost) best = {.cost = kMaxPositionCost, .surprise = {}, .after = shift};
        cost += best.cost;
        if (cost >= next.cost) return;
        next.cost = cost;
        next.shift = best.after;
        next.surprise = best.surprise;
    };

    /* Beside the streets nothing tells where the vehicle can be. But if it was a reflection on a street, it is one here
     * too: the vehicle hasn't jumped to the side. */
    double besideCost = 0;
    if (m_driven) {
        const double heading = position.heading.value_or(0) * std::numbers::pi / 180;
        const double wrong = position.heading && !position.isHeadingOld
                                 ? std::hypot(dx - *m_driven * std::sin(heading), dy - *m_driven * std::cos(heading))
                                 : std::max(driven - *m_driven, 0.);
        const double variance = 4 * m_noise + change + kBeside * kBeside * *m_driven * *m_driven;
        besideCost = std::min(kUsualCost * std::log1p(wrong * wrong / (2 * variance) / kUsualCost), kMaxBesideCost);
    }

    if (m_last.count == 0) {
        /* a vehicle that has just been switched on is usually on or beside a street */
        for (int i = 0; i < m_next.count; ++i)
            use(m_next.candidates[i], unknown, m_next.candidates[i].way ? 0 : kLeaveStreetsCost);
        return;
    }
    const double jump = m_isExpected ? kUnexpectedCost : kJumpCost;
    /* otherwise it can always just have turned, if the receiver doesn't tell a direction */
    const double turnAroundCost = kTurnAroundCost + std::max(position.speed - kTurnAroundSpeed, 0.) / kTurnAroundScale;
    const Shift known = m_last.candidates[0].shift; /* see findCandidates() */
    double lowest = kNever;
    for (const Candidate &last : m_last.all()) lowest = std::min(lowest, last.cost);
    for (int i = 0; i < m_next.count; ++i) use(m_next.candidates[i], unknown, lowest + jump);

    for (const Candidate &last : m_last.all()) {
        Shift shift = last.shift;
        if (m_isExpected) shift = unknown;
        shift.x *= keep;
        shift.y *= keep;
        shift.xx = shift.xx * keep * keep + change;
        shift.xy *= keep * keep;
        shift.yy = shift.yy * keep * keep + change;
        if (!last.way) {
            for (int i = 0; i < m_next.count; ++i) {
                Candidate &next = m_next.candidates[i];
                use(next, shift, last.cost + (next.way ? kJoinStreetsCost : besideCost));
            }
            continue;
        }

        /* nobody drives beside a reflecting house for a long time */
        const double reflectedCost = isReflected(last.shift) ? seconds / kReflectionTime : 0;
        const NearbyStreets::Way way = *last.way;
        const double length = streets[way.street].length;
        const double begin = way.direction > 0 ? last.along : length - last.along;
        const double scale = m_isExpected ? 100 : 3 + 0.1 * driven;
        const auto go = [&](Candidate &next, double distance, double cost) {
            /* The way between the positions is longer if the error of the receiver changes to the side. But behind the
             * end of a street the vehicle has really gone on. */
            const double x = (next.point.x - static_cast<double>(last.point.x)) * position.metersPerUnit +
                             (next.isBehindEnd ? next.x - known.x : 0),
                         y = (next.point.y - static_cast<double>(last.point.y)) * position.metersPerUnit +
                             (next.isBehindEnd ? next.y - known.y : 0);
            const double straight = std::hypot(x, y);
            cost += std::abs(distance - straight) / scale + reflectedCost;
            if (m_driven) {
                const double most = kFaster * *m_driven + position.speed / 3.6 + kFarther;
                cost += std::max(distance - most, 0.) / kFartherScale;
            }
            if (last.onRoute && !next.onRoute) cost += kLeaveRouteCost;
            if (cost < jump) use(next, shift, last.cost + cost);
        };
        for (int i = 0; i < m_next.count; ++i) {
            Candidate &next = m_next.candidates[i];
            if (!next.way) {
                use(next, shift, last.cost + reflectedCost + kLeaveStreetsCost + besideCost);
                continue;
            }
            const double nextLength = streets[next.way->street].length;
            const double end = next.way->direction > 0 ? next.along : nextLength - next.along;
            if (*next.way == way) {
                if (end - begin > -kBackwards) go(next, end - begin, 0);
            }
            else if (next.way->street == way.street) {
                go(next, std::abs(next.along - last.along), turnAroundCost);
            }
            else if (begin + nextLength - end < kBackwards && streets.isConnected(*next.way, way)) {
                go(next, end - nextLength - begin, 0);
            }
        }
        const double limit = 1.5 * driven + (m_isExpected ? 1000 : 40);
        for (const NearbyStreets::Reached &reached : streets.search(way, length - begin, limit)) {
            for (int i = 0; i < m_next.count; ++i) {
                Candidate &next = m_next.candidates[i];
                if (!next.way || *next.way != reached.way) continue;
                const double along =
                    next.way->direction > 0 ? next.along : streets[next.way->street].length - next.along;
                go(next, reached.distance + along, reached.forbiddenTurns * kForbiddenTurnCost);
            }
        }
    }
}

double MapMatcher::confidenceOf(const Candidate &best, const NearbyStreets &streets) const {
    const bool hasRoute =
        std::ranges::any_of(m_next.all(), [](const Candidate &candidate) { return candidate.onRoute; });
    double same = 0, all = 0;
    for (const Candidate &candidate : m_next.all()) {
        const double probability = std::exp(best.cost - candidate.cost);
        all += probability;
        if (!candidate.way) continue;
        /* the same street is another way in the other direction, although one begins where the other one ends */
        if (candidate.way->street == best.way->street && candidate.way->direction != best.way->direction) continue;
        if (hasRoute ? candidate.onRoute == best.onRoute
                     : *candidate.way == *best.way || streets.isConnected(*candidate.way, *best.way) ||
                           streets.isConnected(*best.way, *candidate.way))
            same += probability;
    }
    return same / all;
}

std::optional<MapMatcher::Match> MapMatcher::update(
    const Position &position, NearbyStreets &streets, const std::function<bool(const ItemRef &, int)> &isOnRoute) {
    if (streets.empty()) {
        /* Without a map nobody knows whether the vehicle is on a street. It can be switched on later. */
        reset();
        return std::nullopt;
    }
    const auto distanceFrom = [&](Point2i point) {
        return std::hypot(
                   position.point.x - static_cast<double>(point.x), position.point.y - static_cast<double>(point.y)) *
               position.metersPerUnit;
    };
    if (m_best && distanceFrom(m_position) > elsewhere_distance) reset();
    if (m_isExpected) {
        /* now the streets are there to find the place in them */
        updateStreets(streets);
        if (m_last.count) {
            Candidate &expected = m_last.candidates[0];
            const NearbyStreets::Street &street = streets[expected.way->street];
            if (const auto closest = closest_point(streets.points(street), expected.point)) {
                const Point2i begin = streets.points(street)[closest->segment];
                const double x = closest->point.x - static_cast<double>(begin.x),
                             y = closest->point.y - static_cast<double>(begin.y);
                expected.along =
                    streets.distances(street)[closest->segment] + std::hypot(x, y) * position.metersPerUnit;
            }
        }
    }
    m_knowsSpeed = m_knowsSpeed || position.speed > 0;
    if (m_driven && m_knowsSpeed && position.seconds)
        *m_driven += (position.speed + m_lastSpeed) / 2 / 3.6 * *position.seconds;
    else
        m_driven.reset();
    m_lastSpeed = position.speed;
    m_turned = m_heading && position.heading ? std::abs(std::remainder(*position.heading - *m_heading, 360)) : 0;
    m_heading = position.heading;
    findCandidates(position, streets);
    /* there can also be another route since the last position */
    for (Layer *layer : {&m_last, &m_next}) {
        for (int i = 0; i < layer->count; ++i) {
            Candidate &candidate = layer->candidates[i];
            candidate.onRoute = candidate.way && isOnRoute(candidate.ref, candidate.way->direction);
        }
    }
    connect(position, streets);
    std::sort(
        m_next.candidates.begin(), m_next.candidates.begin() + m_next.count,
        [](const Candidate &a, const Candidate &b) { return a.cost < b.cost; });

    const Candidate best = m_next.candidates[0];
    const bool isStart = m_last.count == 0 || m_isExpected;
    if (!isStart && m_best && m_best->way) {
        double lowest = kNever;
        for (const Candidate &last : m_last.all()) lowest = std::min(lowest, last.cost);
        const bool isLikeTheLast = m_doubtful > 0 && distanceFrom(m_doubt) < 2 * m_step + kBackwards;
        /* on a straight street a wrong position can also be far ahead or behind */
        const double usual = m_speed > 0 ? m_step * std::max(position.speed / m_speed, 1.) : 0;
        m_seconds += position.seconds.value_or(0);
        const double possible = std::max(2 * usual, 1.5 * position.speed / 3.6 * std::max(m_seconds, 1.));
        /* a speed of 0 can also mean that the receiver doesn't know it, and without the time the first step isn't known
         */
        const bool isKnown = position.speed > 0 && (m_seconds > 0 || m_step > 0);
        const bool isTooFar = isKnown && distanceFrom(m_position) > possible * (m_doubtful + 1) + kTooFar;
        if ((best.cost - lowest > kDoubtfulCost || isTooFar) && !isLikeTheLast && m_doubtful < kMaxDoubtful) {
            ++m_doubtful;
            m_doubt = position.point;
            return goOn(position, streets);
        }
    }
    m_step = m_best ? distanceFrom(m_position) / (m_doubtful + 1) : 0;
    m_seconds = 0;
    m_doubtful = 0;
    m_position = position.point;
    m_speed = position.speed;
    m_best = best;
    double onRoute = 0, all = 0;
    for (const Candidate &candidate : m_next.all()) {
        const double probability = std::exp(best.cost - candidate.cost);
        all += probability;
        if (candidate.onRoute) onRoute += probability;
    }
    /* one position alone doesn't tell much */
    m_routeProbability.reset();
    if (!isStart) m_routeProbability = onRoute / all;

    std::optional<Match> ret;
    if (best.way) {
        ret = Match{
            .street = best.way->street,
            .direction = best.way->direction,
            .segment = best.segment,
            .point = best.point,
            .confidence = confidenceOf(best, streets)};
    }
    /* a slow vehicle hasn't moved only because the next position is another one */
    const bool hasMoved = !m_driven || *m_driven >= 2 * std::sqrt(m_noise);
    if (isStart || (distanceFrom(m_last.point) >= layer_distance && hasMoved)) {
        for (int i = 0; i < m_next.count; ++i) m_next.candidates[i].cost -= best.cost;
        if (!isStart && best.surprise) {
            const double noise = std::clamp(*best.surprise, 0., 4 * m_noise);
            m_noise = std::clamp(m_noise + kNoisePart * (noise - m_noise), usual_noise, kMaxNoise);
        }
        std::swap(m_last, m_next);
        m_isExpected = false;
        m_driven = 0;
    }
    return ret;
}

std::optional<MapMatcher::Match> MapMatcher::goOn(const Position &position, const NearbyStreets &streets) {
    Candidate &place = *m_best;
    /* nobody should decide anything because of this one */
    if (m_routeProbability) m_routeProbability = std::clamp(*m_routeProbability, 0.1, 0.9);
    const NearbyStreets::Street &street = streets[place.way->street];
    const std::span<const Point2i> points = streets.points(street);
    const std::span<const double> distances = streets.distances(street);
    const double step = m_speed > 0 ? m_step * std::min(position.speed / m_speed, 1.) : 0;
    place.along = std::clamp(place.along + place.way->direction * step, 0., street.length);
    const auto end =
        std::clamp(std::ranges::upper_bound(distances, place.along), distances.begin() + 1, distances.end() - 1);
    place.segment = static_cast<int>(end - distances.begin()) - 1;
    const Point2i a = points[place.segment], b = points[place.segment + 1];
    place.begin = a;
    place.end = b;
    place.behind = place.along - distances[place.segment];
    const double length = distances[place.segment + 1] - distances[place.segment];
    const double part = length > 0 ? (place.along - distances[place.segment]) / length : 0;
    place.point = {
        a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
        a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
    return Match{
        .street = place.way->street,
        .direction = place.way->direction,
        .segment = place.segment,
        .point = place.point,
        .confidence = 0};
}
