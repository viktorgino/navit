#include "core/tracking.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <iterator>
#include <numbers>
#include <utility>

#include "core/geometry.h"
#include "core/logging.h"
#include "core/region_package.h"
#include "core/router.h"
#include "core/tunnel_drive.h"

#include "core/attribute_type.h"
#include "core/street_flags.h"
#include "config.h"
#include "core/item_type.h"

namespace {

/** Limits for a sure match, see TrackingUpdate::confidence */
constexpr double kSureDistance = 10.0; /**< Meters between the fix and the street */
constexpr int kSureAngle = 30;         /**< Degrees between the direction of the vehicle and the street */
constexpr double kSureSpeed = VehicleFix::min_direction_speed;

/** How far behind its border a package is still used, in meters. A receiver isn't more precise than that, so otherwise
 * the street would change all the time along the border. */
constexpr double kBorderMargin = 30.0;

int angleDiff(int a1, int a2, int full) {
    int ret = (a1 - a2) % full;
    if (ret > full / 2) ret -= full;
    if (ret < -full / 2) ret += full;
    return ret;
}

int angleAbsDiff(int a1, int a2, int full) {
    const int ret = angleDiff(a1, a2, full);
    return ret < 0 ? -ret : ret;
}

bool segmentsConnected(const Point2i prev[2], Point2i a, Point2i b) {
    return prev[0] == a || prev[0] == b || prev[1] == a || prev[1] == b;
}

int closestOnSegmentSq(Point2i a, Point2i b, Point2i to, Point2i &out) {
    const long long vx = static_cast<long long>(b.x) - a.x;
    const long long vy = static_cast<long long>(b.y) - a.y;
    const long long wx = static_cast<long long>(to.x) - a.x;
    const long long wy = static_cast<long long>(to.y) - a.y;
    auto isSmall = [](long long v) { return v >= -32767 && v <= 32767; };
    if (!isSmall(vx) || !isSmall(vy) || !isSmall(wx) || !isSmall(wy)) return INT_MAX;

    const long long part = vx * wx + vy * wy;
    const long long all = vx * vx + vy * vy;
    if (part <= 0)
        out = a;
    else if (part >= all)
        out = b;
    else
        out = {static_cast<int>(a.x + vx * part / all), static_cast<int>(a.y + vy * part / all)};
    return distance_squared(out, to);
}

}  // namespace

Tracking::Tracking(const TrackingConfig &config, QObject *parent) : QObject(parent), m_config(config) {
    m_config.cdfHistSize = std::clamp(m_config.cdfHistSize, 0, TrackingConfig::kMaxCdfHistSize);
}

void Tracking::setConfig(const TrackingConfig &config) {
    if (config.useHistory != m_config.useHistory) {
        /* the streets that are there may not be connected */
        m_linesLoaded = false;
        forgetWay();
    }
    m_config = config;
    m_config.cdfHistSize = std::clamp(m_config.cdfHistSize, 0, TrackingConfig::kMaxCdfHistSize);
    if (m_dirHistCount > m_config.cdfHistSize) {
        m_dirHistCount = 0;
        m_dirHistHead = 0;
    }
}

void Tracking::setMaps(MapCollection maps) {
    m_maps = std::move(maps);
    /* the old streets are used until the next position, they don't need their map */
    m_linesLoaded = false;
    m_activeMaps.clear();
    m_package = nullptr;
}

void Tracking::setProfile(const VehicleProfile *profile) {
    if (profile == m_profile) return;
    m_profile = profile;
    /* a package can have all streets for one vehicle, but not for another one */
    m_linesLoaded = false;
}

void Tracking::setRouter(const Router *router) { m_router = router; }

void Tracking::setProjection(projection pro) {
    if (m_pro != pro) {
        m_pro = pro;
        flush();
    }
}

void Tracking::forgetWay() {
    m_matcher.reset();
    m_matchedTimeSecs = 0;
}

void Tracking::startAgain() {
    forgetWay();
    m_hasLast = false;
}

void Tracking::flush() {
    m_streets.clear();
    startAgain();
    m_linesLoaded = false;
    m_currStreetIndex.reset();
    m_cachedMetaItem.reset();
    m_cachedStreetName.clear();
    m_cachedStreetNameSystematic.clear();
    m_cachedSpeedLimit = -1;
    m_cachedCountryId = 0;
}

