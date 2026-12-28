#include "route_engine.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <valhalla/baldr/graphreader.h>
#include <valhalla/baldr/turnlanes.h>
#include <valhalla/exceptions.h>
#include <valhalla/loki/worker.h>
#include <valhalla/midgard/pointll.h>
#include <valhalla/proto/api.pb.h>
#include <valhalla/sif/recost.h>
#include <valhalla/thor/worker.h>
#include <valhalla/worker.h>

#include "driving_costs.h"

namespace {

/* Valhalla needs a value for nearly everything, also for what Navit doesn't use: "isochrone", "skadi", "trace", "tile",
 * the matrix values and "mvt_...". The rest are its own defaults, except for these:
 *  - max_cache_size: only the descriptions of the tiles are there, about 1 kB for each. The tiles stay in the file.
 *  - use_connectivity: would look into all tiles first, only to find out faster that there is no route.
 *  - max_reserved_labels_count_bidir_astar: memory for this number of streets is reserved in both directions, and kept
 *    after a longer route. With the default of 1 million this is 140 MB, for each calculation at the same time.
 *  - max_reserved_labels_count_astar: the same for another search in only one direction, it is used if the start and
 * the destination are in the same street or in two that touch. The default of 2 million is 120 MB.
 *  - threshold_delta: how much farther the search goes after it has found a way, in seconds, usually 420. With 180 the
 *    result was the same for all of 1,900 trips, and the search took a quarter less time in towns. With 120 one of them
 *    was a minute worse.
 *  - max_distance: 5,000 km for vehicles with an engine.
 *  - search_cutoff: how far away a street can be, in meters. Farther away the place is outside of the data. */
constexpr const char *configuration = R"({
    "mjolnir": {"max_cache_size": 4194304, "use_simple_mem_cache": true},
    "loki": {
        "actions": ["route"],
        "use_connectivity": false,
        "service_defaults": {
            "radius": 0, "minimum_reachability": 50, "search_cutoff": 10000, "node_snap_tolerance": 5,
            "street_side_tolerance": 5, "street_side_max_distance": 1000, "heading_tolerance": 60,
            "mvt_min_zoom_road_class": [7, 7, 8, 11, 11, 12, 13, 14], "mvt_cache_min_zoom": 11
        }
    },
    "thor": {"max_reserved_labels_count_bidir_astar": 200000, "max_reserved_labels_count_astar": 50000,
        "bidirectional_astar": {"threshold_delta": 180}},
    "meili": {"default": {"breakage_distance": 2000}},
    "service_limits": {
        "isochrone": {
            "max_contours": 4, "max_time_contour": 120, "max_distance_contour": 200, "max_distance": 0,
            "max_locations": 1
        },
        "skadi": {"max_shape": 1, "min_resample": 10},
        "status": {"allow_verbose": false},
        "tile": {"allow_verbose": false},
        "trace": {
            "max_distance": 0, "max_gps_accuracy": 100, "max_search_radius": 100, "max_shape": 1, "max_alternates": 0,
            "max_alternates_shape": 1
        },
        "hierarchy_limits": {
            "allow_modification": true,
            "bidirectional_astar": {
                "max_allowed_up_transitions": {"1": 1000000, "2": 1000000},
                "max_expand_within_distance": {"0": 1e8, "1": 1e8, "2": 1e8}
            }
        },
        "max_exclude_locations": 50, "max_exclude_polygons_length": 10000, "max_reachability": 100, "max_radius": 200,
        "max_alternates": 2
    }
})";

boost::property_tree::ptree make_configuration() {
    boost::property_tree::ptree ret;
    std::istringstream stream(configuration);
    boost::property_tree::read_json(stream, ret);
    const std::pair<const char *, int> distances[] = {
        {"auto", 5000000},      {"truck", 5000000},         {"motorcycle", 5000000}, {"bus", 5000000},
        {"taxi", 5000000},      {"motor_scooter", 5000000}, {"bicycle", 500000},     {"pedestrian", 250000},
        {"multimodal", 500000}, {"bikeshare", 500000}};
    for (const auto &[costing, distance] : distances) {
        boost::property_tree::ptree limits;
        limits.put("max_distance", distance);
        limits.put("max_locations", 100);
        limits.put("max_matrix_distance", 0);
        limits.put("max_matrix_location_pairs", 0);
        if (std::string_view(costing) == "pedestrian") {
            limits.put("min_multimodal_walking_distance", 1);
            limits.put("max_multimodal_walking_distance", 10000);
        }
        ret.add_child(std::string("service_limits.") + costing, limits);
    }
    return ret;
}

/** Gives the tiles to Valhalla that Navit has checked, instead of the name of a file */
class TileReader : public valhalla::baldr::GraphReader {
   public:
    TileReader(const boost::property_tree::ptree &config, std::span<const RoutingTile> tiles) : GraphReader(config) {
        auto extract = std::make_shared<tile_extract_t>(config);
        extract->tiles.reserve(tiles.size());
        for (const RoutingTile &tile : tiles) {
            /* the reader doesn't change them, its interface is also used for making tiles */
            char *data = const_cast<char *>(reinterpret_cast<const char *>(tile.data.data()));
            extract->tiles.emplace(tile.id, std::make_pair(data, tile.data.size()));
        }
        tile_extract_ = std::move(extract);
    }
};

/** Finds the way with the times of driving_costs.h. Loki doesn't need them, it only looks for streets. */
class RouteFinder : public valhalla::thor::thor_worker_t {
   public:
    RouteWishes wishes; /**< For the next route */
    TripHours hours;    /**< The same */

    RouteFinder(const boost::property_tree::ptree &config, const std::shared_ptr<valhalla::baldr::GraphReader> &reader)
        : thor_worker_t(config, reader) {
        using valhalla::Costing;
        const auto add = [this](Costing::Type type, valhalla::sif::cost_ptr_t (*make)(const Costing &)) {
            factory.Register(type, [this, make](const Costing &costing) {
                return with_usual_times(make(costing), costing, wishes, hours);
            });
        };
        add(Costing::auto_, valhalla::sif::CreateAutoCost);
        add(Costing::bus, valhalla::sif::CreateBusCost);
        add(Costing::taxi, valhalla::sif::CreateTaxiCost);
        add(Costing::truck, valhalla::sif::CreateTruckCost);
        add(Costing::motorcycle, valhalla::sif::CreateMotorcycleCost);
        add(Costing::motor_scooter, valhalla::sif::CreateMotorScooterCost);
    }

