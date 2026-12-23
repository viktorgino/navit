#include "benchmark.h"

#include <memory>
#include <optional>
#include <tuple>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include "config_loader.h"
#include "core/core_thread.h"
#include "core/geometry.h"
#include "core/navigation.h"
#include "core/router.h"
#include "core/tracking.h"
#include "core/way_ahead.h"
#include "gui/navigationstate.h"
#include "navit.h"
#include "road_map.h"
#include "runtime_paths.h"
#if defined(HAVE_GPU_RENDERER) || defined(HAVE_QUICK3D)
#include "renderer3d/map_route.h"
#endif
#ifdef HAVE_GPU_RENDERER
#include "gpu_fixture.h"
#include "renderer3d/map_rhi_item.h"
#endif

namespace {

/** Streets that are used by the tracking at each position. It asks for each of them if it is on the route. */
constexpr int nearby_streets = 20;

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
    std::function<void(const TrackingUpdate &)> after = [](const TrackingUpdate &) {};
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
    router.setMaps(MapCollection({Map(map, {})}));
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
        fix.after(position);
        router.destinationReached();
    });
    /* otherwise a new route is being calculated, because the vehicle has left this one */
    const RouteState state = router.state();
    const bool followed = state.status == RouteStatus::Done && state.route == route &&
                          state.progress.remainingDistance < route->totalDistance;
    ret["segments"] = segments;
    ret["map_items"] = static_cast<double>(map->found() - found) / count;
    router.setDestinations({}, false);
    router.setMaps({});
    return followed ? ret : QJsonObject();
}

#ifdef HAVE_GPU_RENDERER
/**
 * @brief The view of the map while driving, without its tiles
 *
 * Does everything that is needed to draw it, also the copies for the buffers, but there is no graphics hardware.
 */
class DrivingView : public QObject {
   public:
    /** @return `nullptr` if it isn't possible */
    static std::unique_ptr<DrivingView> create(NavitController *navit) {
        auto ret = std::make_unique<DrivingView>();
        ret->m_gpu = Gpu::create("null");
        if (!navit || !ret->m_gpu) return nullptr;
        ret->m_target = TextureTarget::create(ret->m_gpu->rhi(), {1280, 720});
        if (!ret->m_target) return nullptr;
        ret->m_camera.setViewport({1280, 720});
        ret->m_camera.setZoomLevel(16.4);
        ret->m_camera.changePitch(55);
        ret->m_camera.setFollowVehicle(true);
        ret->m_route.setCamera(&ret->m_camera);
        ret->m_route.setNavit(navit);
        ret->m_item.setCamera(&ret->m_camera);
        ret->m_item.setRoute(&ret->m_route);
        return ret;
    }

    /** Use the next position and draw the first frame after it */
    void moveTo(const NavitVehicleState &vehicle) {
        m_camera.updateVehicle(vehicle);
        m_camera.tick(1 / 60.0);
        m_renderer.setFrame(m_item.frame());
        QRhi *rhi = m_gpu->rhi();
        QRhiCommandBuffer *commands = nullptr;
        if (rhi->beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess) return;
        m_renderer.render(rhi, commands, m_target->target());
        if (rhi->endOffscreenFrame() == QRhi::FrameOpSuccess && !m_route.isEmpty()) m_frames++;
    }

    /** The number of frames that show a route */
    int frames() const { return m_frames; }

   private:
    /* released in the opposite order */
    std::unique_ptr<Gpu> m_gpu;
    std::unique_ptr<TextureTarget> m_target;
    MapRenderer m_renderer;
    MapCameraController m_camera;
    MapRoute m_route;
    MapRhiItem m_item;
    int m_frames = 0;
};
#endif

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
        const Fix fix{.after = [this](const TrackingUpdate &) { emit m_navit->getSignals().vehicleMoved(); }};
        CoreThread::run([&] { ret = ::drive(*m_navit->get_route(), segments, quick, fix); }, true);
        return ret;
    }

#ifdef HAVE_GPU_RENDERER
    /** A position isn't done before the view has drawn a frame with it, that happens on this thread */
    QJsonObject driveWithView(int segments, bool quick) {
        if (!m_navit || !m_navit->get_route()) return {};
        const std::unique_ptr<DrivingView> view = DrivingView::create(NavitController::create(nullptr, nullptr));
        if (!view) return {};
        const std::unique_ptr<NavigationReader, CoreObjectDeleter> reader(new NavigationReader(*m_navit));
        CoreThread::adopt(reader.get());
        const Fix fix{.after = [&](const TrackingUpdate &update) {
            const RouteState state = m_navit->get_route()->state();
            const WayAhead way = find_way_ahead(update.snappedMapCoord, 0, 0, &state, nullptr, {});
            const GeoCoord geo = to_geo(projection_mg, update.snappedMapCoord);
            const NavitVehicleState vehicle{
                .valid = true,
                .position = {.lng = geo.lng, .lat = geo.lat},
                .speed = 50,
                .time = std::chrono::steady_clock::now(),
                .ahead = way.line,
                .progress = way.progress,
                .lead = way.lead};
            emit m_navit->getSignals().vehicleMoved();
            /* after what the core has sent to the view before */
            QMetaObject::invokeMethod(view.get(), [&] { view->moveTo(vehicle); }, Qt::BlockingQueuedConnection);
        }};
        QJsonObject ret;
        QEventLoop loop;
        CoreThread::run([&] {
            ret = ::drive(*m_navit->get_route(), segments, quick, fix);
            QMetaObject::invokeMethod(&loop, &QEventLoop::quit, Qt::QueuedConnection);
        });
        loop.exec();
        return view->frames() == ret["count"].toInt() ? ret : QJsonObject();
    }
#endif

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
#if defined(HAVE_GPU_RENDERER) || defined(HAVE_QUICK3D)
        /* only the part of the core */
        add("program_3d", [segments, program](bool quick) {
            return program().drive<NavigationReader, RouteReader>(segments, quick);
        });
#endif
#ifdef HAVE_GPU_RENDERER
        add("program_with_view", [segments, program](bool quick) { return program().driveWithView(segments, quick); });
#endif
    }
    return ret;
}