std::span<const Point2i> Tracking::currentStreetCoords() const {
    if (!m_currStreetIndex || *m_currStreetIndex >= m_streets.size()) return {};
    return m_streets.points(m_streets[*m_currStreetIndex]);
}

/** Whether a map is a package that has all streets for the vehicle in its area */
bool Tracking::isForVehicle(const Map &map) const {
    const RegionPackage *package = map.package();
    return package && m_profile && package->routing && package->routing->isFor(*m_profile);
}

bool Tracking::isBest(const Map &map, const GeoCoord &position) const {
    return isForVehicle(map) && map.package()->contains(position);
}

/**
 * The package for a position, which stays the same one until the vehicle has really left its area
 *
 * @return `nullptr` if there is none, or if there is only one map to choose from
 */
const RegionPackage *Tracking::packageAt(const GeoCoord &position) const {
    if (m_activeMaps.size() < 2) return nullptr;
    const auto isStillGood = [&](const Map &map) {
        return map.package() == m_package && isForVehicle(map) && m_package->distanceTo(position) <= kBorderMargin;
    };
    if (m_package && std::ranges::any_of(m_activeMaps, isStillGood)) return m_package;
    const auto found = std::ranges::find_if(m_activeMaps, [&](const Map &map) { return isBest(map, position); });
    return found == m_activeMaps.end() ? nullptr : found->package();
}

/** Whether other streets are needed: the vehicle has left the area of the last ones, or they may be from the wrong map
 */
bool Tracking::isOutdated(Point2i center) const {
    if (!m_linesLoaded || map_distance(m_pro, m_lastUpdated, center) > 500.0) return true;
#ifdef USE_ROUTING
    if (m_router && m_router->result()->number != m_routeNumber) return true;
#endif
    /* the user can switch a map on or off at any time */
    const auto isActive = [](const Map &map) { return map.isActive(MapUse::Streets); };
    if (std::ranges::count_if(m_maps.all(), isActive) != std::ssize(m_activeMaps) ||
        !std::ranges::all_of(m_activeMaps, isActive))
        return true;
    /* A package still has streets near its border then, but maybe not the one that the vehicle is on */
    return packageAt(to_geo(m_pro, center)) != m_package;
}

/**
 * The groups of maps that can have the streets around a position, beginning with the best one
 *
 * A street of the route can only be recognized in the maps of the route. Without a route a package is used in its area,
 * because it has everything there. The one for cars has almost no paths, so it isn't the best one for a bicycle.
 */
std::vector<std::vector<Map>> Tracking::streetSources(const GeoCoord &position) const {
    std::vector<std::vector<Map>> ret = m_maps.streetSources();
    if (ret.size() > 1) {
        std::stable_partition(ret.begin(), ret.end(), [&](const std::vector<Map> &maps) {
            return !maps.empty() && isBest(maps.front(), position);
        });
        std::stable_partition(ret.begin(), ret.end(), [&](const std::vector<Map> &maps) {
            return m_package && !maps.empty() && maps.front().package() == m_package;
        });
    }
#ifdef USE_ROUTING
    if (m_router && ret.size() > 1) {
        const std::shared_ptr<const RouteResult> route = m_router->result();
        std::vector<Map> maps;
        for (const Map &map : route->maps) {
            /* it can be one that was replaced, or switched off */
            if (Map streets = map.forUse(MapUse::Streets); streets && m_maps.contains(streets.id()))
                maps.push_back(std::move(streets));
        }
        if (!route->segments.empty() && !maps.empty()) ret.insert(ret.begin(), std::move(maps));
    }
#endif
    return ret;
}

void Tracking::reloadLines(Point2i center) {
    m_streets.clear();
    m_currStreetIndex.reset();
    m_linesLoaded = true;
    m_lastUpdated = center;
    m_activeMaps = m_maps.maps(MapUse::Streets);
    const GeoCoord position = to_geo(m_pro, center);
    m_package = packageAt(position);
#ifdef USE_ROUTING
    m_routeNumber = m_router ? m_router->result()->number : 0;
#endif

    /* the next ones are for places where the best one has nothing, for example beyond the border of a package */
    for (const std::vector<Map> &maps : streetSources(position)) {
        readStreets(maps, center);
        if (!m_streets.empty()) break;
    }
    if (!m_config.useHistory) return;
    m_streets.connect(m_pro, m_profile);
    m_matcher.updateStreets(m_streets);
}

