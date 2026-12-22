#include "benchmark.h"

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include "config_loader.h"
#include "core/core_thread.h"
#include "core/geometry.h"
#include "core/map_driver.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/tracking.h"
#include "gui/navigationstate.h"
#include "navit.h"
#include "runtime_paths.h"
#ifdef HAVE_QUICK3D
#include "renderer3d/route_geometry.h"
#endif

namespace {

/** Streets that are used by the tracking at each position. It asks for each of them if it is on the route. */
constexpr int nearby_streets = 20;

/**
 * @brief A road without an end in the memory
 *
 * It consists of streets of about 100 m, each one is an item. There is a crossing with a bend and a new name after
 * every tenth of them. The items are counted, because reading them is the most expensive part on a slow disk.
 */
class RoadMap : public MapDriver {
   public:
    static constexpr int street_length = 150; /**< In units of the map, about 100 m */

    explicit RoadMap(int streets) {
        Point2i p = *from_geo(projection_mg, {48, 11});
        for (int i = 0; i < streets; i++) {
            const bool north = i / 10 % 2 == 0;
            const Point2i step = north ? Point2i{0, street_length} : Point2i{street_length, 0};
            const Point2i end{p.x + step.x, p.y + step.y};
            const Point2i middle{p.x + step.x / 2 + (north ? 3 : 0), p.y + step.y / 2 + (north ? 0 : 3)};
            m_streets.push_back({{p, middle, end}, "Street " + std::to_string(i / 10)});
            if (i % 10 == 9) m_streets.push_back({{end, {end.x + step.x, end.y + step.y}}, "Side street"});
            p = end;
        }
    }

    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return std::make_unique<Reader>(*this, selection);
    }

    /** How many items were read again by their id */
    int found() const { return m_found; }

   private:
    struct Street {
        PointList coords;
        std::string name;
    };

    class Reader : public ItemReader {
       public:
        Reader(const RoadMap &map, const std::optional<MapSelection> &selection)
            : ItemReader(&map), m_map(map), m_selection(selection) {}

        Step next() override {
            while (++m_index < static_cast<int>(m_map.m_streets.size())) {
                CoordRect area = CoordRect::at(coords().front());
                area.extend(coords().back());
                if (m_selection && !m_selection->area.intersects(area)) continue;
                setItem();
                return Step::Item;
            }
            return Step::End;
        }

        bool find(ItemId id) override {
            if (id.lo < 0 || id.lo >= static_cast<int>(m_map.m_streets.size())) return false;
            m_index = id.lo;
            setItem();
            m_map.m_found++;
            return true;
        }

        std::span<const Point2i> coords() override { return m_map.m_streets[m_index].coords; }

        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            if (position || (type != attr_any && type != attr_street_name)) return false;
            position = 1;
            result = {attr_street_name, std::string_view(m_map.m_streets[m_index].name)};
            return true;
        }

       private:
        const RoadMap &m_map;
        std::optional<MapSelection> m_selection;
        int m_index = -1;

        void setItem() {
            m_item.type = type_street_3_city;
            m_item.id_lo = m_index;
        }
    };

    std::vector<Street> m_streets;
    mutable std::atomic<int> m_found = 0;
};

const VehicleProfile *car_profile() {
    static const std::vector<VehicleProfile> profiles = [] {
        NavitVehicleProfilesConfig config;
        ConfigLoader::loadVehicleProfiles(NAVIT_TEST_CONFIG_DIR "/navit_vehicleprofiles.json", config, nullptr);
        return VehicleProfile::fromConfig(config);
    }();
    for (const VehicleProfile &profile : profiles) {
        if (profile.name == "car") return &profile;
    }
    return nullptr;
}

/** What is done with each position. Only a part of it, to see where the time is spent. */
struct Fix {
    bool tracking = true; /**< The street is known */
    /** What else than the router uses the position, after the router has got it */
    std::function<void()> after = [] {};
};

/**
 * @brief Drive along a route, and measure what happens for each position
 *
 * The first positions are the same for all lengths, 10 m from each other.
 *
 * @param router Has no destination
 * @param segments The length of the route
 */
