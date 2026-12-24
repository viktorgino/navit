#include "core/traffic.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>
#include <unordered_map>
#include <utility>

#include <QElapsedTimer>

#include "core/geometry.h"
#include "core/logging.h"
#include "core/router.h"

#include "core/attribute_type.h"
#include "core/street_flags.h"
#include "core/item_type.h"

namespace {

/** How far the line of an event may be away from the street, in meters */
constexpr double kLineTolerance = 25.0;
/** The same for an event that is only a point, its street is less certain anyway */
constexpr double kPointTolerance = 50.0;
/** Distance between the places where a line is compared with the streets, in meters */
constexpr double kSampleDistance = 10.0;
constexpr int kMaxSamples = 2000;
/** Number of samples for which the streets are read from the map at once */
constexpr std::size_t kSamplesPerQuery = 50;
/** Largest difference between the directions of a line and its street in degrees */
constexpr int kMaxAngle = 45;
/** The length that is always enough to match a street, see is_affected() */
constexpr double kSufficientLength = 100.0;

/** A street that can be used by the vehicle */
struct Street {
    ItemRef ref;
    PointList points;
    int flags = 0;
    int usualSpeed = 0;
};

/** A place on the line of an event */
struct Sample {
    Point2i point;
    int heading = 0;
};

int usual_speed(const VehicleProfile &profile, enum item_type type, std::optional<int> speed_limit) {
    const RoadProfile *road = profile.road(type);
    if (!road) return 0;
    const int speed = road->speed > 0 ? road->speed : road->route_weight;
    return speed_limit && *speed_limit > 0 ? std::min(speed, *speed_limit) : speed;
}

/** Get the streets around some points, only the ones that the router uses for the profile */
std::vector<Street> read_streets(
    const std::vector<Map> &maps, const VehicleProfile &profile, std::span<const Sample> samples, double tolerance) {
    std::vector<Street> ret;
    if (samples.empty()) return ret;
    CoordRect area = CoordRect::at(samples.front().point);
    for (const Sample &sample : samples) area.extend(sample.point);
    const int margin =
        static_cast<int>(std::ceil(tolerance * std::max(mercator_scale(area.top), mercator_scale(area.bottom))));
    area = {area.left - margin, area.bottom - margin, area.right + margin, area.top + margin};

    MapCursor cursor(maps, {.area = area, .pro = projection_mg});
    while (MapItem *item = cursor.next()) {
        const ItemType type = item->type();
        if (!profile.road(type)) continue;
        const std::span<const Point2i> points = item->coordsInArea();
        if (points.size() < 2) continue;

        Street street{.ref = item->ref(), .points = PointList(points.begin(), points.end())};
        street.flags = item->number(attr_flags).value_or(type.defaultFlags().value_or(AF_ALL));
        std::optional<int> speed_limit;
        if (street.flags & AF_SPEED_LIMIT) speed_limit = item->number(attr_maxspeed);
        street.usualSpeed = usual_speed(profile, type, speed_limit);
        ret.push_back(std::move(street));
    }
    return ret;
}

struct NearestStreet {
    const Street *street = nullptr;
    int direction = 0;
};

/**
 * @brief Find the closest street that can be used in the direction of a sample
 *
 * This leaves out crossing streets, and the other carriageway of a motorway.
 */
NearestStreet nearest_street(const std::vector<Street> &streets, const VehicleProfile &profile, const Sample &sample) {
    const double tolerance = kLineTolerance * mercator_scale(sample.point.y);
    double best = tolerance * tolerance;
    NearestStreet ret;
    for (const Street &street : streets) {
        for (std::size_t i = 0; i + 1 < street.points.size(); i++) {
            const Point2i from = street.points[i], to = street.points[i + 1];
            if (from == to) continue;
            const std::optional<ClosestPoint> closest =
                closest_point(std::span(street.points).subspan(i, 2), sample.point);
            if (!closest || closest->distance_squared > best) continue;
            if (ret.street && closest->distance_squared == best) continue;

            const int difference = std::abs(bearing(from, to) - sample.heading);
            const int angle = std::min(difference, 360 - difference);
            const int direction = angle <= kMaxAngle ? 1 : angle >= 180 - kMaxAngle ? -1 : 0;
            if (!direction || !profile.allows(street.flags, direction > 0)) continue;
            best = closest->distance_squared;
            ret = {&street, direction};
        }
    }
    return ret;
}

/** Get places with the same distance along a line. None of them is at its ends, because streets meet there. */
std::vector<Sample> make_samples(const PointList &line, double length) {
    const int count = std::clamp(static_cast<int>(std::ceil(length / kSampleDistance)), 1, kMaxSamples);
    const double distance = length / count;
    std::vector<Sample> ret;
    ret.reserve(count);
    double next = distance / 2, passed = 0;
    for (std::size_t i = 0; i + 1 < line.size(); i++) {
        const Point2i from = line[i], to = line[i + 1];
        const double segment = map_distance(projection_mg, from, to);
        if (segment <= 0) continue;
        const int heading = bearing(from, to);
        for (; next <= passed + segment && std::ssize(ret) < count; next += distance) {
            const double part = (next - passed) / segment;
            ret.push_back(
                {{static_cast<int>(std::lround(from.x + part * (static_cast<double>(to.x) - from.x))),
                  static_cast<int>(std::lround(from.y + part * (static_cast<double>(to.y) - from.y)))},
                 heading});
        }
        passed += segment;
    }
    return ret;
}

/**
 * @brief Whether enough of a street is covered by the line of an event
 *
 * The line usually doesn't end exactly at a junction, so that it covers a bit of the next street.
 */
bool is_affected(double covered, double street_length, double line_length) {
    return covered >= kSufficientLength || covered >= street_length / 2 || covered >= line_length / 4;
}

/** The part of a route up to the next waypoint */
struct Leg {
    Point2i from, to;
    double length = 0; /**< In meters */
};

std::vector<Leg> legs_of(const RouteResult &route) {
    std::vector<Leg> ret;
    int last = -1;
    for (const RouteSegment &segment : route.segments) {
        if (segment.coords.empty()) continue;
        const Point2i from = convert_projection(segment.coords.front(), route.pro, projection_mg);
        if (std::exchange(last, segment.legIndex) != segment.legIndex) ret.push_back({from, from});
        ret.back().to = convert_projection(segment.coords.back(), route.pro, projection_mg);
        ret.back().length += segment.length;
    }
    return ret;
}

/** Whether a way over the place of an event isn't much longer than the current route. The router may have to choose
 * between the two. */
bool is_near(const TrafficLocation &location, const std::vector<Leg> &legs) {
    if (location.line.empty()) return true;
    for (const GeoCoord &geo : {location.line.front(), location.line.back()}) {
        const std::optional<Point2i> point = from_geo(projection_mg, geo);
        if (!point) continue;
        const auto distance = [&](Point2i to) { return map_distance(projection_mg, *point, to); };
        for (const Leg &leg : legs) {
            if (distance(leg.from) + distance(leg.to) <= leg.length * 1.2 + 1000) return true;
        }
    }
    return false;
}

/** The highest speed for an event in km/h, 0 if it doesn't change it */
int event_speed(const TrafficEvent &event, int usual_speed) {
    if (event.maxspeed > 0) return event.maxspeed;
    if (event.delaySeconds > 0 || event.closed) return 0;
    switch (event.severity) {
        case TrafficSeverity::Unknown:
        case TrafficSeverity::Minor:
            return 0;
        case TrafficSeverity::Moderate:
            return usual_speed > 0 ? std::max(usual_speed / 2, 1) : 0;
        case TrafficSeverity::Major:
            return 20;
        case TrafficSeverity::Severe:
            return 5;
    }
    return 0;
}

}  // namespace