void Tracking::readStreets(const std::vector<Map> &maps, Point2i center) {
    if (maps.empty()) return;

    constexpr int kSearchRadius = 1000;
    const CoordRect area{
        center.x - kSearchRadius, center.y - kSearchRadius, center.x + kSearchRadius, center.y + kSearchRadius};

    MapCursor cursor(maps, {.area = area, .pro = m_pro, .order = 18});
    while (MapItem *item = cursor.next()) {
        const ItemType type = item->type();
        if (type == type_street_turn_restriction_no || type == type_street_turn_restriction_only) {
            m_streets.addTurnRestriction(item->coords(), type == type_street_turn_restriction_only);
            continue;
        }
        const std::optional<int> defaultFlags = type.defaultFlags();
        if (!defaultFlags) continue;

        int flags = *defaultFlags;
        if (const std::optional<int> explicitFlags = item->number(attr_flags)) flags = *explicitFlags;

        int maxspeed = -1;
        if (flags & AF_SPEED_LIMIT) {
            if (const std::optional<int> ms = item->number(attr_maxspeed)) maxspeed = *ms;
        }

        /* the coordinates are only valid until something else is read */
        m_streets.add(item->ref(), flags, maxspeed, item->coordsInArea());
    }
}

void Tracking::refreshStreetMetadata(const std::optional<ItemRef> &ref) {
    if (ref == m_cachedMetaItem) return;
    m_cachedMetaItem = ref;
    m_cachedStreetName.clear();
    m_cachedStreetNameSystematic.clear();
    m_cachedSpeedLimit = -1;
    m_cachedCountryId = 0;

    if (!ref) return;
    SingleItem item(m_maps.all(), *ref, m_pro);
    if (!item) return;
    m_cachedStreetName = item->text(attr_street_name);
    m_cachedStreetNameSystematic = item->text(attr_street_name_systematic);
    m_cachedSpeedLimit = item->number(attr_maxspeed).value_or(m_cachedSpeedLimit);
    m_cachedCountryId = item->number(attr_country_id).value_or(m_cachedCountryId);
}

int Tracking::angleDelta(int vehicleAngle, int streetAngle, int streetFlags) const {
    int full = 180;
    int ret = 360;
    bool fwd = false;
    bool rev = false;
    if (m_profile) {
        fwd = m_profile->allows(streetFlags, true);
        rev = m_profile->allows(streetFlags, false);
    }
    if (fwd || rev) {
        if (!fwd || !rev) {
            full = 360;
            if (rev) streetAngle = (streetAngle + 180) % 360;
        }
        ret = angleAbsDiff(vehicleAngle, streetAngle, full);
    }
    return ret * ret;
}

int Tracking::scoreSegment(const NearbyStreets::Street &street, int segIdx, Point2i &closestOut, int bestScore) const {
    const Point2i c1 = m_streets.points(street)[segIdx];
    const Point2i c2 = m_streets.points(street)[segIdx + 1];
    int value = closestOnSegmentSq(c1, c2, m_currIn, closestOut);
    if (value >= bestScore) return value;

    const int segAngle = m_streets.angles(street)[segIdx];
    value += (angleDelta(m_currAngle, segAngle, street.flags) * m_config.anglePref) >> 4;
    if (value >= bestScore) return value;

    if (m_config.connectedPref && !segmentsConnected(m_lastSeg, c1, c2)) value += m_config.connectedPref;
    if (m_config.nostopPref && closestOut == m_lastOut) value += m_config.nostopPref;
    if (value >= bestScore) return value;

#ifdef USE_ROUTING
    if (m_config.routePref && m_router && !m_router->contains(street.ref)) value += m_config.routePref;
#endif
    if (m_config.overspeedPercentPref && m_config.overspeedPref && m_profile) {
        if (const RoadProfile *rp = m_profile->road(street.ref.type)) {
            if (m_current.speed > rp->speed * m_config.overspeedPercentPref / 100.0) value += m_config.overspeedPref;
        }
    }
    if (static_cast<bool>(street.flags & AF_UNDERGROUND) != m_noGps) value += 200;
    return value;
}

