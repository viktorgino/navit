#include "core/alert_watcher.h"

#include <iterator>
#include <utility>
#include <vector>

#include <QDateTime>

#include "core/alert_places.h"
#include "core/camera_rules.h"
#include "core/geometry.h"
#include "core/region_package.h"
#include "core/tracking.h"

namespace {

/** The hours of schools are only looked at when something is looked for, so that has to happen now and then */
constexpr DriverAlerts::Time clock_time{60000};

/** The street from the position on, nothing if it isn't certain into which direction the vehicle drives */
std::optional<OnlyWay::Street> street_ahead(const TrackingUpdate &position, std::span<const Point2i> street) {
    if (!position.matchedItem || !position.streetDirection || street.size() < 2) return std::nullopt;
    const std::optional<ClosestPoint> closest = closest_point(street, position.snappedMapCoord);
    if (!closest) return std::nullopt;
    OnlyWay::Street ret{
        .item = *position.matchedItem,
        .direction = position.streetDirection,
        .flags = position.streetFlags,
        .line = {},
        .limit = position.speedLimit};
    ret.line.push_back(closest->point);
    if (position.streetDirection > 0)
        std::ranges::copy(street.subspan(closest->segment + 1), std::back_inserter(ret.line));
    else
        std::ranges::reverse_copy(street.first(closest->segment + 1), std::back_inserter(ret.line));
    if (position.pro != projection_mg) {
        for (Point2i &p : ret.line) p = convert_projection(p, position.pro, projection_mg);
    }
    return ret;
}

/** The time at a place, if there is a package that knows it */
PlaceClock clock_at(const MapCollection &maps, const GeoCoord &place, qint64 time) {
    for (const Map &map : maps.maps(MapUse::Display)) {
        const RegionPackage *package = map.package();
        if (package && !package->timezone.isEmpty() && package->contains(place))
            return {package->timezone, package->build, QDateTime::fromSecsSinceEpoch(time)};
    }
    return {};
}

}  // namespace

AlertWatcher::AlertWatcher() { m_pool.setMaxThreadCount(1); }

AlertWatcher::~AlertWatcher() { stop(); }

void AlertWatcher::stop() {
    cancel();
    m_pool.waitForDone();
}

/** @brief The last question doesn't matter any more, there won't be an answer to it */
void AlertWatcher::cancel() {
    std::lock_guard lock(m_mutex);
    if (m_canceled) *m_canceled = true;
    m_canceled.reset();
    m_answer.reset();
    m_isBusy = false;
}

void AlertWatcher::setMaps(const MapCollection &maps) {
    cancel();
    m_maps = maps;
    m_isOutdated = true;
}

void AlertWatcher::setSettings(const AlertSettings &settings) {
    if (settings == m_alerts.settings()) return;
    cancel();
    m_alerts.setSettings(settings);
    m_isOutdated = true;
}

void AlertWatcher::ask(Question question) {
    m_isBusy = true;
    m_canceled = std::make_shared<std::atomic<bool>>(false);
    m_pool.start([this, question = std::move(question), canceled = m_canceled] {
        if (*canceled) return;
        Answer answer = find(question, *canceled);
        std::lock_guard lock(m_mutex);
        if (!*canceled) m_answer = std::move(answer);
    });
}

AlertWatcher::Answer AlertWatcher::find(const Question &question, const std::atomic<bool> &canceled) {
    Answer ret;
    if (question.route)
        ret.way = alert_way(*question.route, question.progress, reach);
    else if (question.street)
        ret.way = alert_way(question.maps, *question.profile, *question.street, reach, &canceled);
    ret.way.places = find_alert_places(ret.way, question.maps, *question.profile, question.settings, &canceled);
    if (question.settings.schools) ret.clock = clock_at(question.maps, question.place, question.time);
    return ret;
}

std::optional<DriverAlert> AlertWatcher::update(
    const TrackingUpdate &position, const std::shared_ptr<const RouteResult> &route, const RouteProgress &progress,
    std::span<const Point2i> street, const VehicleProfile *profile, DriverAlerts::Time now) {
    const AlertSettings &settings = m_alerts.settings();
    const bool isWanted = settings.levelCrossings || settings.sharpBends || settings.speedCameras || settings.schools;
    if (!profile || !isWanted) return std::nullopt;
    if (profile != m_profile) {
        cancel();
        m_profile = profile;
        m_isOutdated = true;
    }
    {
        std::lock_guard lock(m_mutex);
        if (m_answer) {
            m_alerts.setWay(std::move(m_answer->way));
            m_clock = std::move(m_answer->clock);
            m_answer.reset();
            m_isBusy = false;
            m_isOutdated = false;
        }
    }

    const uint64_t number = route ? route->number : 0;
    const bool isCurrent = !m_isOutdated && m_alerts.way().route == number;
    const std::optional<DriverAlert> ret = m_alerts.update(
        {.point = position.pro == projection_mg
                      ? position.snappedMapCoord
                      : convert_projection(position.snappedMapCoord, position.pro, projection_mg),
         .direction = position.matchedDirection + (position.streetDirection < 0 ? 180 : 0),
         .speed = position.speed,
         .confidence = isCurrent ? position.confidence : 0,
         .street = route ? std::nullopt : position.matchedItem,
         .camerasAllowed = cameras_allowed(position.countryId),
         .clock = &m_clock,
         .time = now});

    if (m_isBusy && m_route != number) cancel();
    if (m_isBusy || position.speed < DriverAlerts::min_speed) return ret;
    const std::optional<double> driven = m_alerts.driven();
    const bool isEnough = driven && (!m_alerts.way().goesOn || m_alerts.way().length() - *driven > rest);
    if (isCurrent && isEnough && m_alerts.isOnStreet() && !(settings.schools && now - m_asked > clock_time)) return ret;
    std::optional<OnlyWay::Street> ahead = route ? std::nullopt : street_ahead(position, street);
    if (!route && !ahead) return ret;
    m_route = number;
    m_asked = now;
    ask(
        {.route = route,
         .progress = progress,
         .street = std::move(ahead),
         .maps = m_maps,
         .profile = profile,
         .settings = settings,
         .place = position.snappedCoord,
         .time =
             position.rawFix.timestampSecs > 0 ? position.rawFix.timestampSecs : QDateTime::currentSecsSinceEpoch()});
    return ret;
}
