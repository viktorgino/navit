/**
 * @file
 * @brief Counts how often a vehicle is on the right street, see docs/development/building.rst
 *
 * It drives through the invented streets of road_situations.h, and on random ways through real maps. The receivers have
 * the errors of road_drive.h.
 */

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <unordered_map>
#include <vector>

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTextStream>

#include "config_loader.h"
#include "core/package_routing.h"
#include "core/plugin_registry.h"
#include "road_drive.h"
#include "road_quality.h"
#include "road_situations.h"

namespace {

double percentile(std::vector<double> values, double part) {
    if (values.empty()) return NAN;
    std::ranges::sort(values);
    return values[std::min(static_cast<std::size_t>(part * static_cast<double>(values.size())), values.size() - 1)];
}

/** @brief A table of some kinds of places, in the order in which they were added */
class Table {
   public:
    Quality &operator[](const QString &name) {
        const auto found = std::ranges::find(m_rows, name, &std::pair<QString, Quality>::first);
        return found != m_rows.end() ? found->second : m_rows.emplace_back(name, Quality()).second;
    }
    void print(const char *title) const {
        std::printf(
            "\n%-44s %9s %7s | %6s %6s | %6s %5s %5s %5s | %5s %5s\n", title, "seconds", "right", "drives", "routes",
            "leave", "<5 s", "med", "95 %", "10 m", "95 %");
        Quality all;
        for (const auto &[name, quality] : m_rows) {
            print(name, quality);
            all.add(quality);
        }
        print("all", all);
    }

   private:
    std::deque<std::pair<QString, Quality>> m_rows;

    static void print(const QString &name, const Quality &q) {
        std::printf("%-44s %9.0f %6.2f%% |", qPrintable(name), q.seconds, 100. * q.right / std::max(q.seconds, 1e-9));
        if (q.drives)
            std::printf(" %6d %6d |", q.drives, q.newRoutes);
        else
            std::printf(" %6s %6s |", "", "");
        if (q.leaving) {
            const auto quick = std::ranges::count_if(q.noticed, [](double time) { return time <= 5; });
            const auto close = std::ranges::count_if(q.noticedDistance, [](double time) { return time <= 5; });
            std::printf(
                " %6d %4.0f%% %5.1f %5.1f | %4.0f%% %5.1f", q.leaving, 100. * quick / q.leaving,
                percentile(q.noticed, 0.5), percentile(q.noticed, 0.95), 100. * close / q.leaving,
                percentile(q.noticedDistance, 0.95));
        }
        std::printf("\n");
    }
};

struct Options {
    TrackingConfig tracking;
    int seeds = 5;
    bool byReceiver = false, showErrors = false;
    QString only;
    std::vector<double> *times = nullptr;
    QTextStream *traces = nullptr;
};

void situations(const VehicleProfile &profile, Options &options) {
    Table table, receivers;
    unsigned number = 0;
    for (const RoadSituation &situation : RoadSituation::all()) {
        number++;
        if (!QString(situation.name).contains(options.only)) continue;
        const MapCollection maps = situation.maps();
        for (const Receiver &receiver : Receiver::all()) {
            for (int seed = 0; seed < options.seeds; seed++) {
                /* also without a route, except where it is about leaving it */
                for (const bool hasRoute : {true, false}) {
                    if (!canDrive(situation, hasRoute)) continue;
                    const SituationDrive drive(
                        situation, maps, profile, options.tracking, hasRoute, receiver, number * 1000 + seed * 100 + 1,
                        options.times);
                    int routes = 0;
                    for (const RoadDrive::Position &position : drive.positions) {
                        const bool isNewRoute = position.routes > routes && !situation.leaves;
                        if (options.showErrors && (isNewRoute || !position.isRight)) {
                            std::fprintf(
                                stderr,
                                "%s%s, %s, seed %d%s: %.0f m, %.1f s, street %d %d, confidence %.2f, %.0f m off\n",
                                isNewRoute ? "ROUTE " : "", situation.name, receiver.name, seed,
                                hasRoute ? ", route" : "", position.driven, position.time,
                                position.update.matchedItem ? position.update.matchedItem->id_lo : -1,
                                position.update.streetDirection, position.update.confidence,
                                map_distance(
                                    projection_mg, DrivenWay::toPoint(situation.way.at(position.driven).place),
                                    *from_geo(projection_mg, position.fix.coord)));
                        }
                        routes = position.routes;
                    }
                    const Quality &quality = drive.quality;
                    table[situation.name].add(quality);
                    receivers[receiver.name].add(quality);
                    if (options.byReceiver)
                        table[QString("    ") + receiver.name + " / " + situation.name].add(quality);
                }
            }
        }
    }
    table.print("invented streets");
    receivers.print("receiver");
}

/** @brief All streets of a part of a map, to find ways and to know what is beside them */
class Surroundings {
   public:
    struct Street {
        ItemRef item;
        int flags;
        PointList line;
    };