double Tracking::smoothDirection(double rawDirection, double speed) {
    if (m_config.cdfHistSize <= 0) return rawDirection;
    // Only push into the bounded circular history when moving
    if (speed > 0.5) {
        m_dirHist[m_dirHistHead] = rawDirection;
        m_dirHistHead = (m_dirHistHead + 1) % m_config.cdfHistSize;
        if (m_dirHistCount < m_config.cdfHistSize) ++m_dirHistCount;
    }
    if (m_dirHistCount == 0) return rawDirection;

    // Circular mean over bounded history (handles 359° / 1° wraparound cleanly)
    double sinSum = 0.0;
    double cosSum = 0.0;
    for (int i = 0; i < m_dirHistCount; ++i) {
        const double rad = m_dirHist[i] * std::numbers::pi / 180.0;
        sinSum += std::sin(rad);
        cosSum += std::cos(rad);
    }
    if (std::hypot(sinSum, cosSum) < 1e-6) return rawDirection;
    double deg = std::atan2(sinSum, cosSum) * 180.0 / std::numbers::pi;
    if (deg < 0.0) deg += 360.0;
    return deg;
}

void Tracking::update(const VehicleFix &fix) {
    m_current.rawFix = fix;

    if (!m_profile) return;

    if (!fix.valid) {
        m_current.validity = TrackingValidity::Invalid;
        emit updated(m_current);
        return;
    }

    m_noGps = fix.fixType <= 0;

    double speed = fix.speed;
    double direction = smoothDirection(fix.direction, speed);

    const std::optional<Point2i> projected = from_geo(m_pro, fix.coord);
    if (!projected) {
        m_current.validity = TrackingValidity::Invalid;
        emit updated(m_current);
        return;
    }
    m_currIn = *projected;

    // Static vehicle check (mirrors track.c)
    if (m_hasLast && !m_current.estimated && speed < m_profile->static_speed &&
        map_distance(m_pro, m_lastIn, m_currIn) < m_profile->static_distance) {
        m_current.validity = TrackingValidity::Static;
        m_current.speed = 0.0;
        emit updated(m_current);
        return;
    }

    if (fix.lag > 0) {
        double espeed = speed;
        double edirection = direction;
        if (fix.timestampSecs > 0 && m_lastTimeSecs > 0 && (fix.timestampSecs - m_lastTimeSecs) == 1) {
            espeed = speed + (speed - m_current.speed) * fix.lag / 10.0;
            edirection =
                direction +
                angleDiff(static_cast<int>(direction), static_cast<int>(m_current.direction), 360) * fix.lag / 10.0;
        }
        m_currIn = point_in_direction(m_currIn, espeed * fix.lag / 36.0, edirection);
        m_lastTimeSecs = fix.timestampSecs;
    }

    m_current.pro = m_pro;
    m_current.validity = TrackingValidity::Valid;
    m_current.estimated = false;
    m_currAngle = static_cast<int>(direction);
    m_current.direction = direction;
    m_current.speed = speed;
    m_hasLast = true;
    m_lastIn = m_currIn;
    m_lastOut = m_currOut;
    m_lastSeg[0] = m_currSeg[0];
    m_lastSeg[1] = m_currSeg[1];

    if (isOutdated(m_currIn)) reloadLines(m_currIn);

    const std::optional<MapMatcher::Match> match = m_config.useHistory ? matchHistory(fix) : matchPosition();
    if (!match) {
        m_currStreetIndex.reset();
        m_currOut = m_currIn;
        m_current.matchedItem.reset();
        m_current.streetFlags = 0;
        m_current.streetDirection = 0;
        m_current.segmentIndex = 0;
        m_current.offRouteDistance = 0.0;
        m_current.confidence = 0.0;
        m_current.routeProbability = routeProbability();
        m_current.inTunnel = false;
        refreshStreetMetadata(std::nullopt);
    }
    else {
        const NearbyStreets::Street &st = m_streets[match->street];
        const std::span<const Point2i> points = m_streets.points(st);
        m_currStreetIndex = match->street;
        m_currSeg[0] = points[match->segment];
        m_currSeg[1] = points[match->segment + 1];
        m_currOut = match->point;

        m_current.matchedItem = st.ref;
        m_current.streetFlags = st.flags;
        m_current.streetDirection = match->direction;
        m_current.segmentIndex = match->segment;
        m_current.matchedDirection = m_streets.angles(st)[match->segment];
        m_current.offRouteDistance = map_distance(m_pro, m_currIn, m_currOut);
        m_current.confidence = match->confidence;
        m_current.routeProbability = routeProbability();
        m_current.inTunnel = (st.flags & AF_UNDERGROUND) != 0;
        /* the way up to now tells where the vehicle drives to, also if the receiver doesn't */
        if (!fix.hasDirection && m_config.useHistory)
            m_current.direction = std::fmod(m_current.matchedDirection + (match->direction < 0 ? 180 : 0), 360);

        refreshStreetMetadata(st.ref);
    }
    finishUpdate();
}