    /** Look at the hours of the roads at the start and the destinations, before the search */
    void findPlaces(const valhalla::Api &api, const std::vector<RouteEngine::Start> &starts) {
        factory.Create(api.options()); /* sets the vehicle */
        if (!hours.mode) return;
        for (const RouteEngine::Start &start : starts) addPlace(valhalla::baldr::GraphId(start.edge));
        for (const valhalla::Location &location : api.options().locations()) {
            for (const valhalla::PathEdge &found : location.correlation().edges())
                addPlace(valhalla::baldr::GraphId(found.graph_id()));
        }
    }
    void addPlace(const valhalla::baldr::GraphId &id) {
        valhalla::baldr::graph_tile_ptr tile;
        const valhalla::baldr::DirectedEdge *road = reader->directededge(id, tile);
        if (!road || !(road->access_restriction() & hours.mode)) return;
        if (hours.during(hours.of(*road, *tile, id), id) == RoadAccess::Open) return;
        hours.places.insert(id);
        if (const valhalla::baldr::GraphId other = reader->GetOpposingEdgeId(id); other.is_valid())
            hours.places.insert(other);
    }

    /**
     * What a route costs with #wishes, also if it was found with other ones
     *
     * @param set Gets each edge and its cost
     */
    template <typename Set>
    void price(const valhalla::Options &options, std::vector<RouteEngine::Edge> &edges, Set set) {
        const valhalla::sif::cost_ptr_t costs = factory.Create(options);
        for (auto begin = edges.begin(); begin != edges.end();) {
            const auto end = std::find_if(begin, edges.end(), [&](const auto &e) { return e.leg != begin->leg; });
            auto next = begin, current = begin;
            double last = 0;
            valhalla::sif::recost_forward(
                *reader, *costs,
                [&] { return next == end ? valhalla::baldr::GraphId() : valhalla::baldr::GraphId((next++)->id); },
                [&](const valhalla::sif::PathEdgeLabel &label) {
                    const double all = label.cost().cost;
                    set(*current, all - last);
                    last = all;
                    ++current;
                },
                static_cast<float>(begin->begin), static_cast<float>(std::prev(end)->end),
                valhalla::baldr::TimeInfo::invalid(), false, true);
            begin = end;
        }
    }
};

/** @return Between the places in a straight line, in meters */
double direct_distance(const RouteEngine::Request &request) {
    double ret = 0;
    for (std::size_t i = 1; i < request.places.size(); i++) {
        const auto place = [&](std::size_t number) {
            const auto &[lat, lng] = request.places[number];
            return valhalla::midgard::PointLL(lng, lat);
        };
        ret += place(i - 1).Distance(place(i));
    }
    return ret;
}

/** Finds the other direction and the shortcuts for the edges of a request */
RouteWishes make_wishes(const RouteEngine::Request &request, valhalla::baldr::GraphReader &reader) {
    using valhalla::baldr::GraphId;
    RouteWishes ret{
        .toll = request.avoid.toll,
        .motorway = request.avoid.motorway,
        .ferry = request.avoid.ferry,
        .unpaved = request.avoid.unpaved,
        .extra = {},
        .others = request.extra.others,
        .leaving = request.extra.leaving};
    for (const auto &[number, extra] : request.extra.edges) {
        const GraphId edge(number);
        ret.extra[edge] = extra;
        if (const GraphId other = reader.GetOpposingEdgeId(edge); other.is_valid()) ret.extra[other] = extra;
    }
    /* On long routes the search uses shortcuts instead of rows of main roads. They cost what these cost together. */
    std::unordered_map<GraphId, float> shortcuts;
    std::unordered_set<GraphId> covered;
    for (const auto &[edge, extra] : ret.extra) {
        if (covered.contains(edge)) continue;
        const GraphId shortcut = reader.GetShortcut(edge);
        if (!shortcut.is_valid()) continue;
        float length = 0, sum = 0;
        for (const GraphId &part : reader.RecoverShortcut(shortcut)) {
            covered.insert(part);
            const auto part_length = static_cast<float>(reader.directededge(part)->length());
            length += part_length;
            sum += part_length * ret.extraOf(part);
        }
        if (length > 0) shortcuts.emplace(shortcut, sum / length);
    }
    ret.extra.merge(shortcuts);
    return ret;
}

/**
 * @brief What is known about the hours before the first search
 *
 * The time of the arrival is only needed to see which roads are open or closed all the time until then.
 */
TripHours make_hours(const RouteEngine::Request &request, valhalla::baldr::GraphReader &reader) {
    using valhalla::baldr::GraphId;
    TripHours ret;
    ret.reader = &reader;
    ret.clock = request.clock;
    ret.through = request.through;
    constexpr double slow = 10; /* in m/s, together with the hour nearly all routes are faster */
    ret.last = request.clock.departure() + 3600 + static_cast<std::int64_t>(direct_distance(request) / slow);
    for (const std::uint64_t number : request.accepted) {
        const GraphId edge(number);
        for (const GraphId &id : {edge, reader.GetOpposingEdgeId(edge)}) {
            if (!id.is_valid()) continue;
            ret.accepted.insert(id);
            if (const GraphId shortcut = reader.GetShortcut(id); shortcut.is_valid()) ret.accepted.insert(shortcut);
        }
    }
    return ret;
}

/** The hours of a turn restriction */
valhalla::baldr::TimeDomain hours_of(const valhalla::baldr::ComplexRestriction &rule) {
    valhalla::baldr::TimeDomain ret;
    ret.set_type(rule.dt_type());
    ret.set_dow(rule.dow());
    ret.set_begin_hrs(rule.begin_hrs());
    ret.set_begin_mins(rule.begin_mins());
    ret.set_begin_month(rule.begin_month());
    ret.set_begin_day_dow(rule.begin_day_dow());
    ret.set_begin_week(rule.begin_week());
    ret.set_end_hrs(rule.end_hrs());
    ret.set_end_mins(rule.end_mins());
    ret.set_end_month(rule.end_month());
    ret.set_end_day_dow(rule.end_day_dow());
    ret.set_end_week(rule.end_week());
    return ret;
}

/** Compares a route with the hours of its roads, when it is known at which time the vehicle gets there */
class HoursCheck {
   public:
    HoursCheck(RouteEngine::Result &route, TripHours &hours, valhalla::baldr::GraphReader &reader)
        : m_route(route), m_hours(hours), m_reader(reader) {}