TrafficService::TrafficService(Router &router, QObject *parent) : QObject(parent), m_router(router) {
    m_expiry_timer.setSingleShot(true);
    connect(&m_expiry_timer, &QTimer::timeout, this, [this] { removeExpired(); });
    m_match_timer.setSingleShot(true);
    connect(&m_match_timer, &QTimer::timeout, this, &TrafficService::continueMatching);
}

TrafficService::~TrafficService() { stopProviders(); }

bool TrafficService::addProvider(std::unique_ptr<NavitTrafficProvider> provider) {
    if (!provider) return false;
    const int source = ++m_last_source;
    const bool started = provider->start([this, source](TrafficUpdate changes) {
        QMetaObject::invokeMethod(
            this, [this, source, changes = std::move(changes)] { update(changes, source); }, Qt::QueuedConnection);
    });
    if (!started) {
        qCWarning(lcTraffic) << "Can't start the provider" << provider->name();
        return false;
    }
    qCInfo(lcTraffic) << "Getting traffic information from" << provider->name();
    m_providers.push_back(std::move(provider));
    return true;
}

void TrafficService::stopProviders() {
    for (const std::unique_ptr<NavitTrafficProvider> &provider : m_providers) provider->stop();
    m_providers.clear();
}

void TrafficService::setMaps(MapCollection maps) {
    m_maps = std::move(maps);
    refresh();
}