std::optional<MapMatcher::Match> Tracking::matchPosition() const {
    int minScore = INT_MAX / 2;
    MapMatcher::Match best;
    for (std::uint32_t s = 0; s < m_streets.size(); ++s) {
        const NearbyStreets::Street &street = m_streets[s];
        const int segCount = static_cast<int>(street.pointCount) - 1;
        for (int i = 0; i < segCount; ++i) {
            Point2i point{};
            const int value = scoreSegment(street, i, point, minScore);
            if (value >= minScore) continue;
            minScore = value;
            const int angle = angleAbsDiff(m_currAngle, m_streets.angles(street)[i], 360);
            best = {.street = s, .direction = angle < 70 ? 1 : angle > 110 ? -1 : 0, .segment = i, .point = point};
        }
    }
    if (minScore > m_config.offroadLimitPref) return std::nullopt;

    const NearbyStreets::Street &street = m_streets[best.street];
    const std::span<const Point2i> points = m_streets.points(street);
    const int angle = angleAbsDiff(m_currAngle, m_streets.angles(street)[best.segment], 180);
    const bool isConnected = m_current.matchedItem == street.ref ||
                             segmentsConnected(m_lastSeg, points[best.segment], points[best.segment + 1]);
    const bool isSure = isConnected && !m_noGps && map_distance(m_pro, m_currIn, best.point) <= kSureDistance &&
                        angle <= kSureAngle && m_current.speed >= kSureSpeed;
    best.confidence = isSure ? 1.0 : 0.0;
    return best;
}

std::optional<MapMatcher::Match> Tracking::matchHistory(const VehicleFix &fix) {
    MapMatcher::Position position{
        .point = m_currIn,
        .metersPerUnit = map_distance(m_pro, m_currIn, {m_currIn.x + 1000, m_currIn.y}) / 1000,
        .accuracy = fix.accuracy,
        .speed = m_current.speed,
        .hasSignal = !m_noGps};
    if (fix.hasDirection) {
        position.heading = m_current.direction;
        position.isHeadingOld = m_current.speed < kSureSpeed;
    }
    const qint64 last = std::exchange(m_matchedTimeSecs, fix.timestampSecs);
    if (last && fix.timestampSecs >= last) position.seconds = std::min<double>(fix.timestampSecs - last, 60);
    return m_matcher.update(position, m_streets, [this](const ItemRef &street, int direction) {
#ifdef USE_ROUTING
        return m_router && m_router->leadsAlong(street, direction);
#else
        return false;
#endif
    });
}

std::optional<double> Tracking::routeProbability() const {
#ifdef USE_ROUTING
    if (m_config.useHistory && m_router && !m_router->result()->segments.empty()) return m_matcher.routeProbability();
#endif
    return std::nullopt;
}

/** The position and the street are known, tell what belongs to them */
void Tracking::finishUpdate() {
    m_current.snappedMapCoord = m_currOut;
    m_current.snappedCoord = to_geo(m_pro, m_currOut);
    m_current.streetName = m_cachedStreetName;
    m_current.streetNameSystematic = m_cachedStreetNameSystematic;
    m_current.speedLimit = m_cachedSpeedLimit;
    m_current.countryId = m_cachedCountryId;

    emit updated(m_current);
}