    Surroundings(const Map &map, const CoordRect &area, const VehicleProfile &profile) {
        MapCursor cursor({map}, {.area = area});
        while (MapItem *item = cursor.next()) {
            const std::optional<int> usual = item->type().defaultFlags();
            if (!usual || !profile.road(item->type())) continue;
            const int flags = item->number(attr_flags).value_or(*usual);
            if (!profile.allows(flags, true) && !profile.allows(flags, false)) continue;
            Street street{item->ref(), flags, {}};
            std::ranges::copy(item->coords(), std::back_inserter(street.line));
            if (street.line.size() < 2) continue;
            const int index = static_cast<int>(streets.size());
            streets.push_back(std::move(street));
            const PointList &line = streets.back().line;
            ends[key(line.front())].push_back({index, 1});
            ends[key(line.back())].push_back({index, -1});
            for (std::size_t i = 1; i < line.size(); i++) {
                const Point2i a = line[i - 1], b = line[i];
                for (int x = std::min(a.x, b.x) / size; x <= std::max(a.x, b.x) / size; x++) {
                    for (int y = std::min(a.y, b.y) / size; y <= std::max(a.y, b.y) / size; y++)
                        cells[key({x, y})].push_back({index, static_cast<int>(i)});
                }
            }
        }
    }

    struct End {
        int street, direction;
    };
    const std::vector<End> &from(Point2i place) const {
        static const std::vector<End> none;
        const auto found = ends.find(key(place));
        return found == ends.end() ? none : found->second;
    }

    /** @brief What makes it hard to find the right street at a place of the way */
    const char *kindOf(const DrivenWay &way, double driven) const {
        const DrivenWay::Position place = way.at(driven);
        const Point2i p = DrivenWay::toPoint(place.place);
        const DrivenWay::Street &own = way.streets()[place.street];
        const double unit = 1 / mercator_scale(p.y);
        bool isParallel = false, isBridge = false, hasRamp = false;
        int close = 0;
        const auto found = index.find(own.item);
        const bool isRoundabout = found != index.end() && (streets[found->second].flags & AF_ROUNDABOUT);
        std::vector<int> seen;
        for (int x = p.x / size - 1; x <= p.x / size + 1; x++) {
            for (int y = p.y / size - 1; y <= p.y / size + 1; y++) {
                const auto cell = cells.find(key({x, y}));
                if (cell == cells.end()) continue;
                for (const auto &[street, point] : cell->second) {
                    const Street &other = streets[street];
                    if (way.isRight(other.item, 0, driven, 60)) continue;
                    const Point2i line[] = {other.line[point - 1], other.line[point]};
                    const std::optional<ClosestPoint> closest = closest_point(line, p);
                    if (!closest) continue;
                    const double distance = std::hypot(closest->point.x - p.x, closest->point.y - p.y) * unit;
                    if (distance < 60 && std::ranges::find(seen, street) == seen.end()) {
                        seen.push_back(street);
                        close++;
                    }
                    if (distance > 25) continue;
                    const double angle = std::abs(std::remainder(bearing(line[0], line[1]) - place.heading, 180));
                    if (angle > 25) {
                        isBridge = isBridge || (distance < 5 && closest->point != other.line.front() &&
                                                closest->point != other.line.back());
                        continue;
                    }
                    isParallel = true;
                    hasRamp = hasRamp || other.item.type == type_ramp || own.item.type == type_ramp;
                }
            }
        }
        const bool isMotorway = own.item.type == type_highway_land || own.item.type == type_highway_city ||
                                own.item.type == type_street_n_lanes;
        if (isRoundabout) return "roundabout";
        if (hasRamp) return "slip road beside another road";
        if (isParallel)
            return isMotorway ? "motorway or trunk road, another road beside it" : "street, another one beside it";
        if (isBridge) return "bridge";
        if (isMotorway) return "motorway or trunk road alone";
        return close >= 5 ? "town with many streets" : "street alone";
    }