    /**
     * @brief Tell the route about the hours, and tell the hours what the next search mustn't use
     *
     * @return Whether there is something that it mustn't use
     */
    bool run() {
        if (!m_hours.mode) return false;
        visit();
        bool ret = false;
        for (std::size_t i = 0; i < m_visits.size(); i++) {
            const Visit &visit = m_visits[i];
            if (i && m_route.edges[i].leg == m_route.edges[i - 1].leg && isForbiddenTurn(i)) {
                ret = true;
                m_forbiddenTurns++;
            }
            if (visit.isDestination || visit.hours.isEmpty()) continue;
            const GraphId id(m_route.edges[i].id);
            m_route.edges[i].closure = closure(i);
            if (visit.access < RoadAccess::LocalNow) continue;
            const RoadAccess expected = m_hours.during(visit.hours, id);
            if (visit.access == RoadAccess::LocalNow && (m_hours.through || m_hours.accepted.contains(id))) continue;
            ret = true;
            for (const GraphId &road : {id, m_reader.GetShortcut(id)}) {
                if (!road.is_valid()) continue;
                if (expected == RoadAccess::Open)
                    m_hours.late[road] = visit.access;
                else
                    /* it was used although it should only be for destinations, as there is no other way */
                    m_hours.banned.insert(road);
            }
        }
        return ret;
    }
    /** Nothing in the route tells the driver about these */
    int forbiddenTurns() const { return m_forbiddenTurns; }

   private:
    using GraphId = valhalla::baldr::GraphId;
    struct Visit {
        valhalla::baldr::graph_tile_ptr tile;
        const valhalla::baldr::DirectedEdge *road;
        RoadHours hours;
        std::int64_t time, tolerance; /**< UTC and seconds */
        RoadAccess access;
        bool isDestination = false; /**< A place is in this road, or in a row of roads for destinations after it */
    };

    RouteEngine::Result &m_route;
    TripHours &m_hours;
    valhalla::baldr::GraphReader &m_reader;
    std::vector<Visit> m_visits;
    int m_forbiddenTurns = 0;

    void visit() {
        double elapsed = 0;
        for (const RouteEngine::Edge &edge : m_route.edges) {
            const GraphId id(edge.id);
            valhalla::baldr::graph_tile_ptr tile;
            const valhalla::baldr::DirectedEdge *road = m_reader.directededge(id, tile);
            if (!road) throw std::runtime_error("A road of the route is missing");
            /* nobody drives exactly as fast as expected */
            const auto tolerance = static_cast<std::int64_t>(60 + elapsed / 20);
            const std::int64_t time = m_hours.clock.departure() + static_cast<std::int64_t>(elapsed);
            const RoadHours hours = m_hours.of(*road, *tile, id);
            const RoadAccess access = !hours.isEmpty()         ? m_hours.at(hours, time, tolerance)
                                      : m_hours.isLocal(*road) ? RoadAccess::Local
                                                               : RoadAccess::Open;
            m_visits.push_back({tile, road, hours, time, tolerance, access});
            elapsed += edge.duration + edge.waiting;
        }
        /* between two of these places there is at least one road that is open for everybody, if it isn't all one row */
        for (std::size_t i = 0; i < m_visits.size(); i++) {
            const bool isFirst = i == 0 || m_route.edges[i - 1].leg != m_route.edges[i].leg;
            m_visits[i].isDestination =
                m_visits[i].access != RoadAccess::Open && (isFirst || m_visits[i - 1].isDestination);
        }
        for (std::size_t i = m_visits.size(); i-- > 0;) {
            const bool isLast = i + 1 == m_visits.size() || m_route.edges[i + 1].leg != m_route.edges[i].leg;
            m_visits[i].isDestination |=
                m_visits[i].access != RoadAccess::Open && (isLast || m_visits[i + 1].isDestination);
        }
    }

    /**
     * @brief Whether a road would be one for a destination at another time, see Visit::isDestination
     *
     * @param local The other time. All roads between it and the start or end of its leg aren't open for everybody then.
     */
    bool belongsToPlace(std::size_t number, std::int64_t local) const {
        const auto isOpen = [&](std::size_t i) {
            const Visit &visit = m_visits[i];
            return (visit.hours.isEmpty() ? visit.access : visit.hours.at(local)) == RoadAccess::Open;
        };
        const auto isSameLeg = [&](std::size_t i) { return m_route.edges[i].leg == m_route.edges[number].leg; };
        std::size_t first = number, last = number;
        while (first > 0 && isSameLeg(first - 1) && !isOpen(first)) --first;
        while (last + 1 < m_visits.size() && isSameLeg(last + 1) && !isOpen(last)) ++last;
        return !isOpen(first) || !isOpen(last);
    }

    std::optional<RouteEngine::Closure> closure(std::size_t number) const {
        constexpr std::int64_t day = 24 * 60 * 60;
        const Visit &visit = m_visits[number];
        const RoadClock &clock = m_hours.clock;
        const bool isActive = visit.access >= RoadAccess::LocalNow;
        if (!clock.isKnown()) return RouteEngine::Closure{true, {}, {}};
        if (!isActive) {
            const std::int64_t now = clock.local(visit.time);
            const auto matters = [&](std::int64_t time) {
                return visit.hours.at(time) >= RoadAccess::LocalNow && !belongsToPlace(number, time);
            };
            RouteEngine::Closure ret{false, {}, {}};
            if (const auto from = visit.hours.nextChange(now, now + day); from && matters(*from)) {
                ret.from = clock.utc(*from);
                ret.to = utc(visit.hours.nextChange(*from, *from + day));
            }
            /* a vehicle that is faster than expected would still find it closed */
            if (const auto opened = visit.hours.lastChange(now, now - day);
                opened && clock.utc(*opened) > clock.departure() && matters(*opened - 1))
                ret.opened = clock.utc(*opened);
            return ret.from || ret.opened ? std::optional(ret) : std::nullopt;
        }
        /* it may only be closed a bit earlier or later */
        std::int64_t now = clock.local(visit.time);
        for (const std::int64_t time : {visit.time - visit.tolerance, visit.time + visit.tolerance}) {
            if (visit.hours.at(now) < RoadAccess::LocalNow) now = clock.local(time);
        }
        return RouteEngine::Closure{
            true, utc(visit.hours.lastChange(now, now - day)), utc(visit.hours.nextChange(now, now + day))};
    }

    std::optional<std::int64_t> utc(std::optional<std::int64_t> local) const {
        if (!local) return std::nullopt;
        return m_hours.clock.utc(*local);
    }

