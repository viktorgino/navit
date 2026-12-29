#include "core/package_routing.h"
#include "core/route_lanes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <QTimeZone>

#include "NavitRoutingPlugin.h"
#include "core/geometry.h"
#include "core/known_routes.h"
#include "core/opening_hours.h"
#include "core/region_package.h"
#include "core/shown_text.h"
#include "core/street_flags.h"
#include "core/translations.h"

namespace {

/** How much longer another way can take before the vehicle has to turn around at the start, in seconds. That is hardly
 * possible in traffic, but nobody drives a long way only because he stands in the wrong direction. */
constexpr double kTurnAround = 120;
/** From this angle between the vehicle and a street in degrees it drives along it, like RouteSolver */
constexpr int kStreetAngle = 60;

/** How much faster a route has to be before the driver is asked whether he may use a street that isn't open for
 * everybody now, in tenths of a second and in percent of the usual route */
constexpr int kMinSaved = 1200, kMinSavedPercent = 10;

/** How much faster another route has to be before a new calculation leaves the last one, in tenths of a second and in
 * percent. The first route has the same limits: without this, the rest of one that was used because it is clearly
 * faster would soon save less than that, and the vehicle would be sent back to the larger road. */
constexpr int kClearlySaved = 450, kClearlySavedPercent = 5;
/** How much more expensive all other streets are for the search that finds the last route again, in percent. A route
 * that was only used because it is faster can cost a lot more than the usual one, because it isn't on large roads. The
 * result is compared with the best route, so this needn't be exact. With 50, more of the last routes were missed. */
constexpr int kStayOnLast = 100;

/** Nothing is needed for the next route. It only says that nobody has to wait for a new graph. */
struct NothingKept : RoutingBackend::Kept {
    bool fits(const RouteOptions &, const RouteOptions &) const override { return true; }
};

/** Get the part of a line between two distances in meters from its start, it has at least two points */
PointList part_of(projection pro, const PointList &line, double from, double to) {
    PointList ret;
    const auto add = [&ret](Point2i p) {
        if (ret.empty() || ret.back() != p) ret.push_back(p);
    };
    double length = 0;
    for (std::size_t i = 1; i < line.size(); i++) {
        const Point2i a = line[i - 1], b = line[i];
        const double end = length + map_distance(pro, a, b);
        const auto at = [&](double distance) {
            const double part = end > length ? std::clamp((distance - length) / (end - length), 0., 1.) : 0;
            return Point2i{
                a.x + static_cast<int>(std::lround(part * (b.x - a.x))),
                a.y + static_cast<int>(std::lround(part * (b.y - a.y)))};
        };
        if (end >= from) {
            if (ret.empty()) add(at(from));
            add(at(to));
        }
        if (end >= to) break;
        length = end;
    }
    if (ret.empty()) ret.push_back(line.back());
    if (ret.size() == 1) ret.push_back(ret.front());
    return ret;
}

/** Makes the segments of a route */
class RouteBuilder {
   public:
    RouteBuilder(
        const Map &map, const NavitRoutingData &data, const RouteRequest &request, const PlaceClock &clock,
        RouteResult &route)
        : m_map(map),
          m_data(data),
          m_request(request),
          m_clock(clock),
          m_route(route),
          m_reader(data.streets()->read(std::nullopt)),
          m_item(*m_reader, data.streets()->projection(), request.pro) {}

    /** @return `false` if a street can't be read, or if it was canceled */
    bool add(const std::vector<RoutedStreet> &streets, const std::atomic<bool> *canceled) {
        std::vector<Used> used;
        m_route.segments.reserve(streets.size());
        for (std::size_t i = 0; i < streets.size(); i++) {
            if (canceled && canceled->load(std::memory_order_relaxed)) return false;
            const RoutedStreet &street = streets[i];
            const bool is_only_one = (i == 0 || streets[i - 1].leg != street.leg) &&
                                     (i + 1 == streets.size() || streets[i + 1].leg != street.leg);
            /* the time of a street that is left out belongs to the next one */
            m_time += street.duration;
            m_cost += street.cost;
            if (!addSegment(street, is_only_one)) return false;
            m_time += street.waiting;
            if (m_route.segments.size() > used.size()) {
                used.push_back({street.street, street.begin <= 0, street.end >= 1});
                if (street.hours) m_route.closures.push_back({used.size() - 1, closure(*street.hours)});
                if (!street.sign.isEmpty()) addSign(used.size() - 1, street.sign);
                if (!street.lanes.empty()) addLanes(used.size() - 1, street.lanes);
            }
        }
        if (m_route.segments.empty()) return false;
        std::vector<RouteSegment> &segments = m_route.segments;
        for (std::size_t i = 0; i + 1 < segments.size(); i++) {
            /* a stop can be somewhere on a street */
            if (used[i].toEnd && used[i + 1].fromStart)
                segments[i].branches = branches(segments[i], used[i].street, used[i + 1].street);
        }
        for (std::size_t i = 1; i < segments.size(); i++) {
            if (segments[i - 1].isRoundabout() || !segments[i].isRoundabout()) continue;
            std::size_t end = i;
            while (end < segments.size() && segments[end].isRoundabout()) end++;
            m_route.roundabouts.push_back(wholeRoundabout(i, end, used[end - 1].street));
        }
        return true;
    }

