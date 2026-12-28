#include "core/driver_alerts.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "core/geometry.h"
#include "core/street_flags.h"

namespace {

constexpr double degree = std::numbers::pi / 180;

/* What is a bend, see find_sharp_bends() */
/** In degrees, less isn't sharp at any radius */
constexpr double min_bend = 40;
/** As a part of the radius. Otherwise the bend begins where it begins to turn, and not at a point in the middle. */
constexpr double clearly_tighter = 0.9;
/** In degrees, a point where the line goes on nearly straight on doesn't belong to a bend */
constexpr double min_turn = 3;
/** In meters, points that are further away from each other don't belong to the same bend */
constexpr double max_piece = 45;
/** Fewer points could also be a corner, or a mistake */
constexpr std::size_t min_points = 3;
/** The largest part of a bend that may be at a single point. Otherwise it is a corner that somebody has rounded a bit.
 */
constexpr double max_share = 0.6;
/** In meters before and after a bend. The road has to go into another direction there: where it only leads around a
 * tree or onto a narrow bridge everybody drives straight on. */
constexpr double beside_bend = 30;
/** In meters, around a place where the driver has to turn, and around a roundabout. He is slow there anyway, and the
 * way into it isn't a bend of the road. */
constexpr double turn_margin = 60;

/** In meters. Who was told about a bend knows that the road is winding, he isn't told about the next ones ... */
constexpr double winding = 1000;
/** ... unless they are so much tighter, as a part of the comfortable speed */
constexpr double tighter = 0.7;

/** Places of the same kind that are so close are the same one on another way, in meters */
constexpr double same_place = 60;
/** In meters, for a school the driver only needs one sign. The map can have several points of it. */
constexpr double same_school = 200;
/** In meters. Who was told about a level crossing also sees the next one that is so close. */
constexpr double next_crossing = 150;
/** The one that comes first is more important, unless they are so close. In meters. */
constexpr double same_time = 15;

/** In seconds, nobody could react any more if an alert began so shortly before a place */
constexpr double too_late = 2;

/** In meters, the position and the street can be from before and behind a junction */
constexpr double beside_junction = 50;

/** On weekdays there are children at a school between these hours */
constexpr int school_begins = 7, school_ends = 17;

double angle_between(double a, double b) { return std::abs(std::remainder(a - b, 360)); }

bool is_school_time(const PlaceClock *clock, const OpeningHours &hours) {
    if (!clock || !clock->isKnown()) return false;
    if (hours.isKnown()) return hours.state(*clock, std::chrono::seconds(0)).kind == OpeningState::Kind::Open;
    const QDateTime local = clock->local();
    const int hour = local.time().hour();
    return local.date().dayOfWeek() <= Qt::Friday && hour >= school_begins && hour < school_ends;
}

}  // namespace

bool AlertSettings::isOn(AlertKind kind) const {
    switch (kind) {
        case AlertKind::LevelCrossing:
            return levelCrossings;
        case AlertKind::SharpBend:
            return sharpBends;
        case AlertKind::SpeedCamera:
            return speedCameras;
        case AlertKind::School:
            return schools;
    }
    return false;
}

void AlertSettings::set(AlertKind kind, bool on) {
    switch (kind) {
        case AlertKind::LevelCrossing:
            levelCrossings = on;
            break;
        case AlertKind::SharpBend:
            sharpBends = on;
            break;
        case AlertKind::SpeedCamera:
            speedCameras = on;
            break;
        case AlertKind::School:
            schools = on;
            break;
    }
}

void AlertWay::add(
    std::span<const Point2i> points, ItemType type, int flags, int limit, const std::optional<ItemRef> &item) {
    const double begin = length();
    for (const Point2i &p : points) {
        if (!line.empty() && line.back() == p) continue;
        distances.push_back(line.empty() ? 0 : distances.back() + map_distance(projection_mg, line.back(), p));
        line.push_back(p);
    }
    if (length() > begin) streets.push_back({type, flags, limit, begin, length(), item});
}

