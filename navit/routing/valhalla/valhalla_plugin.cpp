#include "valhalla_plugin.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <utility>

#include <QFileInfo>
#include <QHash>

#include "core/geometry.h"
#include "core/logging.h"
#include "core/mapped_file.h"
#include "core/translations.h"
#include "route_engine.h"
#include "street_driver.h"
#include "tile_index.h"

namespace {

/** The names of the profiles in the manifest of a package, and in Valhalla */
const QHash<QString, std::string> costings{
    {"car", "auto"}, {"truck", "truck"}, {"motorcycle", "motorcycle"}, {"moped", "motor_scooter"},
    {"bus", "bus"},  {"taxi", "taxi"},   {"bicycle", "bicycle"},       {"pedestrian", "pedestrian"}};

QString message(TileIndexError error) {
    switch (error) {
        case TileIndexError::NoIndex:
            return Translations::translate("This is not a file with routing data.");
        case TileIndexError::TooManyTiles:
            return Translations::translate("The routing data is too large.");
        case TileIndexError::DamagedIndex:
        case TileIndexError::DamagedTile:
            return Translations::translate("The routing data is damaged.");
        case TileIndexError::OtherVersion:
            return Translations::translate("The routing data is for another version of Navit.");
        case TileIndexError::OtherDataset:
            return Translations::translate("The routing data doesn't belong to this map.");
    }
    return {};
}

RoutingAnswer failed(const QString &error) {
    RoutingAnswer ret;
    ret.error = error;
    return ret;
}

class ValhallaRoutingData : public NavitRoutingData {
   public:
    ValhallaRoutingData(std::unique_ptr<MappedFile> file, TileIndex index, QStringList profiles)
        : m_file(std::move(file)),
          m_index(std::move(index)),
          m_profiles(std::move(profiles)),
          m_streets(m_index.tiles) {}

    const MapDriver *streets() const override { return &m_streets; }

    std::vector<DirectedStreet> streetsAfter(const DirectedStreet &street) const override {
        std::vector<DirectedStreet> ret;
        std::ranges::transform(m_streets.tiles().streetsAfter(directionOf(street)), std::back_inserter(ret), &streetOf);
        return ret;
    }

    RoutingDataInfo info() const override {
        return {QString::fromStdString(m_index.version), m_index.dataset, static_cast<int>(m_index.tiles.size())};
    }

    RoutingAnswer calculate(const RoutingQuery &query, const std::atomic<bool> *canceled) override {
        const auto costing = costings.constFind(query.profile);
        if (costing == costings.constEnd() || !m_profiles.contains(query.profile))
            return failed(Translations::translate("There is no routing data for this vehicle."));
        if (query.places.size() < 2)
            return failed(Translations::translate("The route needs a start and a destination."));
        /* Valhalla ends with an error if the file vanishes while it searches. But a moment later, when it reads the
         * lines of the streets for its answer, it can crash. So it must not start without the file. */
        const auto gone = [] { return failed(Translations::translate("The routing data can't be read any more.")); };
        if (m_file->hasFailed() || !QFileInfo::exists(m_file->path())) return gone();

        try {
            const bool has_engine = query.profile != "bicycle" && query.profile != "pedestrian";
            RouteEngine::Request request{
                .costing = *costing,
                .shortest = query.shortest,
                .starts = starts(query),
                .heading = query.heading,
                .avoid = avoid(query),
                .extra = extraCosts(query),
                .clock = clock(query),
                .through = query.through,
                .accepted = accepted(query)};
            for (const GeoCoord &place : query.places) request.places.emplace_back(place.lat, place.lng);
            std::unique_ptr<RouteEngine> engine = takeEngine();
            RouteEngine::Result result;
            /* For bicycles and pedestrians, Valhalla can only forbid the unpaved streets, but they are better than no
             * route */
            for (const bool allow_unpaved : {has_engine || !query.avoid.testFlag(RoadKind::Unpaved), true}) {
                request.options = options(query, allow_unpaved);
                result = engine->calculate(request, [this, canceled] {
                    /* without its data it would look for a way through zeros */
                    return m_file->hasFailed() || (canceled && canceled->load(std::memory_order_relaxed));
                });
                using enum RouteEngine::Status;
                if (m_file->hasFailed() || allow_unpaved || (result.status != NoRoute && result.status != NoStreet))
                    break;
            }
            giveBack(std::move(engine));
            RoutingAnswer ret = answer(result);
            /* the router and the interface must not get something that was made of it */
            if (m_file->hasFailed()) return gone();
            return ret;
        } catch (const std::exception &error) {
            /* when the engine is created, or there isn't enough memory */
            qCWarning(lcRoute) << "Valhalla:" << error.what();
            return failed(Translations::translate("The route can't be calculated."));
        }
    }

   private:
    std::unique_ptr<MappedFile> m_file; /**< The tiles are in its memory, so it has to be destroyed last */
    const TileIndex m_index;
    const QStringList m_profiles;
    const StreetDriver m_streets;
    std::mutex m_mutex;
    /** Only one is kept: each of them has the memory that its longest route needed */
    std::unique_ptr<RouteEngine> m_idle;