    /** Valhalla only knows turn restrictions that count at all hours if it isn't told the time */
    bool isForbiddenTurn(std::size_t i) {
        using valhalla::baldr::RestrictionType;
        using valhalla::baldr::WalkingVia;
        const Visit &visit = m_visits[i];
        if (!(visit.road->end_restriction() & m_hours.mode)) return false;
        const GraphId id(m_route.edges[i].id);
        for (const valhalla::baldr::ComplexRestriction &rule :
             visit.tile->GetComplexRestrictions(true, id, m_hours.mode)) {
            if (!rule.has_dt() || rule.type() == RestrictionType::kNoProbable ||
                rule.type() == RestrictionType::kOnlyProbable)
                continue;
            std::size_t before = i; /* the road that is compared next, against the direction of the vehicle */
            bool isSame = true;
            const auto compare = [&](const GraphId &road) {
                isSame = isSame && before > 0 && GraphId(m_route.edges[before - 1].id) == road;
                before--;
            };
            rule.WalkVias([&](const GraphId *road) {
                compare(*road);
                return isSame ? WalkingVia::KeepWalking : WalkingVia::StopWalking;
            });
            if (isSame) compare(rule.from_graphid());
            if (!isSame || !isActive(rule, visit)) continue;
            const GraphId last(m_route.edges[i - 1].id);
            m_hours.turns[last].insert(id);
            if (const GraphId other = m_reader.GetOpposingEdgeId(id); other.is_valid())
                m_hours.turnsBack[other].insert(last);
            return true;
        }
        return false;
    }

    bool isActive(const valhalla::baldr::ComplexRestriction &rule, const Visit &visit) const {
        if (!m_hours.clock.isKnown()) return true;
        valhalla::baldr::TimeDomain hours;
        try {
            hours = hours_of(rule);
        } catch (const std::exception &) {
            return true; /* impossible hours, for example 25 o'clock */
        }
        return std::ranges::any_of(
            std::initializer_list<std::int64_t>{-visit.tolerance, 0, visit.tolerance},
            [&](std::int64_t offset) { return holds(hours, m_hours.clock.local(visit.time + offset)); });
    }
};

/** Not a std::exception, Valhalla would catch it */
struct Canceled {};
/** The same for a search that isn't needed any more, see RouteEngine::usual_steps */
struct TooLong {};

/* The numbers of the errors in src/exceptions.cc, and of a warning: there was no route, but the second try had one */
constexpr unsigned too_far = 154, no_street = 171, no_route = 442, second_try = 401;

std::string make_request(const RouteEngine::Request &request) {
    std::string locations;
    for (const auto &[lat, lng] : request.places) {
        const bool is_start = locations.empty();
        if (!is_start) locations += ',';
        locations += std::format(R"({{"lat":{:.7f},"lon":{:.7f})", lat, lng);
        if (is_start && request.heading) locations += std::format(R"(,"heading":{})", *request.heading);
        locations += '}';
    }
    return std::format(
        R"({{"costing":"{0}","costing_options":{{"{0}":{1}}},"locations":[{2}],"directions_type":"none"}})",
        request.costing, request.options, locations);
}

/**
 * @brief Search more roads than usual
 *
 * Usually Valhalla uses residential and unclassified roads (level 2) only up to 5 km from the places, and tertiary and
 * secondary ones (level 1) up to 20 km. Farther away the main roads are nearly always better.
 */
void use_more_roads(google::protobuf::Map<int, valhalla::Costing> &costings, RouteEngine::Roads roads) {
    if (roads == RouteEngine::Roads::Main) return;
    constexpr float everywhere = 1e8F;
    /* In meters. Without a limit it takes twice as long for a short trip, and was never more than 3 minutes better. */
    constexpr float all_roads = 60000;
    for (auto &[type, costing] : costings) {
        auto &levels = *costing.mutable_options()->mutable_hierarchy_limits();
        /* the first value is the usual one, but all values of a level have to be set */
        levels[1].set_max_up_transitions(400);
        levels[1].set_expand_within_dist(everywhere);
        if (roads != RouteEngine::Roads::All) continue;
        levels[2].set_max_up_transitions(100);
        levels[2].set_expand_within_dist(all_roads);
    }
}

/**
 * @brief Whether a smaller road that is far away from the places could make a route much better
 *
 * At the border of a region the main roads often lead out of the data, and then a small one between them saves the way
 * round. The same is true for a road that the driver wants to avoid. Inside of a large region it nearly never happens,
 * and there it takes three times as long to search all secondary roads.
 *
 * @param roads What would be searched now. All roads take several times longer than the secondary ones, so that has to
 * look worse.
 */
bool needs_more_roads(const RouteEngine::Request &request, const RouteEngine::Result &route, RouteEngine::Roads roads) {
    if (route.status != RouteEngine::Status::Done) return false;
    /* bicycles and pedestrians have all roads anyway, and the others aren't expected to be as fast as this */
    if (request.costing != "auto" && request.costing != "taxi" && request.costing != "motorcycle") return false;
    /* that is for finding another route, there it isn't worth the time */
    if (!request.extra.edges.empty() && request.extra.others <= 0) return false;

    const double distance = direct_distance(request);
    constexpr double max_distance = 250000; /* in meters */
    if (distance > max_distance) return false;
    /* 20 minutes for each trip, and the rest for the distance: a short trip can be slow only because of a town. With
     * these numbers, 4 of 759 trips in Wales take 3 to 5 minutes longer than with all roads, without them it is 46 and
     * up to 25 minutes. The README has more about it. */
    const bool is_last = roads == RouteEngine::Roads::All;
    if (request.shortest) {
        if (route.length > distance * (is_last ? 1.4 : 1.2) + (is_last ? 15000 : 10000)) return true;
    }
    else {
        constexpr double hour = 3600, usual_speed = 50000 / hour;
        /* Slow streets in a town don't mean that there is a detour. All roads don't help there, but in London nearly
         * each trip was searched three times, which took a second. */
        double duration = route.duration;
        for (const RouteEngine::Edge &edge : route.edges)
            if (edge.inTown) duration -= std::max(edge.duration + edge.waiting - edge.length / usual_speed, 0.0);
        if (duration > distance / (is_last ? 50000 : 60000) * hour + hour / 3) return true;
    }

    constexpr double near = 5000; /* where all roads were used already */
    double done = 0;
    return std::ranges::any_of(route.edges, [&](const RouteEngine::Edge &edge) {
        done += edge.length;
        return edge.avoided && done > near && done < route.length - near;
    });
}

valhalla::midgard::PointLL position(const valhalla::PathEdge &edge) { return {edge.ll().lng(), edge.ll().lat()}; }