    void buildIndex() {
        for (std::size_t i = 0; i < streets.size(); i++) index.emplace(streets[i].item, static_cast<int>(i));
    }

    static constexpr int size = 60;
    std::vector<Street> streets;
    std::unordered_map<ItemRef, int, ItemRefHash> index;
    std::unordered_map<quint64, std::vector<End>> ends;
    std::unordered_map<quint64, std::vector<std::pair<int, int>>> cells;

    static quint64 key(Point2i p) {
        return static_cast<quint64>(static_cast<quint32>(p.x)) << 32 | static_cast<quint32>(p.y);
    }
};

/** @brief Leave a route at one of its junctions and go straight on from there */
struct WrongTurn {
    DrivenWay way;
    double leaves = 0;
    const char *kind = "";

    static std::optional<WrongTurn> make(
        const RouteResult &route, const Surroundings &map, const VehicleProfile &profile, unsigned seed) {
        std::mt19937 random(seed);
        const auto isDrivable = [&](const Surroundings::End &end) {
            return profile.allows(map.streets[end.street].flags, end.direction > 0);
        };
        const auto isFast = [](ItemType type) { return type == type_highway_land || type == type_street_n_lanes; };
        for (int attempt = 0; attempt < 60; attempt++) {
            const std::size_t i = random() % std::max<std::size_t>(route.segments.size(), 2);
            if (i + 1 >= route.segments.size()) continue;
            const RouteSegment &before = route.segments[i], &after = route.segments[i + 1];
            if (after.distanceTo < 400) continue;
            /* junctions of motorways are rare on most routes */
            const bool isExit =
                isFast(before.item.type) && (after.item.type == type_ramp || before.branches.size() == 1);
            if (attempt < 40 && !isExit && random() % 3) continue;
            const Point2i node = before.coords.back();
            const int heading = bearing_at_end(before.coords);
            std::vector<Surroundings::End> others;
            for (const Surroundings::End &end : map.from(node)) {
                const ItemRef &item = map.streets[end.street].item;
                if (item != before.item && item != after.item && isDrivable(end)) others.push_back(end);
            }
            if (others.empty()) continue;
            Surroundings::End end = others[random() % others.size()];
            WrongTurn ret;
            for (std::size_t s = 0; s <= i; s++) {
                const RouteSegment &segment = route.segments[s];
                if (before.distanceTo + before.length - segment.distanceTo - segment.length > 1500) continue;
                ret.way.add(
                    {.item = segment.item,
                     .direction = segment.direction,
                     .line = segment.coords,
                     .speed = DrivenWay::usualSpeed(segment.item.type)});
            }
            ret.leaves = ret.way.length();
            int last = heading;
            double angle = 0;
            for (int part = 0; part < 60 && ret.way.length() < ret.leaves + 900; part++) {
                const Surroundings::Street &street = map.streets[end.street];
                PointList line = street.line;
                if (end.direction < 0) std::ranges::reverse(line);
                if (part == 0) angle = std::abs(normalize_angle(bearing_at_begin(line) - heading));
                ret.way.add(
                    {.item = street.item,
                     .direction = end.direction,
                     .line = line,
                     .speed = DrivenWay::usualSpeed(street.item.type)});
                last = bearing_at_end(line);
                std::optional<Surroundings::End> next;
                int best = 100;
                for (const Surroundings::End &other : map.from(line.back())) {
                    if (map.streets[other.street].item == street.item || !isDrivable(other)) continue;
                    PointList ahead = map.streets[other.street].line;
                    if (other.direction < 0) std::ranges::reverse(ahead);
                    const int bend = std::abs(normalize_angle(bearing_at_begin(ahead) - last));
                    if (bend < best) best = bend, next = other;
                }
                if (!next) break;
                end = *next;
            }
            /* the ways around a traffic island aren't different ones */
            double away = 0;
            const std::vector<PointList> lines = route.geometryAhead(route.start());
            for (double d = ret.leaves; d < ret.leaves + 300 && d < ret.way.length(); d += 10) {
                const Point2i p = DrivenWay::toPoint(ret.way.at(d).place);
                double closest = INFINITY;
                for (const PointList &line : lines) {
                    if (const auto c = closest_point(line, p))
                        closest = std::min(closest, map_distance(projection_mg, c->point, p));
                }
                away = std::max(away, closest);
            }
            if (away < 40 || ret.way.length() < ret.leaves + 250) continue;
            const ItemType wrong = [&] {
                for (const DrivenWay::Street &street : ret.way.streets()) {
                    if (street.begin >= ret.leaves - 0.5) return street.item.type;
                }
                return ItemType();
            }();
            if (after.item.type == type_ramp && isFast(wrong))
                ret.kind = "missed exit";
            else if (wrong == type_ramp && isFast(before.item.type))
                ret.kind = "wrong exit";
            else if (angle > 45)
                ret.kind = "wrong turn";
            else
                ret.kind = std::abs(normalize_angle(bearing_at_begin(after.coords) - heading)) > 45
                               ? "straight on instead of a turn"
                               : "wrong way at a fork";
            return ret;
        }
        return std::nullopt;
    }
};

bool realMap(
    const QString &path, const GeoCoord &center, double radius, int trips, const VehicleProfile &profile,
    Options &options) {
    const MapCollection maps =
        MapCollection::open({{.type = QFileInfo(path).isDir() ? "package" : "binfile", .path = path}});
    const std::vector<std::vector<Map>> sources = maps.streetSources();
    const auto source = std::ranges::find_if(sources, [](const auto &group) { return !group.empty(); });
    if (source == sources.end()) return false;
    const Point2i middle = *from_geo(projection_mg, center);
    const int size = static_cast<int>(radius * 1000 * mercator_scale(middle.y));
    const int more = size + 5000;
    Surroundings map(source->front(), {middle.x - more, middle.y - more, middle.x + more, middle.y + more}, profile);
    map.buildIndex();
    std::fprintf(stderr, "%s: %zu streets\n", qPrintable(path), map.streets.size());
    Table table, receivers, turns;
    std::mt19937 random(7);
    const auto place = [&]() -> std::optional<Point2i> {
        for (int i = 0; i < 1000; i++) {
            const Surroundings::Street &street = map.streets[random() % map.streets.size()];
            const Point2i p = street.line.front();
            if (std::abs(p.x - middle.x) > size || std::abs(p.y - middle.y) > size) continue;
            if (street.item.type == type_street_service || street.item.type == type_street_parking_lane) continue;
            return p;
        }
        return std::nullopt;
    };
    const std::span<const Receiver> all = Receiver::all();
    int found = 0;
    for (int attempt = 0; attempt < trips * 5 && found < trips; attempt++) {
        const std::optional<Point2i> from = place(), to = place();
        if (!from || !to || map_distance(projection_mg, *from, *to) < 1500) continue;
        Car first(maps, profile, options.tracking);
        first.router.setPosition(*from, projection_mg, false);
        const RouteWaypoint destination{*to, projection_mg, {}};
        first.router.setDestination(destination, false);
        const std::shared_ptr<const RouteResult> route = first.router.result();
        if (route->segments.size() < 5 || route->totalDistance > 40000) continue;
        const Receiver &receiver = all[found % all.size()];
        const unsigned seed = found + 1;
        found++;
        /* the start of the route can be in the middle of a street */
        const DrivenWay way = DrivenWay::along(*route);
        for (const bool hasRoute : {true, false}) {
            std::unique_ptr<Car> other = hasRoute ? nullptr : std::make_unique<Car>(maps, profile, options.tracking);
            Car &car = other ? *other : first;
            RoadDrive drive(car.tracking, hasRoute ? &car.router : nullptr);
            drive.times = options.times;
            drive.run(way, receiver, seed);
            std::map<QString, Quality> kinds;
            Quality sum;
            int routes = 0;
            for (const RoadDrive::Position &position : drive.positions) {
                const QString kind = map.kindOf(way, position.driven);
                Quality &quality = kinds[kind];
                quality.count(position, receiver);
                sum.count(position, receiver);
                if (hasRoute) quality.drives = 1;
                quality.newRoutes += position.routes - routes;
                if (options.showErrors && (position.routes > routes || !position.isRight)) {
                    const DrivenWay::Position real = way.at(position.driven);
                    const GeoCoord geo = geo_from_mercator(real.place);
                    std::fprintf(
                        stderr, "%s%s trip %d %s %.6f %.6f heading %.0f at %.0f m, %.0f s, fix %.1f m off; %s\n",
                        position.routes > routes ? "ROUTE " : "", hasRoute ? "route" : "free", found, receiver.name,
                        geo.lat, geo.lng, real.heading, position.driven, position.time,
                        map_distance(
                            projection_mg, DrivenWay::toPoint(real.place),
                            *from_geo(projection_mg, position.fix.coord)),
                        qPrintable(kind));
                }
                routes = position.routes;
            }
            if (options.traces && !hasRoute) {
                for (const RoadDrive::Position &position : drive.positions) {
                    *options.traces << found << ';' << receiver.name << ';' << position.time << ';'
                                    << QString::number(position.fix.coord.lat, 'f', 7) << ';'
                                    << QString::number(position.fix.coord.lng, 'f', 7) << ';' << position.fix.speed
                                    << ';' << position.fix.direction << ';' << position.fix.accuracy << ';'
                                    << map.kindOf(way, position.driven) << ';' << position.isRight << ';';
                    for (const DrivenWay::Street &street : way.streets()) {
                        const auto next = &street + 1;
                        const double end =
                            next == way.streets().data() + way.streets().size() ? way.length() : next->begin;
                        if (street.begin > position.driven + drive.tolerance || end < position.driven - drive.tolerance)
                            continue;
                        *options.traces << street.item.id_hi << ' ' << street.item.id_lo << ' ' << street.direction
                                        << ' ';
                    }
                    *options.traces << '\n';
                }
            }
            for (const auto &[kind, quality] : kinds) table[kind].add(quality);
            sum.drives = hasRoute;
            sum.newRoutes = drive.routes();
            receivers[receiver.name].add(sum);
        }
        if (const std::optional<WrongTurn> turn = WrongTurn::make(*route, map, profile, seed)) {
            Car car(maps, profile, options.tracking);
            car.router.setPosition(*from, projection_mg, false);
            car.router.setDestination(destination, false);
            RoadDrive drive(car.tracking, &car.router);
            drive.times = options.times;
            drive.afterNewRoute = 1;
            drive.run(turn->way, receiver, seed);
            Quality quality;
            for (const RoadDrive::Position &position : drive.positions) {
                quality.count(position, receiver);
            }
            countLeaving(quality, turn->way, turn->leaves, *route, drive);
            turns[turn->kind].add(quality);
            if (options.showErrors && quality.leaving && quality.noticedDistance.back() > 5) {
                const GeoCoord geo = geo_from_mercator(turn->way.at(turn->leaves).place);
                std::fprintf(
                    stderr, "LATE %.1f s, %.1f s: %s, trip %d, %s at %.6f %.6f\n", quality.noticed.back(),
                    quality.noticedDistance.back(), turn->kind, found, receiver.name, geo.lat, geo.lng);
            }
        }
    }
    table.print(qPrintable(QFileInfo(path).fileName() + ", following a way"));
    receivers.print("receiver");
    turns.print("leaving the route");
    return found > 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription("Counts how often a vehicle is on the right street");
    parser.addHelpOption();
    const QCommandLineOption map("map", "Drive in a real map, too: a binfile or the folder of a package", "path");
    const QCommandLineOption center(
        "center", "Where the ways are, latitude and longitude", "lat,lng", "51.5135,-3.2280");
    const QCommandLineOption radius("radius", "How far from there in km", "km", "10");
    const QCommandLineOption trips("trips", "How many ways in the real map", "number", "60");
    const QCommandLineOption seeds("seeds", "How often each invented way is driven with each receiver", "number", "5");
    const QCommandLineOption byReceiver("by-receiver", "Also show each receiver on each invented way");
    const QCommandLineOption only("only", "Only the invented ways with this text in their names", "text");
    const QCommandLineOption errors("errors", "Show each position on a wrong street of a real map");
    const QCommandLineOption single("single-positions", "Only look at the last position, like Navit did before");
    const QCommandLineOption traces("traces", "Write the positions in a real map to a file", "file");
    parser.addOptions({map, center, radius, trips, seeds, byReceiver, only, errors, single, traces});
    parser.process(app);

    NavitVehicleProfilesConfig config;
    if (!ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, nullptr))
        return 1;
    const std::vector<VehicleProfile> profiles = VehicleProfile::fromConfig(config);
    const auto car = std::ranges::find(profiles, "car", &VehicleProfile::name);
    if (car == profiles.end()) return 1;