const AlertWay::Street *AlertWay::streetAt(double distance) const {
    const auto found = std::ranges::lower_bound(streets, distance, {}, &Street::end);
    if (found != streets.end()) return &*found;
    return streets.empty() ? nullptr : &streets.back();
}

Point2i AlertWay::at(double distance) const {
    if (line.empty()) return {};
    const auto next = std::ranges::lower_bound(distances, distance);
    if (next == distances.begin()) return line.front();
    if (next == distances.end()) return line.back();
    const auto i = static_cast<std::size_t>(next - distances.begin());
    const double part = (distance - distances[i - 1]) / (distances[i] - distances[i - 1]);
    return {
        static_cast<int>(std::lround(std::lerp(line[i - 1].x, line[i].x, part))),
        static_cast<int>(std::lround(std::lerp(line[i - 1].y, line[i].y, part)))};
}

int AlertWay::directionAt(double distance) const {
    if (line.size() < 2) return 0;
    const auto next = std::ranges::lower_bound(distances, distance);
    const std::ptrdiff_t i = std::clamp<std::ptrdiff_t>(next - distances.begin(), 1, std::ssize(line) - 1);
    return bearing(line[i - 1], line[i]);
}

std::optional<AlertWay::Spot> AlertWay::closest(Point2i place, double from, double to) const {
    std::optional<Spot> ret;
    if (line.size() < 2) return ret;
    const double scale = 1 / mercator_scale(place.y);
    double best = INFINITY;
    const auto first = std::ranges::upper_bound(distances, from) - distances.begin();
    for (std::size_t i = std::max<std::ptrdiff_t>(first, 1); i < line.size() && distances[i - 1] <= to; i++) {
        const double x = static_cast<double>(line[i].x) - line[i - 1].x,
                     y = static_cast<double>(line[i].y) - line[i - 1].y,
                     px = static_cast<double>(place.x) - line[i - 1].x,
                     py = static_cast<double>(place.y) - line[i - 1].y;
        const double part = std::clamp((px * x + py * y) / (x * x + y * y), 0., 1.);
        const double beside = std::hypot(px - part * x, py - part * y) * scale;
        if (beside >= best) continue;
        best = beside;
        ret = {
            .distance = std::lerp(distances[i - 1], distances[i], part),
            .beside = beside,
            .point = {
                static_cast<int>(std::lround(line[i - 1].x + part * x)),
                static_cast<int>(std::lround(line[i - 1].y + part * y))}};
    }
    return ret;
}

double comfortable_speed(double radius) { return std::sqrt(DriverAlerts::side_acceleration * radius); }

double braking_lead(double speed, double bend) {
    /* the drivers know their car and the road, only a clear difference is of interest */
    constexpr double min_difference = 25 / 3.6, min_factor = 1.6;
    if (speed < bend + min_difference || speed < bend * min_factor) return 0;
    return speed * DriverAlerts::reaction + (speed * speed - bend * bend) / (2 * DriverAlerts::gentle_braking);
}