void TrafficService::refresh() {
    const std::vector<Leg> legs = legs_of(*m_router.result());
    for (auto &[key, entry] : m_events) {
        entry.outdated = true;
        entry.isNear = is_near(entry.event.location, legs);
    }
    m_waits_for_matches = true;
    continueMatching();
}

/**
 * There can be thousands of events, the core has to do something else in between then
 *
 * The router doesn't wait for that. It gets the ones between the vehicle and its destination as soon as they are known,
 * usually before the first route on new maps is ready. The other ones follow, and the route is calculated again if they
 * change something.
 */
void TrafficService::continueMatching() {
    m_match_timer.stop();
    if (m_waits_for_matches) {
        if (!matchOutdated(true)) return;
        m_waits_for_matches = false;
        applyToRouter();
        const bool isDone = std::ranges::none_of(m_events, [](const auto &item) { return item.second.outdated; });
        if (!isDone) m_match_timer.start(0);
        return;
    }
    if (matchOutdated(false)) applyToRouter();
}

/** @return `false` if there wasn't enough time for all of them, this is continued later then */
bool TrafficService::matchOutdated(bool onlyNear) {
    constexpr int max_time = 10; /* in ms. The last event that is matched can take as long again. */
    QElapsedTimer time;
    time.start();
    for (auto &[key, entry] : m_events) {
        if (!entry.outdated || (onlyNear && !entry.isNear)) continue;
        if (time.hasExpired(max_time)) {
            m_match_timer.start(0);
            return false;
        }
        entry.matches = match(entry.event.location);
        entry.outdated = false;
    }
    return true;
}

void TrafficService::update(const TrafficUpdate &update, int source) {
    bool changed = false;
    for (const QString &id : update.cancelled) changed |= m_events.erase({source, id}) > 0;

    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const TrafficEvent &event : update.events) {
        const Key key{source, event.id};
        if (event.expiry.isValid() && event.expiry <= now) {
            changed |= m_events.erase(key) > 0;
            continue;
        }
        const auto [it, inserted] = m_events.try_emplace(key);
        Entry &entry = it->second;
        if (inserted || entry.event.location != event.location) {
            entry.matches = match(event.location);
            entry.outdated = false;
            if (entry.matches.empty()) qCInfo(lcTraffic) << "There is no street for the event" << event.id;
        }
        entry.event = event;
        changed = true;
    }
    if (!changed) return;

    startExpiryTimer();
    applyToRouter();
    emit eventsChanged();
}