   private:
    /** Where a segment comes from */
    struct Used {
        DirectedStreet street;
        bool fromStart, toEnd; /**< Whether it isn't cut off there */
    };

    const Map &m_map;
    const NavitRoutingData &m_data;
    const RouteRequest &m_request;
    const PlaceClock &m_clock;
    RouteResult &m_route;
    std::unique_ptr<ItemReader> m_reader;
    MapItem m_item;
    /* All of it is rounded together. Most streets are short, so the errors would add up to a percent. */
    double m_length = 0;     /**< Up to the last segment, in meters */
    double m_time = 0;       /**< In seconds */
    double m_cost = 0;       /**< The same */
    int m_assigned_time = 0; /**< RouteSegment::duration of all segments */
    int64_t m_assigned_cost = 0;

    StreetClosure closure(const StreetHours &hours) const {
        StreetClosure ret{.active = hours.active};
        const std::vector<PlaceClock::Offset> &offsets = m_clock.offsets();
        const auto read = [&](const std::optional<qint64> &time, QDateTime &utc, QTime &local) {
            if (!time || offsets.empty()) return;
            const auto next = std::ranges::upper_bound(offsets, *time, {}, &PlaceClock::Offset::from);
            const qint64 seconds = (next == offsets.begin() ? *next : *(next - 1)).seconds;
            utc = QDateTime::fromSecsSinceEpoch(*time, QTimeZone::UTC);
            local = utc.addSecs(seconds).time();
        };
        read(hours.from, ret.from, ret.local_from);
        read(hours.to, ret.to, ret.local_to);
        read(hours.opened, ret.opened, ret.local_opened);
        return ret;
    }

    bool open(const DirectedStreet &street) { return m_reader->find(street.street) && m_item.coords().size() > 1; }

    /** The line of the current street in the direction of the vehicle */
    PointList line(int direction) {
        const std::span<const Point2i> coords = m_item.coords();
        PointList ret(coords.begin(), coords.end());
        if (direction < 0) std::ranges::reverse(ret);
        return ret;
    }

    int flags() { return m_item.number(attr_flags).value_or(m_item.type().defaultFlags().value_or(AF_ALL)); }

    bool addSegment(const RoutedStreet &street, bool is_only_one) {
        if (!open(street.street)) return false;
        const projection pro = m_request.pro;
        PointList coords = line(street.street.direction);
        const double whole = polyline_length(pro, coords), from = street.begin * whole, to = street.end * whole,
                     length = std::max(to - from, 0.);
        if (length < 0.5 && !is_only_one) return true;
        if (street.begin > 0 || street.end < 1) coords = part_of(pro, coords, from, to);

        RouteSegment ret;
        ret.item = m_item.ref();
        ret.coords = std::move(coords);
        ret.length = static_cast<int>(std::lround(m_length + length) - std::lround(m_length));
        m_length += length;
        ret.speedLimit = m_item.number(attr_maxspeed).value_or(-1);
        ret.speed = street.duration > 0 ? std::max(static_cast<int>(std::lround(length / street.duration * 3.6)), 1)
                                        : std::max(ret.speedLimit, 1);
        ret.duration = std::max(static_cast<int>(std::lround((m_time + street.waiting) * 10)) - m_assigned_time, 1);
        m_assigned_time += ret.duration;
        /* so that travel_time() is the duration at the start of the segment, and has the waiting at its end */
        ret.delay = ret.duration - static_cast<int>(static_cast<int64_t>(ret.length) * 36 / ret.speed);
        ret.routeCost = std::max(static_cast<int>(std::llround(m_cost * 10) - m_assigned_cost), 1);
        m_assigned_cost += ret.routeCost;
        ret.flags = flags();
        ret.direction = street.street.direction;
        ret.legIndex = street.leg;
        ret.names = {
            .name = m_item.text(attr_street_name),
            .systematic = m_item.text(attr_street_name_systematic),
            .destination = street.destination};
        if (!m_route.segments.empty()) {
            /* A street has many segments. They share its texts, which would be a sixth of the memory of a long route.
             */
            const StreetNames &last = m_route.segments.back().names;
            for (QString StreetNames::*text :
                 {&StreetNames::name, &StreetNames::systematic, &StreetNames::destination}) {
                if (ret.names.*text == last.*text) ret.names.*text = last.*text;
            }
        }
        m_route.cost += ret.routeCost;
        m_route.segments.push_back(std::move(ret));
        return true;
    }