std::vector<AlertPlace> find_sharp_bends(const AlertWay &way, double speed) {
    struct Turn {
        std::size_t point;
        double angle; /**< To the right in degrees */
    };
    std::vector<Turn> turns;
    const auto direction = [&](std::size_t i) {
        return std::atan2(
                   static_cast<double>(way.line[i].x) - way.line[i - 1].x,
                   static_cast<double>(way.line[i].y) - way.line[i - 1].y) /
               degree;
    };
    for (std::size_t i = 1; i + 1 < way.line.size(); i++) {
        const double angle = std::remainder(direction(i + 1) - direction(i), 360);
        if (std::abs(angle) >= min_turn) turns.push_back({i, angle});
    }

    std::vector<AlertPlace> ret;
    for (std::size_t first = 0; first < turns.size();) {
        /* all points that turn into the same direction, one shortly after the other */
        std::size_t end = first + 1;
        const bool isRight = turns[first].angle > 0;
        while (end < turns.size() && (turns[end].angle > 0) == isRight &&
               way.distances[turns[end].point] - way.distances[turns[end - 1].point] <= max_piece)
            end++;
        /* The tightest part of them counts, a long road that turns slowly can have a sharp bend at its end */
        double radius = INFINITY;
        std::size_t begin = first, last = first;
        for (std::size_t i = first; i + min_points <= end; i++) {
            double angle = 0, largest = 0;
            for (std::size_t k = i; k < end; k++) {
                angle += std::abs(turns[k].angle);
                largest = std::max(largest, std::abs(turns[k].angle));
                const std::size_t count = k - i + 1;
                if (count < min_points || angle < min_bend) continue;
                /* the bend begins and ends half a piece before its first and behind its last point */
                const double length = (way.distances[turns[k].point] - way.distances[turns[i].point]) *
                                      static_cast<double>(count) / static_cast<double>(count - 1);
                if (largest <= max_share * angle && length / (angle * degree) < radius * clearly_tighter) {
                    radius = length / (angle * degree);
                    begin = i;
                    last = k;
                }
                break;
            }
        }
        const double from = way.distances[turns[begin].point], to = way.distances[turns[last].point];
        const double change = angle_between(
            bearing(way.at(from - beside_bend), way.at(from)), bearing(way.at(to), way.at(to + beside_bend)));
        const AlertWay::Street *street = way.streetAt(from);
        const auto isNear = [&](double distance) { return std::abs(distance - from) <= turn_margin; };
        const bool isRoundabout = std::ranges::any_of(way.streets, [&](const AlertWay::Street &s) {
            return (s.flags & AF_ROUNDABOUT) && s.begin <= from + turn_margin && s.end >= from - turn_margin;
        });
        const double comfortable = comfortable_speed(radius) * 3.6;
        if (comfortable < speed && change >= min_bend * 0.8 && street && !isRoundabout &&
            std::ranges::none_of(way.turns, isNear))
            ret.push_back(
                {.kind = AlertKind::SharpBend,
                 .distance = from,
                 .length = way.distances[turns[end - 1].point] - from,
                 .position = way.line[turns[begin].point],
                 .speed = comfortable,
                 .isLeft = !isRight});
        first = end;
    }
    return ret;
}

void DriverAlerts::setWay(AlertWay way) {
    m_way = std::move(way);
    m_driven.reset();
    /* A way that was looked for in a school zone only has the rest of it, from the vehicle on. It is still the same. */
    for (AlertPlace &place : m_way.places) {
        if (place.kind != AlertKind::School || place.length <= 0 || place.distance > 0) continue;
        const auto told = std::ranges::find_if(m_told, [&](const Told &t) {
            return t.kind == AlertKind::School && map_distance(projection_mg, t.inside, place.position) < same_place;
        });
        if (told != m_told.end()) place.position = told->position;
    }
}

void DriverAlerts::setSaid(uint64_t number) {
    const auto found = std::ranges::find(m_told, number, &Told::number);
    if (found != m_told.end()) found->isSaid = true;
}

bool DriverAlerts::isSaid(uint64_t number) const {
    const auto found = std::ranges::find(m_told, number, &Told::number);
    return found != m_told.end() && found->isSaid;
}

void DriverAlerts::locate(const Position &position) {
    const auto isRight = [&](const std::optional<AlertWay::Spot> &spot) {
        return spot && spot->beside <= max_beside &&
               angle_between(m_way.directionAt(spot->distance + 0.1), position.direction) <= 70;
    };
    if (m_driven) {
        /* the way can come to the same place again later */
        constexpr double back = 50, ahead = 150, seconds = 6;
        const auto spot = m_way.closest(
            position.point, *m_driven - back, *m_driven + std::max(ahead, position.speed / 3.6 * seconds));
        if (isRight(spot)) {
            m_driven = spot->distance;
            return;
        }
    }
    const auto spot = m_way.closest(position.point);
    m_driven = isRight(spot) ? std::optional(spot->distance) : std::nullopt;
}

DriverAlerts::Told *DriverAlerts::findTold(const AlertPlace &place) {
    const auto found = std::ranges::find_if(m_told, [&](const Told &told) {
        return told.kind == place.kind && map_distance(projection_mg, told.position, place.position) < same_place;
    });
    return found == m_told.end() ? nullptr : &*found;
}

