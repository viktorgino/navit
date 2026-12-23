#include "route_engine.h"

#include <algorithm>
#include <exception>
#include <format>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <utility>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <valhalla/baldr/graphreader.h>
#include <valhalla/exceptions.h>
#include <valhalla/loki/worker.h>
#include <valhalla/midgard/encoded.h>
#include <valhalla/midgard/pointll.h>
#include <valhalla/proto/api.pb.h>
#include <valhalla/thor/worker.h>
#include <valhalla/worker.h>

namespace {

/* Valhalla needs a value for nearly everything, also for what Navit doesn't use: "isochrone", "skadi", "trace", "tile",
 * the matrix values and "mvt_...". The rest are its own defaults, except for these:
 *  - max_cache_size: only the descriptions of the tiles are there, about 1 kB for each. The tiles stay in the file.
 *  - use_connectivity: would look into all tiles first, only to find out faster that there is no route.
 *  - max_reserved_labels_count_bidir_astar: memory for this number of streets is reserved in both directions, and kept
 *    after a longer route. With the default of 1 million this is 140 MB, for each calculation at the same time.
 *  - max_reserved_labels_count_astar: the same for another search in only one direction, it is used if the start and
 * the destination are in the same street or in two that touch. The default of 2 million is 120 MB.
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
    "thor": {"max_reserved_labels_count_bidir_astar": 200000, "max_reserved_labels_count_astar": 50000},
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
        limits.put("max_locations", 50);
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

/** Not a std::exception, Valhalla would catch it */
struct Canceled {};

/* The numbers of the errors in src/exceptions.cc */
constexpr unsigned too_far = 154, no_street = 171, no_route = 442;

std::string make_request(const std::vector<RouteEngine::Coordinate> &places, const std::string &costing) {
    std::string locations;
    for (const auto &[lat, lng] : places) {
        if (!locations.empty()) locations += ',';
        locations += std::format(R"({{"lat":{:.7f},"lon":{:.7f}}})", lat, lng);
    }
    return std::format(R"({{"costing":"{}","locations":[{}],"directions_type":"none"}})", costing, locations);
}

valhalla::midgard::PointLL position(const valhalla::PathEdge &edge) { return {edge.ll().lng(), edge.ll().lat()}; }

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

/** Find the way through all places, after loki has found the streets near them */
void find_route(valhalla::thor::thor_worker_t &thor, valhalla::Api &api) {
    auto &locations = *api.mutable_options()->mutable_locations();
    const int last = locations.size() - 1;
    std::vector<StopStreets> stops;
    for (int i = 1; i < last; i++) stops.emplace_back(*locations.Mutable(i));

    /* Go to another point if the streets at the place can't be reached, or can't be left */
    const auto change = [&](int number, bool arrive) {
        if (number < 1 || number >= last) return false;
        valhalla::Location &location = *locations.Mutable(number);
        const auto &streets = location.correlation().edges();
        const bool connected = std::any_of(streets.begin(), streets.end(), [&](const valhalla::PathEdge &edge) {
            return arrive ? std::cmp_greater_equal(edge.inbound_reach(), location.minimum_inbound_reachability())
                          : std::cmp_greater_equal(edge.outbound_reach(), location.minimum_outbound_reachability());
        });
        return !connected && stops[number - 1].useNext(location);
    };
    while (true) {
        try {
            thor.route(api);
            return;
        } catch (const valhalla::valhalla_exception_t &error) {
            if (error.code != no_route) throw;
            /* the parts before the one without a route are there already */
            const int part = api.trip().routes().empty() ? 0 : api.trip().routes(0).legs_size();
            const bool start = change(part, false);
            const bool destination = change(part + 1, true);
            if (!start && !destination) throw;
        }
        thor.cleanup();
        api.clear_trip();
    }
}

void read_trip(const valhalla::Trip &trip, RouteEngine::Result &result) {
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        const auto line = valhalla::midgard::decode<std::vector<valhalla::midgard::PointLL>>(leg.shape());
        if (!line.empty() && !result.line.empty()) {
            /* better no route than one with a gap */
            const auto &[lat, lng] = result.line.back();
            if (line.front().Distance({lng, lat}) > 5) throw std::runtime_error("The parts of the route don't meet");
        }
        for (const auto &point : line) {
            const RouteEngine::Coordinate coordinate(point.lat(), point.lng());
            /* the end of a leg is also the start of the next one */
            if (result.line.empty() || result.line.back() != coordinate) result.line.push_back(coordinate);
        }
        for (const valhalla::TripLeg::Node &node : leg.node()) {
            if (!node.has_edge()) continue;
            result.length += static_cast<double>(node.edge().length_km()) * 1000;
            if (node.edge().name().empty()) continue;
            const std::string &name = node.edge().name(0).value();
            if (result.streets.empty() || result.streets.back() != name) result.streets.push_back(name);
        }
        if (!leg.node().empty()) result.duration += leg.node().rbegin()->cost().elapsed_cost().seconds();
    }
}

}  // namespace

/** The two parts of Valhalla that are needed: loki finds the streets near the places, and thor the way between them.
 * Its instructions aren't used, so odin isn't there: it would load its texts in all languages for the first route. */
struct RouteEngine::Workers {
    explicit Workers(const boost::property_tree::ptree &config, std::span<const RoutingTile> tiles)
        : reader(std::make_shared<TileReader>(config.get_child("mjolnir"), tiles)),
          loki(config, reader),
          thor(config, reader) {}

    std::shared_ptr<TileReader> reader;
    valhalla::loki::loki_worker_t loki;
    valhalla::thor::thor_worker_t thor;
};

RouteEngine::RouteEngine(std::span<const RoutingTile> tiles)
    : m_workers(std::make_unique<Workers>(make_configuration(), tiles)) {}

RouteEngine::~RouteEngine() = default;

RouteEngine::Result RouteEngine::calculate(
    const std::vector<Coordinate> &places, const std::string &costing, const std::atomic<bool> *canceled) {
    const std::function<void()> interrupt = [canceled] {
        if (canceled && canceled->load(std::memory_order_relaxed)) throw Canceled();
    };
    Result ret;
    try {
        valhalla::Api api;
        m_workers->loki.set_interrupt(&interrupt);
        m_workers->thor.set_interrupt(&interrupt);
        interrupt();
        valhalla::ParseApi(make_request(places, costing), valhalla::Options::route, api);
        m_workers->loki.route(api);
        interrupt();
        find_route(m_workers->thor, api);
        read_trip(api.trip(), ret);
        ret.status = Status::Done;
    } catch (const Canceled &) {
        ret.status = Status::Canceled;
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
    m_workers->loki.set_interrupt(nullptr);
    m_workers->thor.set_interrupt(nullptr);
    return ret;
}