    void addSign(std::size_t segment, const Signpost &sign) {
        Signpost ret = sign;
        ret.country = m_item.number(attr_country_id).value_or(0);
        /* the pieces of a street have the same one, they share it like the names */
        if (!m_route.signs.empty()) {
            const Signpost &last = m_route.signs.back().sign;
            if (ret == last) ret = last;
        }
        m_route.signs.push_back({segment, std::move(ret)});
    }

    void addLanes(std::size_t segment, const std::vector<LaneArrows> &arrows) {
        RouteLanes ret{.segment = segment, .lanes = {}};
        ret.lanes.reserve(arrows.size());
        for (const LaneArrows lane : arrows) ret.lanes.push_back({.arrows = lane});
        m_route.lanes.push_back(std::move(ret));
    }

    /** Whether the current street is a road for this kind of vehicle, perhaps only in the other direction */
    bool isForVehicle(int flags) {
        const VehicleProfile &profile = m_request.profile;
        return (flags & profile.flags) && profile.road(m_item.type());
    }

    static bool isExit(const RouteBranch &branch) {
        return branch.isDrivable && !branch.isRoundabout && !is_minor_road(branch.type);
    }

    /** The roads for this kind of vehicle that begin where a segment ends */
    std::vector<RouteBranch> branches(
        const RouteSegment &segment, const DirectedStreet &street, const DirectedStreet &next) {
        std::vector<RouteBranch> ret;
        for (const DirectedStreet &other : m_data.streetsAfter(street)) {
            if (other.street == street.street || other.street == next.street || !open(other)) continue;
            const int flags = this->flags();
            const VehicleProfile &profile = m_request.profile;
            if (!isForVehicle(flags)) continue;
            const std::span<const Point2i> coords = m_item.coords();
            ret.push_back(
                {.type = m_item.type(),
                 .bearing = bearing(segment.coords.back(), other.direction > 0 ? coords[1] : coords[coords.size() - 2]),
                 .isOneway = (flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0,
                 .isRoundabout = (flags & AF_ROUNDABOUT) != 0,
                 .isDrivable = profile.allows(flags, other.direction > 0)});
        }
        ret.shrink_to_fit(); /* the route is kept for hours */
        return ret;
    }

    /** @param last The street of the last segment in it */
    RouteRoundabout wholeRoundabout(std::size_t begin, std::size_t end, DirectedStreet last) {
        RouteRoundabout roundabout{.firstSegment = begin, .line = {}};
        PointList &ret = roundabout.line;
        const auto addExit = [&] {
            roundabout.exits.push_back(static_cast<int>(std::lround(polyline_length(m_request.pro, ret))));
        };
        for (std::size_t i = begin; i + 1 < end; i++) {
            const RouteSegment &segment = m_route.segments[i];
            ret.insert(ret.end(), segment.coords.begin(), segment.coords.end());
            if (std::ranges::any_of(segment.branches, isExit)) addExit();
        }
        const Point2i entry = m_route.segments[begin].coords.front();
        const auto add = [&](const DirectedStreet &street) {
            if (!open(street)) return;
            const PointList coords = line(street.direction);
            ret.insert(ret.end(), coords.begin(), coords.end());
        };
        add(last);                       /* the route may end in the middle of it */
        constexpr int max_streets = 100; /* several roundabouts that are connected may never lead back to the entry */
        for (int i = 0; i < max_streets && !ret.empty() && ret.back() != entry; i++) {
            const std::vector<DirectedStreet> streets = m_data.streetsAfter(last);
            std::optional<DirectedStreet> next;
            bool hasExit = false;
            for (const DirectedStreet &street : streets) {
                if (street.street == last.street || !open(street)) continue;
                const int flags = this->flags();
                if (!m_request.profile.allows(flags, street.direction > 0)) continue;
                if (!(flags & AF_ROUNDABOUT))
                    hasExit |= isForVehicle(flags) && !is_minor_road(m_item.type());
                else if (!next)
                    next = street;
            }
            if (hasExit) addExit();
            if (!next) break;
            last = *next;
            add(last);
        }
        return roundabout;
    }
};

/**
 * @brief Whether the vehicle has to turn around for a route
 *
 * @param start The first street of the answer. It has no segment if the vehicle is at its end.
 */
bool is_reverse(const RouteRequest &request, const DirectedStreet &start, const RouteResult &route) {
    const RouteSegment &first = route.segments.front();
    const RoutePosition &vehicle = request.start;
    if (vehicle.street && start.street == ItemId{vehicle.street->id_hi, vehicle.street->id_lo}) {
        if (!vehicle.streetDirection) return false;
        /* or it goes back at the end of a dead end */
        return start.direction != vehicle.streetDirection ||
               (first.item == vehicle.street && first.direction != vehicle.streetDirection);
    }
    /* the street is one of another map */
    if (!vehicle.street && !vehicle.lostStreet) return false;
    if (!vehicle.heading || first.coords[0] == first.coords[1]) return false;
    const int angle = *vehicle.heading - bearing(first.coords[0], first.coords[1]);
    return std::abs(std::remainder(angle, 360)) >= 180 - kStreetAngle;
}

/** What a new calculation has to know about the route that was used until now, see RoutingBackend::Task::last */
class LastRoute {
   public:
    /** @param stops The ones of the new route */
    LastRoute(const RouteResult &route, const std::vector<RouteWaypoint> &stops)
        : m_hasOtherStops(route.waypoints != stops) {
        for (const RouteSegment &segment : route.segments) m_streets[segment.item] |= bit(segment);
    }