/** @brief Whether the driver knows it from another place that is close to it */
bool DriverAlerts::isExpected(const AlertPlace &place) const {
    return std::ranges::any_of(m_told, [&](const Told &told) {
        if (told.kind != place.kind) return false;
        const double distance = map_distance(projection_mg, told.position, place.position);
        switch (place.kind) {
            case AlertKind::LevelCrossing:
                return distance < next_crossing && !place.isOpen;
            case AlertKind::SharpBend:
                return distance < winding && place.speed > told.speed * tighter;
            case AlertKind::School:
                return distance < same_school;
            case AlertKind::SpeedCamera:
                break;
        }
        return false;
    });
}

void DriverAlerts::forget(const Position &position) {
    for (Told &told : m_told) {
        if (map_distance(projection_mg, told.position, position.point) <= away_distance) told.close = position.time;
    }
    std::erase_if(m_told, [&](const Told &told) { return position.time - told.close > away_time; });
}

bool DriverAlerts::isWanted(const AlertPlace &place, const Position &position) const {
    if (!m_settings.isOn(place.kind)) return false;
    if (place.kind == AlertKind::SpeedCamera) return position.camerasAllowed;
    return place.kind != AlertKind::School || is_school_time(position.clock, place.hours);
}

/** @param speed In m/s */
double DriverAlerts::leadFor(const AlertPlace &place, double speed) const {
    if (place.kind == AlertKind::SharpBend) return braking_lead(speed, place.speed / 3.6);
    return std::max(speed * (place.kind == AlertKind::School ? school_lead : lead), min_lead);
}

std::optional<DriverAlert> DriverAlerts::update(const Position &position) {
    forget(position);
    locate(position);
    m_isOnStreet =
        !position.street || !m_driven || std::ranges::any_of(m_way.streets, [&](const AlertWay::Street &street) {
            return (!street.item || street.item == position.street) && street.begin - beside_junction <= *m_driven &&
                   street.end + beside_junction >= *m_driven;
        });
    if (position.speed < min_speed) {
        for (Told &told : m_told) told.isOver = true;
        return std::nullopt;
    }
    if (!m_driven) return std::nullopt;

    const double speed = position.speed / 3.6;
    const AlertPlace *best = nullptr;
    Told *bestTold = nullptr;
    for (const AlertPlace &place : m_way.places) {
        const double left = place.distance - *m_driven;
        const double end = place.kind == AlertKind::School ? left + place.length : left;
        Told *told = findTold(place);
        if (told && left <= 0 && end > 0) {
            told->inside = position.point;
            told->close = position.time;
        }
        if (end <= 0) {
            if (told && end > -same_place) told->isOver = true;
            continue;
        }
        if (told && told->isOver) continue;
        if (!isWanted(place, position)) continue;
        if (told) {
            /* the driver has understood it */
            if (place.kind == AlertKind::SharpBend && position.speed <= place.speed) {
                told->isOver = true;
                continue;
            }
        }
        else if (
            position.confidence < min_confidence || !m_isOnStreet || left > leadFor(place, speed) ||
            end < speed * too_late || isExpected(place)) {
            continue;
        }
        if (best) {
            /* A school is only a sign, and the vehicle can be in its zone for a long time. It never hides anything. */
            const bool isSchool = place.kind == AlertKind::School, isBestSchool = best->kind == AlertKind::School;
            const double before = best->distance - place.distance;
            const bool isFirst = before > same_time || (before > -same_time && place.kind < best->kind);
            if (isSchool != isBestSchool ? isSchool : !isFirst) continue;
        }
        best = &place;
        bestTold = told;
    }
    if (!best) return std::nullopt;
    if (!bestTold)
        bestTold = &m_told.emplace_back(Told{
            .kind = best->kind,
            .position = best->position,
            .speed = best->speed,
            .number = ++m_number,
            .inside = best->position,
            .close = position.time});
    return DriverAlert{
        .kind = best->kind,
        .number = bestTold->number,
        .distance = std::max(static_cast<int>(std::lround(best->distance - *m_driven)), 0),
        .position = best->position,
        .speed = best->speed,
        .isLeft = best->isLeft,
        .isOpen = best->isOpen};
}
