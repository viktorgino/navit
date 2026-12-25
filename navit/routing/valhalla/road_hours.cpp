#include "road_hours.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace {

namespace baldr = valhalla::baldr;
namespace chr = std::chrono;

constexpr std::int64_t day_seconds = 24 * 60 * 60;
constexpr int day_minutes = 24 * 60;

chr::sys_days day_of(std::int64_t local) { return chr::floor<chr::days>(chr::sys_seconds(chr::seconds(local))); }

/** @param week From 1 to 4, or 5 for the last one */
chr::sys_days weekday_in(chr::year_month month, unsigned dow, unsigned week) {
    const chr::weekday day(dow - 1); /* 1 is Sunday */
    if (week >= 5) return chr::sys_days(month / day[chr::last]);
    return chr::sys_days(month / day[week]);
}

/** Month * 100 + day, for the beginning or the end of a season in this year */
unsigned date_in(chr::year year, bool byWeekday, unsigned month, unsigned day, unsigned week, unsigned other) {
    if (!byWeekday || !week || !day || day > 7) return month * 100 + (day ? day : other);
    const chr::year_month_day date(weekday_in(year / chr::month(month), day, week));
    return unsigned(date.month()) * 100 + unsigned(date.day());
}

/** Whether a rule has this day, whatever the time is */
bool has_day(const baldr::TimeDomain &rule, chr::sys_days day) {
    const unsigned dow = chr::weekday(day).c_encoding(); /* 0 is Sunday */
    if (rule.dow() && !(rule.dow() >> dow & 1)) return false;
    const chr::year_month_day date(day);
    const bool byWeekday = rule.type() == baldr::kNthDow;
    /* like "first Sunday", the week of a season is only there together with a day */
    if (byWeekday && rule.begin_week() && !rule.begin_day_dow() &&
        weekday_in(date.year() / date.month(), dow + 1, rule.begin_week()) != day)
        return false;
    if (rule.begin_month() < 1 || rule.begin_month() > 12) return true;
    const unsigned last_month = rule.end_month() >= 1 && rule.end_month() <= 12 ? rule.end_month() : rule.begin_month();
    const unsigned begin =
        date_in(date.year(), byWeekday, rule.begin_month(), rule.begin_day_dow(), rule.begin_week(), 1);
    const unsigned end = date_in(date.year(), byWeekday, last_month, rule.end_day_dow(), rule.end_week(), 31);
    const unsigned now = unsigned(date.month()) * 100 + unsigned(date.day());
    /* the turn of the year can be inside */
    return begin <= end ? now >= begin && now <= end : now >= begin || now <= end;
}

int begin_of(const baldr::TimeDomain &rule) { return rule.begin_hrs() * 60 + rule.begin_mins(); }
int end_of(const baldr::TimeDomain &rule) {
    const int ret = rule.end_hrs() * 60 + rule.end_mins();
    return ret == day_minutes - 1 ? 0 : ret; /* 23:59 is meant to be midnight */
}

}  // namespace

#pragma region RoadClock

RoadClock::RoadClock(std::int64_t departure, std::vector<Offset> offsets)
    : m_departure(departure), m_offsets(std::move(offsets)) {}

std::int64_t RoadClock::local(std::int64_t utc) const {
    const auto next = std::ranges::upper_bound(m_offsets, utc, {}, &Offset::from);
    return utc + (next == m_offsets.begin() ? *next : *(next - 1)).seconds;
}

std::int64_t RoadClock::utc(std::int64_t local) const {
    for (std::size_t i = 0;; i++) {
        const std::int64_t ret = local - m_offsets[i].seconds;
        if (i + 1 < m_offsets.size() && ret >= m_offsets[i + 1].from) continue;
        /* in spring an hour is left out */
        return i ? std::max(ret, m_offsets[i].from) : ret;
    }
}

#pragma endregion

#pragma region RoadHours

/* Not the function of Valhalla: it needs the time zone of each junction, which the data may not have, ends a minute too
 * late, and takes Saturday morning for a part of "Friday 19:00-07:00" only on Friday itself. */
bool holds(const baldr::TimeDomain &rule, std::int64_t local) {
    const chr::sys_days day = day_of(local);
    const auto minute = static_cast<int>((local - day.time_since_epoch().count() * day_seconds) / 60);
    const int begin = begin_of(rule), end = end_of(rule);
    if (!begin && !end) return has_day(rule, day);
    if (begin < end) return minute >= begin && minute < end && has_day(rule, day);
    /* over midnight, it belongs to the day on which it begins */
    return (minute >= begin && has_day(rule, day)) || (minute < end && has_day(rule, day - chr::days(1)));
}