    std::vector<double> times;
    Options options;
    options.seeds = parser.value(seeds).toInt();
    options.byReceiver = parser.isSet(byReceiver);
    options.only = parser.value(only);
    options.showErrors = parser.isSet(errors);
    options.times = &times;
    options.tracking.useHistory = !parser.isSet(single);
    QFile file(parser.value(traces));
    QTextStream stream(&file);
    if (parser.isSet(traces)) {
        if (!file.open(QIODevice::WriteOnly)) return 1;
        options.traces = &stream;
    }
    const auto showTimes = [&] {
        std::printf(
            "time for a position: median %.1f us, 95 %% %.1f us, 99 %% %.1f us, longest %.1f us\n",
            percentile(times, 0.5), percentile(times, 0.95), percentile(times, 0.99), percentile(times, 1));
        times.clear();
    };
    if (options.seeds > 0) {
        situations(*car, options);
        showTimes();
    }
    if (parser.isSet(map)) {
        for (const char *plugin : {"map_binfile", "map_pmtiles", "routing_valhalla"})
            PluginRegistry::instance().add(plugin);
        const QStringList place = parser.value(center).split(',');
        for (const QString &path : parser.values(map)) {
            const GeoCoord at{place.value(0).toDouble(), place.value(1).toDouble()};
            if (!realMap(path, at, parser.value(radius).toDouble(), parser.value(trips).toInt(), *car, options)) {
                std::fprintf(stderr, "No ways found in %s\n", qPrintable(path));
                return 1;
            }
            showTimes();
        }
    }
    return 0;
}