    /** Whether a route is the rest of it */
    bool isRest(const RouteResult &route) const {
        return std::ranges::all_of(route.segments, [this](const RouteSegment &segment) { return has(segment); });
    }

    /** @param found The best route without looking at the last one
     * @param back The best one that uses as much as possible of the last one */
    bool shouldStay(const RouteResult &back, const RouteResult &found) const {
        if (back.status != RouteStatus::Done) return false;
        if (back.startReverse && !found.startReverse) return false;
        if (back.activeClosure() && !found.activeClosure()) return false;
        const int longer = back.totalTime - found.totalTime;
        if (isRest(back)) return longer < std::max(kClearlySaved, back.totalTime / 100 * kClearlySavedPercent);
        /* The vehicle has left it, or a street of it is closed now. Only a way back that saves time is useful. The cost
         * tells whether it leads through a gate or something else that nobody wants. */
        int shared = 0;
        for (const RouteSegment &segment : back.segments) shared += has(segment) ? segment.length : 0;
        if (shared < back.totalDistance / 2) return false;
        /* the way to a new stop isn't on the last route, but the driver wants to keep the rest of it */
        const int limit = m_hasOtherStops ? kClearlySaved : 0;
        return longer < limit && back.cost <= found.cost + found.cost / 100 * KnownRoutes::max_longer;
    }

   private:
    const bool m_hasOtherStops;
    std::unordered_map<ItemRef, int, ItemRefHash> m_streets; /**< In which directions it uses them */

    static int bit(const RouteSegment &segment) { return segment.direction < 0 ? 2 : 1; }
    bool has(const RouteSegment &segment) const {
        const auto found = m_streets.find(segment.item);
        return found != m_streets.end() && (found->second & bit(segment));
    }
};

/** Whether nobody can turn around on a street: a motorway, or one of the two sides of a similar road */
bool has_other_side(ItemType type, int flags) {
    return type == type_highway_land || type == type_highway_city ||
           (type == type_street_n_lanes && (flags & (AF_ONEWAY | AF_ONEWAYREV)) != 0);
}

/** Calculates routes between the same places, all of them have the same conditions. Never changes. */
class PackageTrip {
   public:
    /** What the driver has chosen, or what is needed to find another way */
    struct Wishes {
        RoutingQuery::ExtraCosts extra = {};
        std::vector<ItemId> accepted = {}; /**< See RoutingQuery, like the next one */
        bool through = false;
    };
    struct Found {
        RouteResult route;    /**< With the status `NotFound` if there is no route or if it was canceled */
        bool leftOut = false; /**< See RoutingAnswer */
    };