    std::unique_ptr<RouteEngine> takeEngine() {
        {
            const std::lock_guard lock(m_mutex);
            if (m_idle) return std::move(m_idle);
        }
        return std::make_unique<RouteEngine>(m_index.tiles);
    }

    void giveBack(std::unique_ptr<RouteEngine> engine) {
        const std::lock_guard lock(m_mutex);
        std::swap(m_idle, engine);
    }

    /** The highest speed of the vehicle. Valhalla takes its usual one instead of a value that is out of range. */
    static std::string speed(const RoutingQuery &query) {
        if (query.profile == "bicycle")
            return std::format(R"(,"cycling_speed":{})", std::clamp(query.top_speed, 5, 60));
        if (query.profile == "pedestrian")
            return std::format(R"(,"walking_speed":{})", std::clamp(query.top_speed, 1, 25));
        const bool is_moped = query.profile == "moped";
        /* without the second one it would avoid all roads where others are faster */
        return std::format(
            R"(,"top_speed":{},"speed_penalty_factor":0)",
            std::clamp(query.top_speed, is_moped ? 20 : 10, is_moped ? 120 : 140));
    }

    /** Of the costing, as JSON */
    static std::string options(const RoutingQuery &query, bool allow_unpaved) {
        std::string ret = std::format(R"({{"exclude_unpaved":{})", !allow_unpaved);
        if (query.top_speed > 0) ret += speed(query);
        /* Not "shortest", because that ignores all of the other wishes, and its costs are meters instead of seconds.
         * With a bit of the time the routes in Wales are as short, and have a fifth less instructions than with 1.
         * Bicycles and pedestrians don't have it. */
        if (query.shortest) ret += R"(,"use_distance":0.95)";
        /* see avoid() for vehicles with an engine */
        if ((query.profile == "bicycle" || query.profile == "pedestrian") && query.avoid.testFlag(RoadKind::Ferry))
            ret += R"(,"use_ferry":0,"use_rail_ferry":0)";
        /* Valhalla takes the usual size of the profile instead of one that is above its limit, so a very heavy vehicle
         * would be allowed on all bridges */
        const std::tuple<const char *, double, double> sizes[] = {
            {"height", query.height, 10},
            {"width", query.width, 10},
            {"length", query.length, 50},
            {"weight", query.weight, 100},
            {"axle_load", query.axle_weight, 40}};
        for (const auto &[name, size, limit] : sizes) {
            if (size > 0) ret += std::format(R"(,"{}":{:.2f})", name, std::min(size, limit));
        }
        return ret + '}';
    }

    static RouteEngine::Avoid avoid(const RoutingQuery &query) {
        const auto factor = [options = RouteOptions{query.avoid}](RoadKind kind) {
            return static_cast<float>(options.costFactor(kind));
        };
        return {
            .toll = factor(RoadKind::Toll),
            .motorway = factor(RoadKind::Motorway),
            .ferry = factor(RoadKind::Ferry),
            .unpaved = factor(RoadKind::Unpaved)};
    }

    RouteEngine::ExtraCosts extraCosts(const RoutingQuery &query) const {
        const auto part = [](int percent) { return static_cast<float>(percent) / 100; };
        RouteEngine::ExtraCosts ret{
            .others = part(query.extra.others), .leaving = static_cast<float>(query.extra.leaving)};
        ret.edges.reserve(query.extra.streets.size());
        for (const RoutingQuery::ExtraCosts::Street &street : query.extra.streets) {
            if (const auto edge = m_streets.tiles().edgeOf(directionOf(street.street)))
                ret.edges.emplace_back(*edge, part(street.percent));
        }
        return ret;
    }

    static RoadClock clock(const RoutingQuery &query) {
        std::vector<RoadClock::Offset> offsets;
        for (const RoutingClock::Offset &offset : query.clock.offsets) offsets.push_back({offset.from, offset.seconds});
        return {query.clock.departure, std::move(offsets)};
    }

    /** One direction of each street */
    std::vector<std::uint64_t> accepted(const RoutingQuery &query) const {
        std::vector<std::uint64_t> ret;
        for (const ItemId &street : query.accepted) {
            for (const int direction : {1, -1}) {
                const auto edge = m_streets.tiles().edgeOf(directionOf({street, direction}));
                if (!edge) continue;
                ret.push_back(*edge);
                break;
            }
        }
        return ret;
    }