/**
 * @brief Drive to another street if the nearest one to a place is of a kind that the driver wants to avoid
 *
 * That is often a motorway or toll road which only passes the place. The other street has to be nearly as close. On an
 * unpaved street the place is usually meant to be there.
 */
void avoid_at_destinations(
    valhalla::loki::loki_worker_t &loki, valhalla::Api &api, const RouteEngine::Request &request,
    const RouteWishes &wishes, valhalla::baldr::GraphReader &reader) {
    constexpr double max_farther = 100; /* in meters, the same as on Navit's own maps */
    RouteWishes kinds;
    kinds.toll = wishes.toll;
    kinds.motorway = wishes.motorway;
    kinds.ferry = wishes.ferry;
    for (int i = 1; i < api.options().locations_size(); i++) {
        const auto &found = api.options().locations(i).correlation().edges();
        if (found.empty()) continue;
        const valhalla::baldr::DirectedEdge *edge = reader.directededge(valhalla::baldr::GraphId(found[0].graph_id()));
        if (!edge || kinds.factorOf(*edge) <= 1) continue;
        valhalla::Api other;
        RouteEngine::Request only{.places = {request.places[i], request.places[i]}, .costing = request.costing};
        only.options = request.options;
        valhalla::ParseApi(make_request(only), valhalla::Options::route, other);
        for (valhalla::Location &location : *other.mutable_options()->mutable_locations()) {
            valhalla::SearchFilter &filter = *location.mutable_search_filter();
            if (wishes.motorway > 1) filter.set_max_road_class(valhalla::RoadClass::kTrunk);
            filter.set_exclude_toll(wishes.toll > 1);
            filter.set_exclude_ferry(wishes.ferry > 1);
        }
        loki.cleanup();
        try {
            loki.route(other);
        } catch (const valhalla::valhalla_exception_t &) {
            continue; /* there is no other street */
        }
        auto &streets = *other.mutable_options()->mutable_locations(1)->mutable_correlation()->mutable_edges();
        if (!streets.empty() && streets[0].distance() <= found[0].distance() + max_farther)
            api.mutable_options()->mutable_locations(i)->mutable_correlation()->mutable_edges()->Swap(&streets);
    }
}

/**
 * @brief The streets that Valhalla has found for a place on the way
 *
 * They are at the nearest point of the nearest street, and if that one is maybe not connected to the others, also at
 * the nearest point of one that is. Valhalla chooses one of them for the way to the place and again for the way from
 * there. So it could arrive at one point and go on from the other one, some kilometers away. Therefore it only gets the
 * streets at one point, and the ones at the next point if there is no route with them.
 */
class StopStreets {
   public:
    explicit StopStreets(valhalla::Location &location) : m_rest(location.correlation().edges()) { useNext(location); }

    /** @return `false` if there is no other point, then nothing is changed */
    bool useNext(valhalla::Location &location) {
        if (m_rest.empty()) return false;
        /* The nearest one is the first. Not equal, because tiles of other levels round the position of a junction in
         * their own way. */
        const auto point = position(m_rest.Get(0));
        const auto other = std::stable_partition(m_rest.begin(), m_rest.end(), [&](const valhalla::PathEdge &edge) {
            return position(edge).Distance(point) < 1;
        });
        location.mutable_correlation()->mutable_edges()->Assign(m_rest.begin(), other);
        m_rest.erase(m_rest.begin(), other);
        return true;
    }

   private:
    google::protobuf::RepeatedPtrField<valhalla::PathEdge> m_rest; /**< At the points that weren't used yet */
};

/**
 * @brief Begins the route on the streets where the vehicle is, instead of the ones that Valhalla has found
 *
 * It would also take the other side of the road, or another street at a junction.
 */
class StartStreets {
   public:
    using Edges = google::protobuf::RepeatedPtrField<valhalla::PathEdge>;

    StartStreets(valhalla::Location &location, const std::vector<RouteEngine::Start> &starts) {
        if (starts.empty()) return;
        Edges edges;
        for (const RouteEngine::Start &start : starts) {
            valhalla::PathEdge &edge = *edges.Add();
            edge.set_graph_id(start.edge);
            edge.set_percent_along(start.begin);
            edge.mutable_ll()->set_lat(start.place.first);
            edge.mutable_ll()->set_lng(start.place.second);
            /* Not end_node, also if it is there: Valhalla leaves these out as long as there is another one. At a
             * junction that would be the opposite direction, so the vehicle would always turn around. */
            edge.set_begin_node(start.begin <= 0);
            /* The distance to the place in meters. thor_worker_t::adjust_locations() makes seconds from it, ten times
             * the square of it. */
            edge.set_distance(std::sqrt(start.cost / 10));
            for (const valhalla::PathEdge &found : location.correlation().edges()) {
                if (found.graph_id() == start.edge && is_connected(found, location, false)) m_is_connected = true;
            }
        }
        m_found.Swap(location.mutable_correlation()->mutable_edges());
        location.mutable_correlation()->mutable_edges()->Swap(&edges);
    }

    /** Whether many junctions can be reached from a street, or if `arrive` is set, whether it can be reached from many
     */
    static bool is_connected(const valhalla::PathEdge &edge, const valhalla::Location &location, bool arrive) {
        return arrive ? std::cmp_greater_equal(edge.inbound_reach(), location.minimum_inbound_reachability())
                      : std::cmp_greater_equal(edge.outbound_reach(), location.minimum_outbound_reachability());
    }

    /** @return `false` if that was done already, or if there is no route because of something else */
    bool useFound(valhalla::Location &location) {
        if (m_is_connected || m_found.empty()) return false;
        location.mutable_correlation()->mutable_edges()->Swap(&m_found);
        m_found.Clear();
        return true;
    }

   private:
    Edges m_found;
    bool m_is_connected = false;
};

using Places = google::protobuf::RepeatedPtrField<valhalla::Location>;

/**
 * @brief Find the way through all places, after loki has found the streets near them
 *
 * @return The places with the streets that were used, before the search has changed the distances to them
 */