    PackageTrip(Map map, RouteRequest request)
        : m_map(std::move(map)),
          m_request(std::move(request)),
          m_clock(m_map.package()->timezone, m_map.package()->build, m_request.departure) {
        for (const Point2i &point : m_request.points()) m_query.places.push_back(to_geo(m_request.pro, point));
        m_query.clock.departure = m_request.departure.isValid() ? m_request.departure.toSecsSinceEpoch() : 0;
        for (const PlaceClock::Offset &offset : m_clock.offsets())
            m_query.clock.offsets.push_back({offset.from, offset.seconds});
        describeVehicle();
        findStart();
    }

    const RouteRequest &request() const { return m_request; }

    /**
     * @brief For a route that stays on a known one if it isn't much worse, see RouteAlternatives::stayOn()
     *
     * It can also use the streets of it that aren't open for everybody now, because the driver has chosen them.
     */
    Wishes stayOn(const RouteResult &route, int percent) const {
        Wishes ret;
        /* it may be one of other maps */
        const auto isHere = [&](const RouteSegment &segment) {
            return segment.item.map == m_map.routing()->streets()->id();
        };
        for (const RouteSegment &segment : route.segments) {
            if (isHere(segment))
                ret.extra.streets.push_back({.street = {.street = {segment.item.id_hi, segment.item.id_lo}}});
        }
        if (!ret.extra.streets.empty()) ret.extra.others = percent;
        for (const RouteClosure &closure : route.closures) {
            const RouteSegment &segment = route.segments[closure.segment];
            if (closure.closure.active && isHere(segment))
                ret.accepted.push_back({segment.item.id_hi, segment.item.id_lo});
        }
        return ret;
    }

    Found calculate(Wishes wishes, const std::atomic<bool> *canceled) const {
        Found ret;
        ret.route = calculate(std::move(wishes), canceled, ret.leftOut);
        return ret;
    }

   private:
    const Map m_map;
    const RouteRequest m_request;
    const PlaceClock m_clock;
    RoutingQuery m_query;
    bool m_cannotTurn = false;

    RouteResult calculate(Wishes wishes, const std::atomic<bool> *canceled, bool &leftOut) const {
        RouteResult route;
        route.maps = {m_map};
        route.pro = m_request.pro;
        route.startPos = m_request.start.point;
        route.waypoints = m_request.waypoints;
        route.options = m_request.options;
        route.status = RouteStatus::NotFound;
        if (m_request.waypoints.empty()) return route;

        NavitRoutingData &data = *m_map.routing();
        RoutingQuery query = m_query;
        query.extra = std::move(wishes.extra);
        query.accepted = std::move(wishes.accepted);
        query.through = wishes.through;
        const RoutingAnswer answer = data.calculate(query, canceled);
        leftOut = answer.leftOut;
        if (answer.status == RoutingAnswer::Status::Canceled) return route;
        if (answer.status != RoutingAnswer::Status::Done) {
            route.error = answer.error;
            return route;
        }
        const auto fail = [&](const QString &error) {
            route.segments.clear();
            route.roundabouts.clear();
            route.closures.clear();
            route.signs.clear();
            route.lanes.clear();
            route.cost = 0;
            route.startReverse = false;
            route.error = error;
            return std::move(route);
        };
        if (!RouteBuilder(m_map, data, m_request, m_clock, route).add(answer.streets, canceled)) {
            const bool is_canceled = canceled && canceled->load(std::memory_order_relaxed);
            return fail(is_canceled ? QString() : Translations::translate("The route can't be calculated."));
        }
        const DirectedStreet &first = answer.streets.front().street;
        route.startReverse = is_reverse(m_request, first, route);
        /* the motorway leaves the region here, so the data only knows the other side */
        if (route.startReverse && m_cannotTurn)
            return fail(
                Translations::translate("There is no route in this direction, and you can't turn around here."));
        const auto start = std::ranges::find(m_query.starts, first, &RoutingQuery::Start::street);
        if (start != m_query.starts.end()) route.cost += std::llround(start->cost * 10);
        route.finalize();
        route.status = RouteStatus::Done;
        return route;
    }