    /** The places on the streets of the vehicle that are the closest ones to it */
    std::vector<RouteEngine::Start> starts(const RoutingQuery &query) const {
        std::vector<RouteEngine::Start> ret;
        const std::optional<Point2i> position = from_geo(projection_mg, query.places.front());
        if (!position) return ret;
        std::vector<StreetTiles::Coordinate> coordinates;
        for (const RoutingQuery::Start &start : query.starts) {
            const StreetTiles::Direction direction = directionOf(start.street);
            const std::optional<std::uint64_t> edge = m_streets.tiles().edgeOf(direction);
            const std::optional<TileStreet> street = m_streets.tiles().find(direction.street);
            if (!edge || !street || !StreetTiles::readLine(*street, coordinates)) continue;
            PointList line;
            for (const auto &[lat, lng] : coordinates) line.push_back(*from_geo(projection_mg, {lat, lng}));
            const std::optional<ClosestPoint> closest = closest_point(line, *position);
            const double length = polyline_length(projection_mg, line);
            if (!closest || length <= 0) continue;
            const double before =
                polyline_length(projection_mg, std::span(line).first(static_cast<std::size_t>(closest->segment) + 1)) +
                map_distance(projection_mg, line[static_cast<std::size_t>(closest->segment)], closest->point);
            const double part = std::clamp(before / length, 0., 1.);
            const GeoCoord place = to_geo(projection_mg, closest->point);
            ret.push_back(
                {.edge = *edge,
                 .begin = direction.direction > 0 ? part : 1 - part,
                 .place = {place.lat, place.lng},
                 .cost = start.cost});
        }
        return ret;
    }

    static StreetTiles::Direction directionOf(const DirectedStreet &street) {
        return {StreetDriver::streetOf(street.street), street.direction};
    }
    static DirectedStreet streetOf(const StreetTiles::Direction &direction) {
        return {StreetDriver::idOf(direction.street), direction.direction};
    }

    static std::optional<StreetHours> hours(const RouteEngine::Edge &edge) {
        if (!edge.closure) return std::nullopt;
        return StreetHours{edge.closure->active, edge.closure->from, edge.closure->to, edge.closure->opened};
    }

    static Signpost sign(const RouteEngine::Sign &sign) {
        Signpost ret{.exit = QString::fromStdString(sign.exit)};
        for (const std::string &number : sign.roads) ret.roads.push_back({.text = QString::fromStdString(number)});
        for (const std::string &place : sign.places) ret.places.push_back(QString::fromStdString(place));
        return ret;
    }

    RoutingAnswer answer(const RouteEngine::Result &result) const {
        RoutingAnswer ret;
        switch (result.status) {
            case RouteEngine::Status::Done:
                ret.status = RoutingAnswer::Status::Done;
                break;
            case RouteEngine::Status::Canceled:
                ret.status = RoutingAnswer::Status::Canceled;
                return ret;
            case RouteEngine::Status::NoStreet:
                return failed(Translations::translate("There is no street near the vehicle or the destination."));
            case RouteEngine::Status::NoRoute:
                return failed(Translations::translate("There is no route to the destination."));
            case RouteEngine::Status::TooFar:
                return failed(Translations::translate("The destination is too far away for this vehicle."));
            case RouteEngine::Status::Failed:
                qCWarning(lcRoute) << "Valhalla:" << result.error.c_str();
                return failed(Translations::translate("The route can't be calculated."));
        }
        ret.length = result.length;
        ret.duration = result.duration;
        ret.leftOut = result.leftOut;
        ret.streets.reserve(result.edges.size());
        for (const RouteEngine::Edge &edge : result.edges) {
            const std::optional<StreetTiles::Direction> street = m_streets.tiles().streetOf(edge.id);
            if (!street) {
                qCWarning(lcRoute) << "The route has something that isn't a street:" << edge.id;
                return failed(Translations::translate("The route can't be calculated."));
            }
            ret.streets.push_back(
                {.street = streetOf(*street),
                 .begin = edge.begin,
                 .end = edge.end,
                 .leg = edge.leg,
                 .duration = edge.duration,
                 .waiting = edge.waiting,
                 .cost = edge.cost,
                 .destination = QString::fromStdString(edge.towards),
                 .hours = hours(edge),
                 .sign = sign(edge.sign),
                 .lanes = edge.lanes});
        }
        return ret;
    }
};

}  // namespace

std::unique_ptr<NavitRoutingData> ValhallaRoutingPlugin::open(const RoutingDataOptions &options, QString *error) {
    const auto fail = [&](const QString &text) {
        qCWarning(lcRoute) << "Can't use the routing data" << options.path << ":" << text;
        if (error) *error = text;
        return nullptr;
    };
    if (!QFileInfo(options.path).isFile())
        return fail(Translations::translate("The file with the routing data is missing."));
    if (QFileInfo(options.path).size() == 0) return fail(message(TileIndexError::NoIndex));
    QString problem;
    std::unique_ptr<MappedFile> file = MappedFile::open(options.path, &problem);
    if (!file) return fail(problem);

    try {
        TileIndex index =
            read_tile_index(file->data(), options.dataset ? std::optional<uint64_t>(*options.dataset) : std::nullopt);
        if (index.error) return fail(message(*index.error));
        return std::make_unique<ValhallaRoutingData>(std::move(file), std::move(index), options.profiles);
    } catch (const std::runtime_error &exception) {
        /* from StreetTiles */
        qCWarning(lcRoute) << exception.what();
        return fail(message(TileIndexError::DamagedTile));
    } catch (const std::exception &exception) {
        return fail(QString::fromLocal8Bit(exception.what()));
    }
}