Places find_route(
    valhalla::thor::thor_worker_t &thor, valhalla::Api &api, const std::vector<RouteEngine::Start> &starts) {
    auto &locations = *api.mutable_options()->mutable_locations();
    StartStreets start_streets(*locations.Mutable(0), starts);
    const int last = locations.size() - 1;
    std::vector<StopStreets> stops;
    for (int i = 1; i < last; i++) stops.emplace_back(*locations.Mutable(i));

    /* Go to another point if the streets at the place can't be reached, or can't be left */
    const auto change = [&](int number, bool arrive) {
        if (number < 1 || number >= last) return false;
        valhalla::Location &location = *locations.Mutable(number);
        const auto &streets = location.correlation().edges();
        const bool connected = std::any_of(streets.begin(), streets.end(), [&](const valhalla::PathEdge &edge) {
            return StartStreets::is_connected(edge, location, arrive);
        });
        return !connected && stops[number - 1].useNext(location);
    };
    while (true) {
        const Places found = locations;
        try {
            thor.route(api);
            return found;
        } catch (const valhalla::valhalla_exception_t &error) {
            if (error.code != no_route) throw;
            /* it has changed the distances, and would do that again */
            locations = found;
            /* the parts before the one without a route are there already */
            const int part = api.trip().routes().empty() ? 0 : api.trip().routes(0).legs_size();
            const bool start = change(part, false);
            const bool destination = change(part + 1, true);
            if (!start && !destination && (part > 0 || !start_streets.useFound(*locations.Mutable(0)))) throw;
        }
        thor.cleanup();
        api.clear_trip();
    }
}

std::string towards(const valhalla::TripLeg::Edge &edge) {
    std::string ret;
    const auto add = [&ret](const auto &places) {
        for (const valhalla::TripSignElement &place : places) ret += (ret.empty() ? "" : ";") + place.text();
    };
    add(edge.sign().exit_toward_locations());
    if (ret.empty()) add(edge.sign().guide_toward_locations());
    return ret;
}

RouteEngine::Sign read_sign(const valhalla::TripLeg::Edge &edge) {
    RouteEngine::Sign ret;
    if (!edge.has_sign()) return ret;
    const valhalla::TripSign &sign = edge.sign();
    /* some have what is above each lane, separated by "|" */
    const auto add = [](std::vector<std::string> &list, const std::string &texts) {
        std::istringstream lanes(texts);
        for (std::string text; std::getline(lanes, text, '|');) {
            if (!text.empty() && std::ranges::find(list, text) == list.end()) list.push_back(text);
        }
    };
    std::vector<std::string> numbers, streets;
    for (const valhalla::TripSignElement &number : sign.exit_numbers()) add(numbers, number.text());
    for (const std::string &number : numbers) ret.exit += (ret.exit.empty() ? "" : "/") + number;
    /* first the road that begins there, then the ones farther away */
    for (const auto *streets_on_it : {&sign.exit_onto_streets(), &sign.guide_onto_streets()}) {
        for (const valhalla::TripSignElement &street : *streets_on_it)
            add(street.is_route_number() ? ret.roads : streets, street.text());
    }
    for (const auto *places : {&sign.exit_toward_locations(), &sign.guide_toward_locations()}) {
        for (const valhalla::TripSignElement &place : *places)
            add(place.is_route_number() ? ret.roads : ret.places, place.text());
    }
    if (ret.places.empty()) ret.places = std::move(streets);
    return ret;
}

LaneArrows arrows_of(std::uint16_t lane) {
    using namespace valhalla::baldr;
    static constexpr std::pair<std::uint16_t, LaneArrows> arrows[] = {
        {kTurnLaneSharpLeft, LaneArrow::SharpLeft},     {kTurnLaneLeft, LaneArrow::Left},
        {kTurnLaneSlightLeft, LaneArrow::SlightLeft},   {kTurnLaneThrough, LaneArrow::Through},
        {kTurnLaneSlightRight, LaneArrow::SlightRight}, {kTurnLaneRight, LaneArrow::Right},
        {kTurnLaneSharpRight, LaneArrow::SharpRight},   {kTurnLaneReverse, LaneArrow::Reverse},
        {kTurnLaneMergeToLeft, LaneArrow::MergeLeft},   {kTurnLaneMergeToRight, LaneArrow::MergeRight}};
    LaneArrows ret = 0;
    for (const auto &[bit, arrow] : arrows) {
        if (lane & bit) ret |= arrow;
    }
    return ret;
}

/**
 * @brief Read the arrows on the lanes before the junction at the end of a road
 *
 * The description of a street has them for all of its length, also at the side streets in front of the junction that is
 * meant. So they are left out if the same street goes on with the same lanes.
 *
 * @return Empty if there is only one lane, or if the number of lanes on the same road is another one
 */
std::vector<LaneArrows> read_lanes(valhalla::baldr::GraphReader &reader, valhalla::baldr::GraphId id) {
    using namespace valhalla::baldr;
    graph_tile_ptr tile;
    const DirectedEdge *road = reader.directededge(id, tile);
    if (!road || !road->turnlanes()) return {};
    const std::vector<std::uint16_t> lanes = tile->turnlanes(id.id());
    if (lanes.size() < 2) return {};
    const std::size_t count = road->lanecount(); /* 1 if nobody has written it down */
    if (road->reverseaccess() & kVehicularAccess) {
        /* it is half of all lanes if there is only one number for both directions */
        if (lanes.size() < count || lanes.size() > 2 * count) return {};
    }
    else if (count > 1 && count != lanes.size())
        return {};

    const auto way = tile->edgeinfo(road).wayid();
    const GraphId back = reader.GetOpposingEdgeId(id); /* often has the same arrows, but nobody goes on there */
    const auto goes_on = [&](GraphId place) {
        const graph_tile_ptr there = reader.GetGraphTile(place);
        if (!there) return false;
        const NodeInfo *node = there->node(place);
        for (std::uint32_t i = 0; i < node->edge_count(); i++) {
            GraphId next = place;
            next.set_id(node->edge_index() + i);
            const DirectedEdge *edge = there->directededge(next);
            if (next != back && !edge->is_shortcut() && edge->turnlanes() && there->edgeinfo(edge).wayid() == way &&
                there->turnlanes(next.id()) == lanes)
                return true;
        }
        return false;
    };
    const GraphId end = road->endnode();
    if (goes_on(end)) return {};
    if (const graph_tile_ptr there = reader.GetGraphTile(end)) {
        const NodeInfo *node = there->node(end);
        for (std::uint32_t i = 0; i < node->transition_count(); i++) {
            if (goes_on(there->transition(node->transition_index() + i)->endnode())) return {};
        }
    }
    std::vector<LaneArrows> ret;
    for (const std::uint16_t lane : lanes) ret.push_back(arrows_of(lane));
    return ret;
}