    void describeVehicle() {
        const VehicleProfile &profile = m_request.profile;
        m_query.profile = m_map.package()->routing->profileFor(profile);
        m_query.avoid = m_request.options.avoid;
        /* a profile that is as fast on all streets is meant to find the shortest way */
        m_query.shortest = std::ranges::all_of(profile.roads, [&](const auto &road) {
            return road.second.route_weight == profile.roads.begin()->second.route_weight;
        });
        /* The other speeds of the profile aren't used: they are low for streets that our own router should avoid */
        for (const auto &[type, road] : profile.roads) {
            if (type != type_ferry) m_query.top_speed = std::max(m_query.top_speed, road.speed);
        }
        const auto meters = [](int centimeters) { return std::max(centimeters, 0) / 100.; };
        const auto tons = [](int kilograms) { return std::max(kilograms, 0) / 1000.; };
        m_query.height = meters(profile.height);
        m_query.width = meters(profile.width);
        m_query.length = meters(profile.length);
        m_query.weight = tons(profile.weight);
        m_query.axle_weight = tons(profile.axle_weight);
    }

    void findStart() {
        const RoutePosition &vehicle = m_request.start;
        const MapDriver &streets = *m_map.routing()->streets();
        if (!vehicle.street || vehicle.street->map != streets.id()) {
            if (vehicle.street || vehicle.lostStreet) m_query.heading = vehicle.heading;
            return;
        }
        const std::unique_ptr<ItemReader> reader = streets.read(std::nullopt);
        const ItemId id{vehicle.street->id_hi, vehicle.street->id_lo};
        const int flags = reader->find(id) ? MapItem(*reader).number(attr_flags).value_or(0) : 0;
        m_cannotTurn = has_other_side(vehicle.street->type, flags);
        for (const int direction : {1, -1}) {
            if (!m_request.profile.allows(flags, direction > 0)) continue;
            const bool turns = vehicle.streetDirection && vehicle.streetDirection != direction;
            m_query.starts.push_back(
                {{id, direction}, turns ? kTurnAround + m_request.profile.turn_around_penalty / 10. : 0});
        }
    }
};

/** Finds other ways to the destination in the same way as RouteAlternatives does on our own maps */
class MorePackageRoutes : public RoutingBackend::MoreRoutes {
   public:
    /** @param isBest There is no better one than `first`, so it needn't be searched for */
    MorePackageRoutes(std::shared_ptr<const PackageTrip> trip, const PackageTrip::Found &found, bool isBest)
        : m_trip(std::move(trip)),
          m_known(m_trip->request().options.avoid, describe(found.route)),
          m_time(found.route.totalTime),
          m_cost(found.route.cost),
          m_isClosed(found.route.activeClosure()),
          m_triesThrough(found.leftOut && !m_isClosed) {
        const RouteResult &first = found.route;
        for (const RouteSegment &segment : first.segments) m_first.insert(segment.item);
        if (isBest) makeExpensive(m_first);
    }

    std::optional<RouteResult> next(const std::atomic<bool> *canceled) override {
        if (std::exchange(m_triesThrough, false)) {
            RouteResult route = m_trip->calculate({.through = true}, canceled).route;
            if (canceled && canceled->load(std::memory_order_relaxed)) return std::nullopt;
            /* the next ones aren't compared with it, nobody knows whether the driver can use it */
            if (isWorthAsking(route)) return route;
        }
        while (m_attempts < KnownRoutes::max_attempts) {
            ++m_attempts;
            RoutingQuery::ExtraCosts extra;
            for (const auto &[street, percent] : m_percents)
                extra.streets.push_back({.street = {.street = {street.id_hi, street.id_lo}}, .percent = percent});
            if (!m_percents.empty()) extra.leaving = static_cast<double>(m_known.leaving()) / 10;
            RouteResult route = m_trip->calculate({.extra = std::move(extra)}, canceled).route;
            if (route.status != RouteStatus::Done) return std::nullopt;
            route.isUsual = m_percents.empty();

            const RouteWay way = describe(route);
            /* whoever has chosen a closed street must be able to change his mind, also if the other way is much longer
             */
            const bool isUseful = m_known.isUseful(way) || (m_isClosed && route.isUsual && !route.activeClosure());
            if (m_percents.empty()) makeExpensive(m_first);
            Streets streets;
            for (const RouteSegment &segment : route.segments) streets.insert(segment.item);
            makeExpensive(streets);
            if (!isUseful) continue;
            m_known.add(way);
            return route;
        }
        return std::nullopt;
    }