RoadHours::RoadHours(
    const baldr::DirectedEdge &road, const baldr::GraphTile &tile, const baldr::GraphId &id, std::uint32_t mode,
    bool isLocal)
    : m_isLocal(isLocal), m_isPedestrian(road.use() == baldr::Use::kPedestrian || road.use() == baldr::Use::kFootway) {
    if (!(road.access_restriction() & mode)) return;
    for (const baldr::AccessRestriction &rule : tile.GetAccessRestrictions(id.id(), mode)) {
        /* it is only for destinations at all hours then */
        if (rule.type() == baldr::AccessType::kTimedAllowed && m_isPedestrian && isLocal) continue;
        if (rule.type() == baldr::AccessType::kTimedAllowed || rule.type() == baldr::AccessType::kTimedDenied ||
            rule.type() == baldr::AccessType::kDestinationAllowed)
            m_rules.push_back({rule.type(), baldr::TimeDomain(rule.value())});
    }
    if (isEmpty()) return;
    m_minutes.push_back(0);
    for (const Rule &rule : m_rules) {
        for (const int minute : {begin_of(rule.hours), end_of(rule.hours)}) m_minutes.push_back(minute % day_minutes);
    }
    std::ranges::sort(m_minutes);
    m_minutes.erase(std::ranges::unique(m_minutes).begin(), m_minutes.end());
}

RoadAccess RoadHours::at(std::int64_t local) const {
    bool hasOpenHours = false, isOpenNow = false;
    RoadAccess ret = m_isLocal ? RoadAccess::Local : RoadAccess::Open;
    for (const Rule &rule : m_rules) {
        const bool isActive = holds(rule.hours, local);
        if (rule.type == baldr::AccessType::kTimedAllowed) {
            hasOpenHours = true;
            isOpenNow |= isActive;
        }
        else if (!isActive)
            continue;
        else if (rule.type == baldr::AccessType::kTimedDenied)
            return RoadAccess::Closed;
        else if (!m_isLocal)
            ret = RoadAccess::LocalNow;
    }
    if (ret == RoadAccess::LocalNow || !hasOpenHours) return ret;
    if (isOpenNow) return m_isPedestrian ? RoadAccess::Local : RoadAccess::Open;
    /* Who writes only when a road is open means that it is closed otherwise, for example in winter */
    return m_isLocal ? RoadAccess::LocalNow : RoadAccess::Closed;
}

RoadAccess RoadHours::strictest() const {
    const auto has = [this](baldr::AccessType type) { return std::ranges::count(m_rules, type, &Rule::type) > 0; };
    if (has(baldr::AccessType::kTimedDenied)) return RoadAccess::Closed;
    if (has(baldr::AccessType::kTimedAllowed)) return m_isLocal ? RoadAccess::LocalNow : RoadAccess::Closed;
    if (has(baldr::AccessType::kDestinationAllowed) && !m_isLocal) return RoadAccess::LocalNow;
    return m_isLocal ? RoadAccess::Local : RoadAccess::Open;
}

std::optional<std::int64_t> RoadHours::nextChange(std::int64_t local, std::int64_t limit) const {
    const RoadAccess now = at(local);
    for (std::int64_t day = day_of(local).time_since_epoch().count() * day_seconds; day <= limit; day += day_seconds) {
        for (const int minute : m_minutes) {
            const std::int64_t time = day + minute * 60;
            if (time > limit) return std::nullopt;
            if (time > local && at(time) != now) return time;
        }
    }
    return std::nullopt;
}

std::optional<std::int64_t> RoadHours::lastChange(std::int64_t local, std::int64_t limit) const {
    const RoadAccess now = at(local);
    std::int64_t since = local;
    for (std::int64_t day = day_of(local).time_since_epoch().count() * day_seconds; day + day_seconds > limit;
         day -= day_seconds) {
        for (auto minute = m_minutes.rbegin(); minute != m_minutes.rend(); ++minute) {
            const std::int64_t time = day + *minute * 60;
            if (time > local) continue;
            if (at(time) != now) return since;
            if (time < limit) return std::nullopt;
            since = time;
        }
    }
    return std::nullopt;
}

#pragma endregion

#pragma region TripHours

RoadAccess TripHours::during(const RoadHours &road, const Id &id) const {
    RoadAccess ret;
    if (const auto found = late.find(id); found != late.end())
        ret = found->second;
    else if (!clock.isKnown())
        ret = road.strictest();
    else {
        std::int64_t time = clock.local(clock.departure());
        const std::int64_t end = clock.local(last);
        ret = road.at(time);
        while (ret != RoadAccess::Open) {
            const std::optional<std::int64_t> next = road.nextChange(time, end);
            if (!next) break;
            time = *next;
            ret = std::min(ret, road.at(time));
        }
    }
    if (ret == RoadAccess::LocalNow && (through || accepted.contains(id))) return RoadAccess::Open;
    return ret;
}

bool TripHours::isOpened(Id id, bool isBackwards) const {
    if (!reader) return false;
    if (isBackwards) id = reader->GetOpposingEdgeId(id);
    baldr::graph_tile_ptr tile;
    const baldr::DirectedEdge *road = id.is_valid() ? reader->directededge(id, tile) : nullptr;
    if (!road || !(road->access_restriction() & mode)) return false;
    const RoadHours hours = of(*road, *tile, id);
    return !hours.isEmpty() && during(hours, id) == RoadAccess::Open;
}

RoadAccess TripHours::at(const RoadHours &road, std::int64_t utc, std::int64_t tolerance) const {
    if (!clock.isKnown()) return road.strictest();
    RoadAccess ret = road.at(clock.local(utc));
    for (const std::int64_t time : {std::max(utc - tolerance, clock.departure()), utc + tolerance})
        ret = std::max(ret, road.at(clock.local(time)));
    return ret;
}

#pragma endregion