QJsonObject drive(Router &router, int segments, bool quick, const Fix &fix) {
    const auto map = std::make_shared<const RoadMap>(segments);
    router.setMapSet(MapSet({Map(map, {})}));
    router.setProfile(car_profile());

    std::vector<TrackingUpdate> positions;
    std::vector<ItemRef> streets;
    PointList road;
    MapCursor cursor({Map(map, {})});
    while (MapItem *item = cursor.next()) {
        if (static_cast<int>(streets.size()) < nearby_streets) streets.push_back(item->ref());
        if (item->text(attr_street_name) == "Side street") continue;
        const PointList coords(item->coords().begin(), item->coords().end());
        for (std::size_t i = 1; i < coords.size(); i++) {
            for (int part = 0; part < 5; part++) {
                TrackingUpdate update;
                update.snappedMapCoord = {
                    coords[i - 1].x + (coords[i].x - coords[i - 1].x) * part / 5,
                    coords[i - 1].y + (coords[i].y - coords[i - 1].y) * part / 5};
                update.matchedItem = item->ref();
                update.streetDirection = 1;
                positions.push_back(update);
            }
        }
        road = coords;
    }
    const int count = quick ? 5 : 100;
    router.setPosition(positions[1].snappedMapCoord, projection_mg, false);
    router.setDestination({road[1], projection_mg, {}}, false);
    const std::shared_ptr<const RouteResult> route = router.result();
    if (route->segments.size() != static_cast<std::size_t>(segments)) return {};

    const int found = map->found();
    QJsonObject ret = Benchmark::measure(count, [&](int i) {
        const TrackingUpdate &position = positions[i + 2];
        for (const ItemRef &street : streets) router.contains(street);
        if (fix.tracking)
            router.setPositionFromTracking(position);
        else
            router.setPosition(position.snappedMapCoord, position.pro);
        fix.after();
        router.destinationReached();
    });
    /* otherwise a new route is being calculated, because the vehicle has left this one */
    const RouteState state = router.state();
    const bool followed = state.status == RouteStatus::Done && state.route == route &&
                          state.progress.remainingDistance < route->totalDistance;
    ret["segments"] = segments;
    ret["map_items"] = static_cast<double>(map->found() - found) / count;
    router.setDestinations({}, false);
    router.setMapSet({});
    return followed ? ret : QJsonObject();
}

/** @brief All of Navit with the readers of the user interface, but without a window. The map isn't drawn. */
class Program {
   public:
    Program() {
        qputenv("NAVIT_USER_DATADIR", m_dir.path().toLocal8Bit());
        qputenv("NAVIT_SHAREDIR", m_dir.path().toLocal8Bit());
        for (const QString &name : QDir(NAVIT_TEST_CONFIG_DIR).entryList({"*.json"}))
            QFile::copy(QString(NAVIT_TEST_CONFIG_DIR "/") + name, m_dir.filePath(name));

        QFile source(NAVIT_TEST_CONFIG_DIR "/navit.json"), file(m_dir.filePath("benchmark.json"));
        if (!source.open(QIODevice::ReadOnly) || !file.open(QIODevice::WriteOnly)) return;
        QJsonObject json = QJsonDocument::fromJson(source.readAll()).object();
        json["speech"] = QJsonObject{{"enabled", false}, {"type", "null"}};
        json["plugins"] = QJsonArray{QJsonObject{{"path", "graphics_qt"}, {"active", true}}};
        json["mapsets"] = QJsonArray{QJsonObject{{"maps", QJsonArray()}}};
        json["traffic"] = QJsonArray();
        file.write(QJsonDocument(json).toJson());
        file.close();

        QDir::setCurrent(m_dir.path());
        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());
        if (!ConfigLoader::loadNavit(file.fileName(), m_config)) return;
        m_navit = std::make_unique<Navit>(m_config);
    }
    ~Program() {
        if (m_navit) m_navit->shutdown();
        m_navit.reset();
        QDir::setCurrent(QDir::tempPath());
    }

    /** @param readers Are created by the function, and are called on the core thread like in the program */
    template <class... Readers>
    QJsonObject drive(int segments, bool quick) {
        if (!m_navit || !m_navit->get_route()) return {};
        const auto readers = std::make_tuple(std::unique_ptr<Readers, CoreObjectDeleter>(new Readers(*m_navit))...);
        std::apply([](const auto &...reader) { (CoreThread::adopt(reader.get()), ...); }, readers);
        QJsonObject ret;
        const Fix fix{.after = [this] { emit m_navit->getSignals().vehicleMoved(); }};
        CoreThread::run([&] { ret = ::drive(*m_navit->get_route(), segments, quick, fix); }, true);
        return ret;
    }

   private:
    QTemporaryDir m_dir;
    NavitConfig m_config;
    std::unique_ptr<Navit> m_navit;
};

}  // namespace

std::vector<Benchmark::Case> Benchmark::gps_fix_cases() {
    std::vector<Case> ret;
    /* there can only be one instance of Navit, and it isn't needed for all cases */
    const auto program = [instance = std::make_shared<std::unique_ptr<Program>>()]() -> Program & {
        if (!*instance) *instance = std::make_unique<Program>();
        return **instance;
    };
    for (const int segments : {100, 1000, 10000}) {
        const auto add = [&](const char *name, std::function<QJsonObject(bool)> run) {
            ret.push_back({QString("gps_fix/%1/%2").arg(name).arg(segments), std::move(run)});
        };
        add("router", [segments](bool quick) {
            Router router;
            return drive(router, segments, quick, {});
        });
        add("router_without_street", [segments](bool quick) {
            Router router;
            return drive(router, segments, quick, {.tracking = false});
        });
        add("navigation", [segments](bool quick) {
            Router router;
            Navigation navigation;
            navigation.setRouter(&router);
            return drive(router, segments, quick, {});
        });
        add("program", [segments, program](bool quick) { return program().drive<NavigationReader>(segments, quick); });
#ifdef HAVE_QUICK3D
        add("program_3d", [segments, program](bool quick) {
            return program().drive<NavigationReader, RouteReader>(segments, quick);
        });
#endif
    }
    return ret;
}