void TrafficService::removeExpired(const QDateTime &now) {
    const std::size_t removed = std::erase_if(m_events, [&now](const auto &item) {
        const QDateTime &expiry = item.second.event.expiry;
        return expiry.isValid() && expiry <= now;
    });
    startExpiryTimer();
    if (!removed) return;

    qCDebug(lcTraffic) << removed << "events have expired";
    applyToRouter();
    emit eventsChanged();
}

std::vector<TrafficEvent> TrafficService::events() const {
    std::vector<TrafficEvent> ret;
    ret.reserve(m_events.size());
    for (const auto &[key, entry] : m_events) ret.push_back(entry.event);
    return ret;
}

void TrafficService::startExpiryTimer() {
    using namespace std::chrono_literals;

    QDateTime next;
    for (const auto &[key, entry] : m_events) {
        const QDateTime &expiry = entry.event.expiry;
        if (expiry.isValid() && (!next.isValid() || expiry < next)) next = expiry;
    }
    if (!next.isValid()) {
        m_expiry_timer.stop();
        return;
    }
    /* look at the clock again after a while, because it can be changed. A timer may also be slightly too early. */
    const std::chrono::milliseconds remaining(QDateTime::currentDateTimeUtc().msecsTo(next) + 1);
    m_expiry_timer.start(std::clamp<std::chrono::milliseconds>(remaining, 1ms, 10min));
}

std::vector<TrafficService::Match> TrafficService::match(const TrafficLocation &location) const {
    using Direction = TrafficLocation::Direction;

    const VehicleProfile *profile = m_router.profile();
    if (!profile) return {};
    std::vector<Match> ret;

    if (location.street && m_maps.contains(location.street->map)) {
        const int speed = usual_speed(*profile, location.street->type, std::nullopt);
        if (location.direction != Direction::Backward) ret.push_back({*location.street, 1, 1.0, speed});
        if (location.direction != Direction::Forward) ret.push_back({*location.street, -1, 1.0, speed});
        return ret;
    }
    /* The same event for each of them, because the next route can be on any. It only knows its own streets. */
    for (const std::vector<Map> &maps : m_maps.streetSources()) {
        if (!maps.empty()) std::ranges::move(match(location, maps), std::back_inserter(ret));
    }
    return ret;
}

/** Find the streets of an event that has no street of its own */
std::vector<TrafficService::Match> TrafficService::match(
    const TrafficLocation &location, const std::vector<Map> &maps) const {
    using Direction = TrafficLocation::Direction;

    std::vector<Match> ret;
    PointList line;
    for (const GeoCoord &geo : location.line) {
        const std::optional<Point2i> point = from_geo(projection_mg, geo);
        if (point && (line.empty() || line.back() != *point)) line.push_back(*point);
    }
    if (line.empty()) return {};
    if (line.size() == 1) return matchPoint(line.front(), maps);

    if (location.direction != Direction::Backward) ret = matchLine(line, maps);
    if (location.direction != Direction::Forward) {
        std::ranges::reverse(line);
        std::ranges::move(matchLine(line, maps), std::back_inserter(ret));
    }
    return ret;
}

std::vector<TrafficService::Match> TrafficService::matchPoint(Point2i point, const std::vector<Map> &maps) const {
    const VehicleProfile &profile = *m_router.profile();
    const Sample sample{point};
    const double tolerance = kPointTolerance * mercator_scale(point.y);
    double best = tolerance * tolerance;
    const std::vector<Street> streets = read_streets(maps, profile, std::span(&sample, 1), kPointTolerance);
    const Street *nearest = nullptr;
    for (const Street &street : streets) {
        if (!profile.allows(street.flags, true) && !profile.allows(street.flags, false)) continue;
        const std::optional<ClosestPoint> closest = closest_point(street.points, point);
        if (!closest || closest->distance_squared > best || (nearest && closest->distance_squared == best)) continue;
        best = closest->distance_squared;
        nearest = &street;
    }
    if (!nearest) return {};
    return {{nearest->ref, 1, 1.0, nearest->usualSpeed}, {nearest->ref, -1, 1.0, nearest->usualSpeed}};
}