   private:
    using Streets = std::unordered_set<ItemRef, ItemRefHash>;

    std::shared_ptr<const PackageTrip> m_trip;
    KnownRoutes m_known;
    Streets m_first;
    std::unordered_map<ItemRef, int, ItemRefHash> m_percents; /**< How much more expensive the streets are now */
    int m_attempts = 0;
    int m_time; /**< Of the first route, like the next one */
    int64_t m_cost;
    bool m_isClosed;     /**< The first route has a street that isn't open for everybody, the driver has chosen it */
    bool m_triesThrough; /**< Look for a way through streets that aren't open for everybody now */

    /** Some drivers have a permit, but the others have to be warned. So it has to save a lot of time. */
    bool isWorthAsking(const RouteResult &route) const {
        const int saved = m_time - route.totalTime;
        return route.status == RouteStatus::Done && route.activeClosure() && route.cost < m_cost &&
               saved >= kMinSaved && saved >= m_time / 100 * kMinSavedPercent;
    }

    static RouteWay describe(const RouteResult &route) {
        const auto join = [](int high, int low) {
            return static_cast<uint64_t>(static_cast<uint32_t>(high)) << 32 | static_cast<uint32_t>(low);
        };
        RouteWay ret{
            .length = route.totalDistance, .time = route.totalTime, .cost = route.cost, .roads = route.roadLengths};
        ret.parts.reserve(route.segments.size());
        for (const RouteSegment &segment : route.segments) {
            /* streets that meet have the same coordinates there */
            const Point2i &end = segment.coords.back();
            ret.parts.push_back(
                {.street = join(segment.item.id_hi, segment.item.id_lo),
                 .end = join(end.x, end.y),
                 .leg = segment.legIndex,
                 .length = segment.length,
                 .cost = segment.routeCost});
        }
        return ret;
    }

