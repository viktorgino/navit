#include "drive_times.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <vector>

#include "core/nmea.h"
#include "navit_fixture.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_rhi_item.h"
#include "renderer3d/map_tile_manager.h"
#include "road_drive.h"
#include "town_map.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

UsedResources UsedResources::now() {
    UsedResources ret;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
        ret.memory = static_cast<double>(counters.WorkingSetSize) / 1048576;
        ret.highest = static_cast<double>(counters.PeakWorkingSetSize) / 1048576;
    }
    FILETIME created, ended, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) {
        const auto seconds = [](const FILETIME &time) {
            return static_cast<double>((quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 1e7;
        };
        ret.processor = seconds(kernel) + seconds(user);
    }
#else
    rusage usage{};
    if (!getrusage(RUSAGE_SELF, &usage)) {
        const auto seconds = [](const timeval &time) { return static_cast<double>(time.tv_sec) + time.tv_usec / 1e6; };
        ret.processor = seconds(usage.ru_utime) + seconds(usage.ru_stime);
#ifdef Q_OS_LINUX
        ret.highest = static_cast<double>(usage.ru_maxrss) / 1024;
#endif
    }
#ifdef Q_OS_LINUX
    QFile file("/proc/self/statm");
    if (file.open(QIODevice::ReadOnly))
        ret.memory = file.readAll().split(' ').value(1).toDouble() * sysconf(_SC_PAGESIZE) / 1048576;
#endif
#endif
    return ret;
}

/** The whole user interface, like in the program */
static const char *const program_qml = R"(
import QtQuick
import QtQuick.Window
import NavitGUI
Window {
    visible: true
    MainLayout { objectName: "layout"; anchors.fill: parent }
}
)";

