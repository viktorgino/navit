#include "route_engine.h"

#include <exception>
#include <format>
#include <functional>
#include <sstream>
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
    "thor": {"max_reserved_labels_count_bidir_astar": 200000},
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

std::string make_request(const std::vector<RouteEngine::Coordinate> &places, const std::string &costing) {
    std::string locations;
    for (const auto &[lat, lng] : places) {
        if (!locations.empty()) locations += ',';
        locations += std::format(R"({{"lat":{:.7f},"lon":{:.7f}}})", lat, lng);
    }
    return std::format(R"({{"costing":"{}","locations":[{}],"directions_type":"none"}})", costing, locations);
}

void read_trip(const valhalla::Trip &trip, RouteEngine::Result &result) {
    for (const valhalla::TripLeg &leg : trip.routes(0).legs()) {
        for (const auto &point : valhalla::midgard::decode<std::vector<valhalla::midgard::PointLL>>(leg.shape())) {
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
        m_workers->thor.route(api);
        read_trip(api.trip(), ret);
        ret.status = Status::Done;
    } catch (const Canceled &) {
        ret.status = Status::Canceled;
    } catch (const valhalla::valhalla_exception_t &error) {
        /* the numbers are in src/exceptions.cc */
        ret.error = error.what();
        if (error.code == 171)
            ret.status = Status::NoStreet;
        else if (error.code == 442)
            ret.status = Status::NoRoute;
        else if (error.code == 154)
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