void read_trip(
    const valhalla::Trip &trip, const RouteWishes &wishes, valhalla::baldr::GraphReader &reader, bool has_lanes,
    RouteEngine::Result &result) {
    const valhalla::LatLng *last = nullptr;
    int number = 0;
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        if (leg.location().empty() || leg.node_size() < 2) throw std::runtime_error("A part of the route is empty");
        const auto place = [](const valhalla::LatLng &ll) { return valhalla::midgard::PointLL(ll.lng(), ll.lat()); };
        const valhalla::LatLng &start = leg.location().begin()->correlation().projected_ll();
        /* better no route than one with a gap */
        if (last && place(start).Distance(place(*last)) > 5)
            throw std::runtime_error("The parts of the route don't meet");
        last = &leg.location().rbegin()->correlation().projected_ll();
        for (int i = 0; i + 1 < leg.node_size(); i++) {
            /* the time for a junction is part of the edge behind it */
            const auto &cost = leg.node(i).cost(), &next = leg.node(i + 1).cost();
            const valhalla::TripLeg::Edge &edge = leg.node(i).edge();
            const double length = static_cast<double>(edge.length_km()) * 1000;
            const valhalla::baldr::DirectedEdge *road = reader.directededge(valhalla::baldr::GraphId(edge.id()));
            result.edges.push_back({
                .id = edge.id(),
                .begin = edge.source_along_edge(),
                .end = edge.target_along_edge(),
                .leg = number,
                .length = length,
                .duration =
                    next.elapsed_cost().seconds() - cost.elapsed_cost().seconds() - cost.transition_cost().seconds(),
                .waiting = next.transition_cost().seconds(),
                .cost = next.elapsed_cost().cost() - cost.elapsed_cost().cost(),
                .avoided = road && wishes.factorOf(*road) > 1,
                .inTown = road && road->density() > kRuralDensity,
                .towards = towards(edge),
                .sign = read_sign(edge),
                .lanes = has_lanes && edge.target_along_edge() >= 1
                             ? read_lanes(reader, valhalla::baldr::GraphId(edge.id()))
                             : std::vector<LaneArrows>(),
            });
            result.length += length;
        }
        result.duration += leg.node().rbegin()->cost().elapsed_cost().seconds();
        number++;
    }
}

/**
 * What Valhalla has added to the cost of a route because its ends aren't in the streets that are the nearest ones to
 * the places, in seconds
 *
 * @param api After the search, which has made seconds from the distances
 */
double cost_of_places(const valhalla::Api &api, const std::vector<RouteEngine::Edge> &edges) {
    double ret = 0;
    const auto add = [&](int place, std::uint64_t street) {
        const auto &found = api.options().locations(place).correlation().edges();
        double cost = std::numeric_limits<double>::infinity();
        for (const valhalla::PathEdge &edge : found)
            if (edge.graph_id() == street) cost = std::min(cost, static_cast<double>(edge.distance()));
        if (std::isfinite(cost)) ret += cost;
    };
    for (std::size_t i = 0; i < edges.size(); i++) {
        if (i == 0 || edges[i - 1].leg != edges[i].leg) add(edges[i].leg, edges[i].id);
        if (i + 1 == edges.size() || edges[i + 1].leg != edges[i].leg) add(edges[i].leg + 1, edges[i].id);
    }
    return ret;
}

}  // namespace

/** What findOpenRoute() has found, and what the search for a faster route has to know about it */
struct RouteEngine::Found {
    Result route;
    Places places;            /**< With the streets at which it could begin and end */
    int forbiddenTurns = 0;   /**< At the time when the vehicle gets there, there was no other way */
    double placesCost = 0;    /**< See cost_of_places() */
    bool isSecondTry = false; /**< Valhalla has only found it with streets that it leaves out at first */
};

/** The two parts of Valhalla that are needed: loki finds the streets near the places, and thor the way between them.
 * Its instructions aren't used, so odin isn't there: it would load its texts in all languages for the first route. */
struct RouteEngine::Workers {
    explicit Workers(const boost::property_tree::ptree &config, std::span<const RoutingTile> tiles)
        : reader(std::make_shared<TileReader>(config.get_child("mjolnir"), tiles)),
          loki(config, reader),
          thor(config, reader) {}

    std::shared_ptr<TileReader> reader;
    valhalla::loki::loki_worker_t loki;
    RouteFinder thor;
};

RouteEngine::RouteEngine(std::span<const RoutingTile> tiles, int maxSteps)
    : m_workers(std::make_unique<Workers>(make_configuration(), tiles)), m_maxSteps(maxSteps) {}

RouteEngine::~RouteEngine() = default;

RouteEngine::Result RouteEngine::calculate(const Request &request, const std::function<bool()> &canceled) {
    TripHours hours;
    try {
        hours = make_hours(request, *m_workers->reader);
    } catch (const std::exception &error) {
        return {.error = error.what()};
    }
    int steps = 0;
    Result ret = calculateOnce(request, hours, Roads::Main, steps, canceled);
    /* all roads have the secondary ones too, these are only searched alone if the other search takes too long */
    for (const Roads roads : {Roads::All, Roads::Secondary}) {
        if (!needs_more_roads(request, ret, roads)) continue;
        Result better = calculateOnce(request, hours, roads, steps, canceled);
        if (better.status == Status::Canceled) return better;
        if (better.status != Status::Done) continue;
        ret = std::move(better);
        break;
    }
    return ret;
}

/** Finds the way, and again without the roads that are closed when the vehicle gets there */
void RouteEngine::findOpenRoute(const Request &request, valhalla::Api &api, Found &result) {
    constexpr int max_searches = 10;
    RouteFinder &thor = m_workers->thor;
    /* it has to be a way between the same streets as the other route, if there is a limit */
    const bool has_streets = std::isfinite(thor.wishes.limit);
    const valhalla::Options places = api.options();
    for (int i = 1;; i++) {
        Found next{.places = places.locations()};
        try {
            if (has_streets)
                thor.route(api);
            else
                next.places = find_route(thor, api, request.starts);
        } catch (const valhalla::valhalla_exception_t &error) {
            /* better a route over a closed road that the driver is told about than none */
            if (error.code == no_route && !result.route.edges.empty()) return;
            throw;
        }
        /* the arrows on the road aren't for those who don't drive on its lanes */
        const bool has_lanes = request.costing != "bicycle" && request.costing != "pedestrian";
        read_trip(api.trip(), thor.wishes, *m_workers->reader, has_lanes, next.route);
        next.placesCost = cost_of_places(api, next.route.edges);
        next.isSecondTry = std::ranges::any_of(
            api.info().warnings(), [](const auto &warning) { return warning.code() == second_try; });
        HoursCheck check(next.route, thor.hours, *m_workers->reader);
        const bool is_open = !check.run();
        next.forbiddenTurns = check.forbiddenTurns();
        result = std::move(next);
        if (is_open || i == max_searches) return;
        thor.cleanup();
        api.Clear();
        *api.mutable_options() = places;
    }
}