    void makeExpensive(const Streets &streets) {
        for (const ItemRef &street : streets) m_percents[street] += KnownRoutes::used;
    }
};

}  // namespace

std::vector<std::shared_ptr<RoutingBackend>> PackageRouting::of(const MapCollection &maps) {
    std::vector<std::shared_ptr<RoutingBackend>> ret;
    for (const Map &map : maps.all()) {
        if (map.package() && map.package()->routing && map.routing() && map.routing()->streets())
            ret.push_back(std::make_shared<PackageRouting>(map));
    }
    return ret;
}

RoadKinds PackageRouting::knownKinds(const MapCollection &maps) {
    RoadKinds ret;
    for (const RoadKind kind : all_road_kinds) ret |= kind;
    const bool isOnlyPackages = maps.maps(MapUse::Route).empty() && !maps.maps(MapUse::Streets).empty();
    return ret.setFlag(RoadKind::Seasonal, !isOnlyPackages);
}

bool PackageRouting::covers(std::span<const GeoCoord> places) const {
    /* it belongs to the routes, but it isn't a map for our own router */
    return m_map.isActive(MapUse::Streets) &&
           std::ranges::all_of(places, [this](const GeoCoord &place) { return m_map.package()->contains(place); });
}

bool PackageRouting::hasProfile(const VehicleProfile &profile) const {
    return profile.mode != route_mode_offroad && m_map.package()->routing->isFor(profile);
}

bool PackageRouting::hasStreet(const ItemRef &street) const {
    return m_map.isActive(MapUse::Streets) && street.map == m_map.routing()->streets()->id();
}

QString PackageRouting::whyNoRoute(
    const MapCollection &maps, const VehicleProfile &profile, std::span<const GeoCoord> places,
    const std::vector<bool> &others) {
    std::vector<Map> packages;
    std::ranges::copy_if(maps.all(), std::back_inserter(packages), &Map::package);
    if (packages.empty() || places.empty()) return {};
    const auto name = [](const Map &map) { return ShownText::isolated(map.package()->name()); };

    /* the best one of the packages that have the whole trip, something else is wrong with it */
    enum { Off, Damaged, OtherVehicle, Good };
    const auto state = [&](const Map &map) {
        if (!map.isEnabled()) return Off;
        if (!map.package()->routing || !map.routing() || !map.routing()->streets()) return Damaged;
        if (!map.isActive(MapUse::Streets)) return Off;
        return PackageRouting(map).hasProfile(profile) ? Good : OtherVehicle;
    };
    std::vector<Map> whole;
    std::ranges::copy_if(packages, std::back_inserter(whole), [&](const Map &map) {
        return std::ranges::all_of(places, [&](const GeoCoord &place) { return map.package()->contains(place); });
    });
    if (!whole.empty()) {
        const Map &map = *std::ranges::max_element(whole, {}, state);
        switch (state(map)) {
            case Off:
                return Translations::translate("The map '%1' is switched off. Switch it on in the settings.")
                    .arg(name(map));
            case Damaged:
                /* without a problem it is Navit that can't use them */
                return (map.package()->problem.isEmpty()
                            ? Translations::translate("The map '%1' has no routes.")
                            : Translations::translate("The routes of the map '%1' are damaged. Load the map again."))
                    .arg(name(map));
            case OtherVehicle:
                return Translations::translate(
                           "The map '%1' has no routes for this kind of vehicle. Choose another one.")
                    .arg(name(map));
            case Good:
                return {};
        }
    }

    /* nobody knows what is wrong with the other maps */
    if (!others.empty() && std::ranges::count(others, false) == 0) return {};
    const auto isIn = [&](std::size_t place) {
        return (place < others.size() && others[place]) ||
               std::ranges::any_of(packages, [&](const Map &map) { return map.package()->contains(places[place]); });
    };
    std::size_t missing = 0;
    while (missing < places.size() && isIn(missing)) missing++;
    if (missing == places.size()) {
        if (places.size() > 2) return Translations::translate("The places of this trip are in different maps.");
        const auto first = std::ranges::find_if(
            packages, [&](const Map &map) { return map.isEnabled() && map.package()->contains(places.front()); });
        if (first == packages.end())
            return Translations::translate("The vehicle and the destination are in different maps.");
        return Translations::translate(
                   "The vehicle and the destination are in different maps. Choose a place in '%1' first.")
            .arg(name(*first));
    }
    /* the driver doesn't want to have a map that is switched off, and it has none of the places that are missing */
    if (std::ranges::any_of(packages, [](const Map &map) { return map.isEnabled(); }))
        std::erase_if(packages, [](const Map &map) { return !map.isEnabled(); });
    const bool isOnlyOne = packages.size() == 1 && others.empty();
    if (missing == 0) {
        if (!isOnlyOne) return Translations::translate("The vehicle isn't in any installed map.");
        return Translations::translate("The vehicle isn't in the map '%1'. The route begins when it is there.")
            .arg(name(packages.front()));
    }
    if (missing + 1 == places.size()) {
        if (!isOnlyOne) return Translations::translate("The destination isn't in any installed map.");
        return Translations::translate("The destination isn't in the map '%1'. It needs another map.")
            .arg(name(packages.front()));
    }
    if (!isOnlyOne) return Translations::translate("A stop isn't in any installed map. Remove it to get a route.");
    return Translations::translate("A stop isn't in the map '%1'. Remove it to get a route.")
        .arg(name(packages.front()));
}

RoutingBackend::Answer PackageRouting::calculate(const Task &task, const std::atomic<bool> *canceled) {
    Answer ret;
    ret.kept = std::make_shared<const NothingKept>();
    auto trip = std::make_shared<const PackageTrip>(m_map, task.request);
    PackageTrip::Wishes wishes;
    if (task.chosen) wishes = trip->stayOn(*task.chosen, task.stay);
    PackageTrip::Found found = trip->calculate(std::move(wishes), canceled);
    if (!task.chosen && task.last && found.route.status == RouteStatus::Done) {
        const LastRoute last(*task.last, task.request.waypoints);
        PackageTrip::Wishes stay = trip->stayOn(*task.last, kStayOnLast);
        stay.accepted.clear(); /* the driver hasn't chosen it */
        if (!stay.extra.streets.empty() && !last.isRest(found.route)) {
            PackageTrip::Found back = trip->calculate(std::move(stay), canceled);
            if (last.shouldStay(back.route, found.route)) found = std::move(back);
        }
    }
    if (task.wantsMore && found.route.status == RouteStatus::Done)
        ret.more = std::make_shared<MorePackageRoutes>(std::move(trip), found, !task.chosen);
    ret.route = std::move(found.route);
    return ret;
}