void Tracking::useEstimate(const EstimatedPosition &estimate) {
    const auto convert = [this](Point2i p) {
        return m_pro == projection_mg ? p : convert_projection(p, projection_mg, m_pro);
    };
    const int direction = bearing(estimate.begin, estimate.end);
    m_current.pro = m_pro;
    m_current.validity = TrackingValidity::Valid;
    m_current.estimated = true;
    m_current.matchedItem = estimate.street;
    m_current.streetFlags = estimate.streetFlags;
    m_current.streetDirection = estimate.streetDirection;
    m_current.segmentIndex = 0;
    m_current.direction = direction;
    m_current.matchedDirection = estimate.streetDirection < 0 ? (direction + 180) % 360 : direction;
    m_current.speed = estimate.speed;
    m_current.offRouteDistance = 0;
    m_current.confidence = 0;
    m_current.routeProbability.reset();
    m_current.inTunnel = (estimate.streetFlags & AF_UNDERGROUND) != 0;
    /* the next position is compared with this one */
    m_currStreetIndex.reset();
    m_currSeg[0] = convert(estimate.begin);
    m_currSeg[1] = convert(estimate.end);
    m_currIn = m_currOut = convert(estimate.position);
    m_currAngle = direction;
    m_dirHistCount = m_dirHistHead = 0;
    m_matcher.startAt(estimate.street, estimate.streetDirection, m_currOut);
    refreshStreetMetadata(estimate.street);
    finishUpdate();
}

OnlyWay Tracking::onlyWay(double reach, double rest) const {
    OnlyWay ret;
    const std::optional<ItemRef> &street = m_current.matchedItem;
    if (!m_profile || !street || !m_current.streetDirection || street->type == type_street_service ||
        street->type == type_street_parking_lane)
        return ret;
    const Map map = find_map(m_maps.all(), street->map);
    if (!map) return ret;
    const Point2i position = m_pro == projection_mg
                                 ? m_current.snappedMapCoord
                                 : convert_projection(m_current.snappedMapCoord, m_pro, projection_mg);
    SingleItem item(m_maps.all(), *street, projection_mg);
    if (!item) return ret;
    PointList line;
    std::ranges::copy(item->coords(), std::back_inserter(line));
    if (m_current.streetDirection < 0) std::ranges::reverse(line);
    const std::optional<ClosestPoint> closest = closest_point(line, position);
    if (!closest) return ret;
    line.erase(line.begin(), line.begin() + closest->segment);
    line.front() = closest->point;
    ret.streets.push_back(
        {.item = *street, .direction = m_current.streetDirection, .flags = m_current.streetFlags, .line = line});

    double driven = 0, limit = reach;
    /* there are no tunnels with more streets, but a map can have an error */
    for (int i = 0; i < 1000; i++) {
        const OnlyWay::Street &last = ret.streets.back();
        for (std::size_t p = 1; p < last.line.size(); p++)
            driven += map_distance(projection_mg, last.line[p - 1], last.line[p]);
        if (last.flags & AF_UNDERGROUND) limit = driven + rest;
        if (driven >= limit || last.line.size() < 2) return ret;
        std::optional<OnlyWay::Street> next = nextStreet(map, last);
        if (!next) return ret;
        ret.streets.push_back(std::move(*next));
    }
    return ret;
}

/** @return The street that goes on at the end of another one, nothing if there are several ones to choose from */
std::optional<OnlyWay::Street> Tracking::nextStreet(const Map &map, const OnlyWay::Street &last) const {
    const Point2i end = last.line.back();
    std::optional<OnlyWay::Street> ret;
    MapCursor cursor({map}, {.area = CoordRect{end.x - 1, end.y - 1, end.x + 1, end.y + 1}});
    while (MapItem *item = cursor.next()) {
        const std::optional<int> defaultFlags = item->type().defaultFlags();
        if (!defaultFlags || item->ref() == last.item || !m_profile->road(item->type())) continue;
        const std::span<const Point2i> coords = item->coordsInArea();
        const bool isForward = !coords.empty() && coords.front() == end;
        if (coords.size() < 2 || (!isForward && coords.back() != end)) continue;
        const int flags = item->number(attr_flags).value_or(*defaultFlags);
        if (!m_profile->allows(flags, true) && !m_profile->allows(flags, false)) continue;
        OnlyWay::Street next{.item = item->ref(), .direction = isForward ? 1 : -1, .flags = flags, .line = {}};
        /* the coordinates were only valid until the flags were read */
        std::ranges::copy(item->coords(), std::back_inserter(next.line));
        if (!isForward) std::ranges::reverse(next.line);
        /* the other direction of the same street */
        if (next.line[1] == last.line[last.line.size() - 2]) continue;
        if (ret && next.line == ret->line) continue;
        if (ret) return std::nullopt;
        ret = std::move(next);
    }
    if (ret && !m_profile->allows(ret->flags, ret->direction > 0)) return std::nullopt;
    return ret;
}