/**
 * Uses the route that only counts the time instead of the usual one if that is clearly faster and not longer. The
 * search for it is a short one: it ends where the way can't be so much faster any more, and nearly always finds
 * nothing.
 */
void RouteEngine::findFasterRoute(const Request &request, const valhalla::Options &places, Found &result) {
    /* In seconds, and a part of the time. The overview shows whole minutes, so with 60 there still was "-1 min" and a
     * shorter way below many first routes. */
    constexpr double min_saved = 45, min_saved_part = 0.05;
    /* As a part of the length, and in meters. Nobody drives two minutes longer to save 200 m. */
    constexpr double max_longer_part = 0.05, max_longer = 500;
    RouteFinder &thor = m_workers->thor;
    const TripHours hours = thor.hours;
    const auto cost = [&](Found &found) {
        double ret = found.placesCost;
        thor.price(places, found.route.edges, [&](const Edge &, double part) { ret += part; });
        return ret;
    };
    /* If there is no other way, a search returns one that isn't allowed at this time. With the limit that only means
     * that the other ways aren't so much faster. */
    const auto forbidden = [](const Found &found) {
        const auto is_closed = [](const Edge &e) { return e.closure && e.closure->active; };
        return found.forbiddenTurns + std::ranges::count_if(found.route.edges, is_closed);
    };
    const double saved = std::max(min_saved, min_saved_part * result.route.duration);
    const double max_length = result.route.length + std::min(max_longer, max_longer_part * result.route.length);
    thor.wishes.onlyTime = true;
    /* The time alone isn't enough: a gate, turning around at the start or a road that the driver wants to avoid isn't a
     * matter of taste. That is in this cost, too. */
    const double limit = cost(result) - saved;
    thor.wishes.limit = static_cast<float>(limit);
    thor.wishes.secondTry = result.isSecondTry;
    Found faster;
    thor.cleanup();
    valhalla::Api api;
    *api.mutable_options() = places;
    *api.mutable_options()->mutable_locations() = result.places;
    try {
        if (limit > 0) findOpenRoute(request, api, faster);
    } catch (const valhalla::valhalla_exception_t &) {
        faster.route.edges.clear(); /* there is none that is so much better */
    } catch (const TooLong &) {
        faster.route.edges.clear();
    }
    thor.wishes.limit = std::numeric_limits<float>::infinity();
    const bool is_better = !faster.route.edges.empty() && faster.route.length <= max_length &&
                           faster.route.duration + saved <= result.route.duration &&
                           forbidden(faster) <= forbidden(result) && cost(faster) <= limit;
    thor.wishes.onlyTime = false;
    if (!is_better) {
        /* what this search has found out about the hours isn't about the route that stays */
        thor.hours = hours;
        return;
    }
    /* so that it can be compared with others, the search has only used the time */
    thor.price(places, faster.route.edges, [](Edge &edge, double part) { edge.cost = part; });
    result = std::move(faster);
}

RouteEngine::Result RouteEngine::calculateOnce(
    const Request &request, TripHours &hours, Roads roads, int &steps, const std::function<bool()> &canceled) {
    /* the secondary roads come after all of them, and only take a few steps */
    const int last_step = m_maxSteps + (roads == Roads::Secondary ? 20 : 0);
    const std::function<void()> interrupt = [&] {
        if (canceled && canceled()) throw Canceled();
        const bool is_needed = roads == Roads::Main && !std::isfinite(m_workers->thor.wishes.limit);
        if (++steps > last_step && !is_needed) throw TooLong();
    };
    Result ret;
    try {
        valhalla::Api api;
        m_workers->loki.set_interrupt(&interrupt);
        m_workers->thor.set_interrupt(&interrupt);
        interrupt();
        valhalla::ParseApi(make_request(request), valhalla::Options::route, api);
        auto usual = api.options().costings();
        use_more_roads(*api.mutable_options()->mutable_costings(), roads);
        RouteFinder &thor = m_workers->thor;
        thor.wishes = make_wishes(request, *m_workers->reader);
        thor.hours = hours;
        m_workers->loki.route(api);
        interrupt();
        avoid_at_destinations(m_workers->loki, api, request, thor.wishes, *m_workers->reader);
        interrupt();
        thor.findPlaces(api, request.starts);
        const valhalla::Options places = api.options();
        Found found;
        findOpenRoute(request, api, found);
        found.route.status = Status::Done;
        const bool is_last = roads != Roads::Main || !needs_more_roads(request, found.route, Roads::Secondary);
        /* none of 770 longer trips had a clearly faster way, and it would take 0.1 seconds there */
        constexpr double max_length = 100000; /* in meters */
        if (is_last && found.route.length < max_length && thor.hours.mode && !request.shortest &&
            !thor.wishes.hasExtra()) {
            valhalla::Options options = places;
            if (roads == Roads::All) {
                /* the smallest roads far away hardly ever save time, but take as long as the first search */
                use_more_roads(usual, Roads::Secondary);
                options.mutable_costings()->swap(usual);
            }
            findFasterRoute(request, options, found);
            found.route.status = Status::Done;
        }
        ret = std::move(found.route);
        ret.leftOut = thor.hours.leftOut;
        hours = thor.hours; /* the next search with more roads needn't find it out again */
        if (thor.wishes.hasExtra()) {
            /* the costs with them can't be compared, and not all of the edges have them */
            thor.wishes.extra.clear();
            thor.wishes.others = thor.wishes.leaving = 0;
            thor.price(places, ret.edges, [](Edge &edge, double cost) { edge.cost = cost; });
        }
    } catch (const Canceled &) {
        ret = {.status = Status::Canceled};
    } catch (const TooLong &) {
        ret = {.error = "The search takes too long"};
    } catch (const valhalla::valhalla_exception_t &error) {
        ret.error = error.what();
        if (error.code == no_street)
            ret.status = Status::NoStreet;
        else if (error.code == no_route)
            ret.status = Status::NoRoute;
        else if (error.code == too_far)
            ret.status = Status::TooFar;
    } catch (const std::exception &error) {
        ret.error = error.what();
    } catch (...) {
        ret.error = "unknown error";
    }
    /* also after an error, otherwise the next calculation goes on with the old one */
    m_workers->loki.cleanup();
    m_workers->thor.cleanup();
    m_workers->thor.wishes = {};
    m_workers->loki.set_interrupt(nullptr);
    m_workers->thor.set_interrupt(nullptr);
    return ret;
}