/** Find the streets that are affected if the traffic moves along a line */
std::vector<TrafficService::Match> TrafficService::matchLine(
    const PointList &line, const std::vector<Map> &maps) const {
    struct Covered {
        Match match;
        double street_length = 0;
        double length = 0;
    };

    const VehicleProfile &profile = *m_router.profile();
    const double line_length = polyline_length(projection_mg, line);
    const std::vector<Sample> samples = make_samples(line, line_length);
    if (samples.empty()) return {};
    const double distance = line_length / static_cast<double>(samples.size());

    std::vector<Covered> covered; /* in the order of the line */
    std::unordered_map<ItemRef, std::vector<std::size_t>, ItemRefHash> known;
    for (std::size_t begin = 0; begin < samples.size(); begin += kSamplesPerQuery) {
        const std::span<const Sample> part =
            std::span(samples).subspan(begin, std::min(kSamplesPerQuery, samples.size() - begin));
        const std::vector<Street> streets = read_streets(maps, profile, part, kLineTolerance);
        for (const Sample &sample : part) {
            const NearestStreet nearest = nearest_street(streets, profile, sample);
            if (!nearest.street) continue;
            std::vector<std::size_t> &indexes = known[nearest.street->ref];
            auto it = std::ranges::find_if(
                indexes, [&](std::size_t index) { return covered[index].match.direction == nearest.direction; });
            if (it == indexes.end()) {
                covered.push_back(
                    {{nearest.street->ref, nearest.direction, 0, nearest.street->usualSpeed},
                     polyline_length(projection_mg, nearest.street->points)});
                it = indexes.insert(indexes.end(), covered.size() - 1);
            }
            covered[*it].length += distance;
        }
    }

    std::erase_if(covered, [&](const Covered &c) { return !is_affected(c.length, c.street_length, line_length); });
    double total = 0;
    for (const Covered &c : covered) total += c.length;
    std::vector<Match> ret;
    ret.reserve(covered.size());
    for (Covered &c : covered) {
        c.match.share = c.length / total;
        ret.push_back(c.match);
    }
    return ret;
}

/**
 * @brief Tell the router about the streets of all events, it calculates the route again if something has changed
 *
 * If there are several events for a street the lowest speed and the longest delay are used. They are often about the
 * same traffic jam.
 */
void TrafficService::applyToRouter() {
    if (m_waits_for_matches) return; /* the ones on the way are still missing, it is done after them */
    std::vector<RouteTrafficPenalty> penalties;
    std::unordered_map<ItemRef, std::pair<int, int>, ItemRefHash> known; /* index + 1 for each direction */
    for (const auto &[key, entry] : m_events) {
        for (const Match &match : entry.matches) {
            const int speed = event_speed(entry.event, match.usualSpeed);
            const int delay = static_cast<int>(std::lround(std::max(entry.event.delaySeconds, 0) * 10.0 * match.share));
            if (!speed && !delay && !entry.event.closed) continue;

            auto &[forward, reverse] = known[match.street];
            int &index = match.direction > 0 ? forward : reverse;
            if (!index) {
                penalties.push_back({.item = match.street, .direction = match.direction});
                index = static_cast<int>(penalties.size());
            }
            RouteTrafficPenalty &penalty = penalties[index - 1];
            penalty.delay = std::max(penalty.delay, delay);
            if (speed && (!penalty.maxspeed || speed < penalty.maxspeed)) penalty.maxspeed = speed;
            penalty.closed |= entry.event.closed;
        }
    }
    qCDebug(lcTraffic) << m_events.size() << "events affect" << penalties.size() << "streets";
    m_router.setTrafficPenalties(std::move(penalties));
}