namespace {

/** Windows 11 only wakes a program every 10 to 15 ms if nobody can see its windows. It would measure uneven pictures.
 */
void ask_for_exact_timers() {
#if defined(Q_OS_WIN) && defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
#endif
}

/** Lets the program run. QTest::qWait() would sleep for 10 ms again and again, that makes the pictures uneven. */
void run_for(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

/** When the pictures of a window were drawn. The thread that renders tells it. */
class PictureTimes {
   public:
    explicit PictureTimes(QQuickWindow &window) {
        m_timer.start();
        QObject::connect(
            &window, &QQuickWindow::afterRendering, &window,
            [this] {
                std::lock_guard lock(m_mutex);
                m_times.push_back(static_cast<double>(m_timer.nsecsElapsed()) / 1e6);
            },
            Qt::DirectConnection);
    }
    /** In milliseconds, since the last call */
    std::vector<double> take() {
        std::lock_guard lock(m_mutex);
        return std::exchange(m_times, {});
    }

   private:
    QElapsedTimer m_timer;
    std::mutex m_mutex;
    std::vector<double> m_times;
};

QQuickItem *find_map(const QQuickWindow &window) {
    const QList<QQuickItem *> items = window.findChildren<QQuickItem *>();
    const auto it =
        std::ranges::find_if(items, [](const QQuickItem *item) { return qobject_cast<const MapRhiItem *>(item); });
    return it == items.end() ? nullptr : (*it)->parentItem();
}

/** One position per second on the route, as a real receiver would tell them */
bool write_track(const QString &name, const RouteResult &route, const DriveOptions &options) {
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const DrivenWay way = DrivenWay::along(route);
    if (way.length() < 10) return false;
    std::vector<double> limits = way.speeds(1);
    if (options.jam) {
        for (double &limit : limits) limit = std::min(limit, 5 / 3.6);
    }
    PositionRecord record;
    record.fix = {.valid = true, .timestampSecs = 1'718'966'400};
    double driven = 0, speed = 0;
    if (options.motorway) {
        /* where it is fast for the next kilometer, it already has this speed */
        const auto fast = std::ranges::search_n(
            limits, std::min<int>(1000, static_cast<int>(limits.size()) / 2), 25, std::ranges::greater_equal());
        if (fast.empty()) return false;
        driven = static_cast<double>(fast.begin() - limits.begin());
        speed = *fast.begin();
    }
    while (driven < way.length() - 1) {
        const DrivenWay::Position position = way.at(driven);
        record.fix.coord = geo_from_mercator(position.place);
        record.fix.speed = speed * 3.6;
        record.fix.direction = position.heading;
        record.fix.timestampSecs++;
        file.write(to_nmea(record));
        if (options.parked) return true;
        for (int i = 0; i < 20; i++) {
            const double limit = limits[std::min(static_cast<std::size_t>(driven), limits.size() - 1)];
            speed = std::clamp(limit, std::max(speed - 0.2, 0.), speed + 0.1);
            driven += speed / 20;
        }
    }
    return true;
}

struct Line {
    double seconds = 0;
    std::vector<double> times; /**< Of the pictures */
    int pictures = 0;          /**< Of the map */
    QSize size;                /**< Of the window in pixels. It isn't always the one that was asked for. */
    QString graphics;          /**< The driver says what draws them */
    UsedResources before, after;

    void print(const DriveOptions &options) const {
        std::vector<double> steps;
        for (std::size_t i = 1; i < times.size(); i++) steps.push_back(times[i] - times[i - 1]);
        std::ranges::sort(steps);
        const auto part = [&](double p) {
            return steps.empty() ? 0 : steps[static_cast<std::size_t>((steps.size() - 1) * p)];
        };
        std::printf(
            "%-8s %-8s %4d x %-4d  %5.1f  %5.1f   %5.1f %5.1f %5.1f   %5.1f   %4.0f %4.0f   %s\n",
            options.preset.isEmpty() ? "auto" : qPrintable(options.preset), qPrintable(options.name), size.width(),
            size.height(), pictures / seconds, static_cast<double>(times.size()) / seconds, part(0.05), part(0.5),
            part(0.95), 100 * (after.processor - before.processor) / seconds, after.memory, after.highest,
            qPrintable(graphics));
        std::fflush(stdout);
    }
};

}  // namespace

void DriveOptions::printHead() {
    std::printf(
        "preset   drive    size         pictures/s     ms between them    processor  memory      drawn by\n"
        "                                 map window       5%%  half   95%%       %%      MB, at most\n");
}

QString measure_drive(const DriveOptions &options) {
    ask_for_exact_timers();
    QTemporaryDir folder;
    const QString track = folder.filePath("drive.nmea");
    NavitFixture navit;
    navit.changeConfig = [&](QJsonObject &config) {
        QJsonArray plugins = config["plugins"].toArray();
        for (const char *name : {"map_package", "routing_valhalla", "vehicle_file"})
            plugins.append(QJsonObject{{"path", name}, {"active", true}});
        config["plugins"] = plugins;
        config["default_layout"] = options.night ? "Car-dark" : "Car-Modern";
        config["auto_switch"] = false;
        /* the search can't cover the map while the vehicle drives otherwise */
        if (options.covered) config["driving_restrictions"] = QJsonObject{{"enabled", false}};
        QJsonObject performance{{"preset", options.preset.isEmpty() ? QStringLiteral("auto") : options.preset}};
        for (const QString &value : options.performance) {
            const QString text = value.section('=', 1);
            performance[value.section('=', 0, 0)] =
                text == "true" || text == "false" ? QJsonValue(text == "true") : QJsonValue(text.toDouble());
        }
        config["performance"] = performance;
        config["vehicle"] = QJsonArray{
            QJsonObject{
                {"name", "Nothing"},
                {"profilename", "car"},
                {"enabled", true},
                {"active", true},
                {"follow", 1},
                {"source", "demo://"}},
            QJsonObject{
                {"name", "Drive"},
                {"profilename", "car"},
                {"enabled", true},
                {"follow", 1},
                {"on_eof", "stop"},
                {"source", "file:" + track},
                {"interval", 1000 / std::max(options.faster, 1)}}};
    };
    const QFileInfo map(options.map);
    const QString error =
        options.map.isEmpty()
            ? navit.start(TownMap().data())
            : navit.start(options.map.contains('*') || map.isDir() ? "package" : "binfile", map.absoluteFilePath());
    if (!error.isEmpty()) return error;
    /* pictures at the speed of the screen, unlike in the tests */
    qunsetenv("QT_D3D_NO_VBLANK_THREAD");
    qunsetenv("QT_D3D_MAX_FRAME_LATENCY");
    const auto stop = [&](const QString &reason) {
        navit.stop();
        return reason;
    };

    navit.engine().loadData(program_qml);
    auto *window = qobject_cast<QQuickWindow *>(navit.engine().rootObjects().value(0));
    if (!window) return stop("The user interface can't be loaded");
    window->resize(options.size);
    QQuickItem *view = find_map(*window);
    if (!view) return stop(DriveOptions::no_graphics);
    auto *tiles = view->property("tileManager").value<MapTileManager *>();
    MapRhiItem *scene = view->findChild<MapRhiItem *>();

    /* the route, and the drive on it */
    const auto place = [](const GeoCoord &geo) {
        const QPoint p = mercator_from_geo(geo).toPoint();
        return pcoord{projection_mg, p.x(), p.y()};
    };
    std::shared_ptr<const RouteResult> route;
    CoreThread::run(
        [&] {
            pcoord from = place(options.from), to = place(options.to);
            navit.navit().set_position(&from);
            navit.navit().set_destination(&to, "Destination", 1);
            navit.navit().startTrip();
        },
        true);
    const bool found = QTest::qWaitFor(
        [&] {
            bool done = false;
            CoreThread::run(
                [&] {
                    const RouteState state = navit.navit().get_route()->state();
                    done = state.status == RouteStatus::Done || state.status == RouteStatus::NotFound;
                    route = state.route;
                },
                true);
            return done;
        },
        120000);
    if (!found || !route || route->segments.empty()) return stop("There is no route");
    if (!write_track(track, *route, options)) return stop("The drive can't be written");
    /* the panel with the routes is open now */
    QTest::qWait(500);
    navit.navit().setVehicle("Drive");
    view->setProperty("pitch", 45);
    view->setProperty("orientation", -1);
    view->setProperty("followVehicle", true);
    view->setProperty("autoZoom", true);
    window->findChild<QQuickItem *>("layout")->setProperty("state", options.covered ? "searchDrawerSearchActive" : "");
    /* the first tiles and the way to the vehicle */
    QTest::qWait(5000);
    if (!options.covered)
        (void)QTest::qWaitFor([&] { return tiles->visibleTiles() > 0 && !tiles->pendingTiles(); }, 20000);

    PictureTimes times(*window);
    Line line;
    QElapsedTimer clock;
    if (options.every > 0) {
        const auto print = [&](const QString &when) {
            const UsedResources used = UsedResources::now();
            std::printf(
                "%-14s %4.0f MB, at most %4.0f, tiles %3.0f\n", qPrintable(when), used.memory, used.highest,
                tiles->megabytes());
            std::fflush(stdout);
        };
        print("started");
        clock.start();
        while (clock.elapsed() < options.seconds * 1000) {
            run_for(options.every * 1000);
            print(QString("%1 min").arg(clock.elapsed() / 6e4 * options.faster, 0, 'f', 0));
        }
        /* the whole country, and back to the streets */
        view->setProperty("followVehicle", false);
        view->setProperty("autoZoom", false);
        auto *camera = view->property("controller").value<MapCameraController *>();
        for (const double zoom : {10., 5.5, 10., 16.}) {
            camera->setZoomLevel(zoom);
            run_for(1000);
            (void)QTest::qWaitFor([&] { return !tiles->pendingTiles(); }, 20000);
            run_for(1000);
            print(QString("zoom level %1").arg(zoom));
        }
    }
    else {
        line.before = UsedResources::now();
        const quint64 first = scene->pictureCount();
        times.take();
        clock.start();
        run_for(options.seconds * 1000);
        line.seconds = clock.nsecsElapsed() / 1e9;
        line.pictures = static_cast<int>(scene->pictureCount() - first);
        line.times = times.take();
        line.after = UsedResources::now();
        line.size = window->size() * window->effectiveDevicePixelRatio();
        const Performance &performance = navit.navit().getPerformance();
        const DeviceInfo device = performance.device();
        line.graphics = device.graphics;
        line.print(options);
        if (line.size != options.size)
            std::printf(
                "The window has this size instead of %d x %d, the system has decided that.\n", options.size.width(),
                options.size.height());
        if (options.preset.isEmpty()) {
            const PresetChoice choice = performance.automaticChoice();
            std::printf(
                "\"auto\" is \"%s\" on this device because %s: %d MB of memory, %d cores, %s\n",
                qPrintable(to_string(choice.preset)), qPrintable(choice.reason), device.memory_mb, device.cores,
                qPrintable(device.graphics));
        }
        std::fflush(stdout);
    }
    if (!options.picture.isEmpty()) window->grabWindow().save(options.picture);
    return stop({});
}
