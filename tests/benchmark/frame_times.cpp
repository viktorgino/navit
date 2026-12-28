#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHash>
#include <QProcess>
#include <QSurfaceFormat>
#include <QTest>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

#include "drive_times.h"
#include "navit_fixture.h"
#include "offscreen_view.h"
#include "renderer3d/map_camera_controller.h"
#include "renderer3d/map_route.h"
#include "renderer3d/map_tile_manager.h"
#include "town_map.h"

/** What a program returns to CTest if it can't do its work on this computer */
static constexpr int skipped = 77;

struct FrameTimes {
    double median = 0, slow = 0; /**< In milliseconds, only 5 % of the frames took longer than slow */

    /** @param prepare Called before each frame, its time doesn't count */
    static FrameTimes measure(OffscreenView &view, int frames, const std::function<void()> &prepare) {
        std::vector<double> times;
        for (int i = 0; i < frames + frames / 10; i++) {
            prepare();
            QElapsedTimer timer;
            timer.start();
            view.render(OffscreenView::After::Wait);
            /* the first ones include the time to get ready */
            if (i >= frames / 10) times.push_back(timer.nsecsElapsed() / 1e6);
        }
        std::ranges::sort(times);
        return {.median = times[times.size() / 2], .slow = times[times.size() * 95 / 100]};
    }
};

struct Options {
    QByteArray api;
    int frames = 0;
    GeoCoord center;
    int flight = 0; /**< Seconds */
};

/** What a line of the table is for */
struct MapView {
    const char *name;
    double zoom, pitch;
    bool buildings = true;
};

/**
 * A way of 450 km to the north with as many points as the one from London to Newcastle
 *
 * @param bend How far it gets away from the straight line, in units of the map
 */
static RoutePath long_route(QPointF from, double bend) {
    constexpr int points = 8000;
    constexpr double length = 720000; /* in units of the map at 51.5 degrees */
    RoutePath ret{from};
    for (int i = 1; i <= points; i++) {
        const double part = double(i) / points;
        ret.push_back(from + QPointF(bend * std::sin(3.14159 * part) + 300 * std::sin(i * 0.12), length * part));
    }
    return ret;
}

/** @return Whether everything could be measured */
static bool measure(const Gpu &gpu, const NavitFixture &navit, const Options &options, QSize size, int samples) {
    auto *controller = navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
    const std::unique_ptr<OffscreenView> view = OffscreenView::create(
        gpu, navit.engine(), "qrc:/NavitGUI/MapViewGpu.qml", size,
        {{"navit", QVariant::fromValue(controller)}, {"samples", samples}});
    if (!view) return false;
    auto *camera = view->item()->property("controller").value<MapCameraController *>();
    auto *tiles = view->item()->property("tileManager").value<MapTileManager *>();
    auto *route = view->item()->property("route").value<MapRoute *>();
    const auto measure_view = [&](const MapView &what) {
        view->item()->setProperty("enable3DBuildings", what.buildings);
        camera->setCenter(options.center);
        camera->setZoomLevel(what.zoom);
        camera->changePitch(what.pitch - camera->currentPitch());
        QCoreApplication::processEvents();
        if (!QTest::qWaitFor([&] { return tiles->visibleTiles() > 0 && !tiles->pendingTiles(); }, 120000)) return false;
        if (view->grab().isNull()) return false;
        /* so little that no other tiles are needed */
        double yaw = 0;
        const FrameTimes map = FrameTimes::measure(*view, options.frames, [&] {
            yaw = yaw > 0 ? 0 : 0.01;
            camera->setYaw(yaw);
        });
        view->grab();
        /* the item is still in its texture, which only has to be copied to the window */
        const FrameTimes copy = FrameTimes::measure(*view, options.frames, [&] { view->window()->update(); });
        std::printf(
            "%4d x %-4d  %d samples  %-22s  %8.2f  %8.2f  %8.2f\n", size.width(), size.height(),
            samples > 1 ? samples : 0, what.name, map.median, map.slow, copy.median);
        std::fflush(stdout);
        return true;
    };
    /* what the driver sees, and the map from above */
    if (!measure_view({"driving", 16.4, 55}) || !measure_view({"driving, no buildings", 16.4, 55, false}) ||
        !measure_view({"flat", 16.4, 0}) || !measure_view({"flat, further away", 14, 0}))
        return false;
    const QPointF start = mercator_from_geo(options.center);
    const RoutePath path = long_route(start, 0);
    route->setPaths({path});
    if (!measure_view({"driving, with route", 16.4, 55})) return false;
    if (samples != 4) return true;

    const auto set_layout = [&](const QString &name) {
        controller->setLayout(name);
        return QTest::qWaitFor([&] { return controller->layout() == name && !tiles->pendingTiles(); }, 120000);
    };
    if (!set_layout("Car-dark") || !measure_view({"driving at night", 16.4, 55}) || !set_layout("Car-Modern"))
        return false;

    /* before a long trip: all of it, with the route and with two others to choose */
    route->setPaths({});
    if (!measure_view({"no route", 7, 0})) return false;
    route->setPaths({path});
    if (!measure_view({"1 route", 7, 0})) return false;
    const RouteLines current({path});
    route->setOthers({{{long_route(start, 60000)}, current}, {{long_route(start, -60000)}, current}});
    view->item()->setProperty("showOtherRoutes", true);
    return measure_view({"3 routes", 7, 0});
}

/**
 * A flight over the map as a driver would see it: 60 pictures per second, while the map moves, turns and zooms at once.
 * What the program does between two pictures counts as well, the tiles and labels change all the time.
 *
 * @return Whether it could be measured
 */
static bool measure_flight(const Gpu &gpu, const NavitFixture &navit, const Options &options, QSize size) {
    QElapsedTimer clock;
    clock.start();
    auto *controller = navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
    const std::unique_ptr<OffscreenView> view = OffscreenView::create(
        gpu, navit.engine(), "qrc:/NavitGUI/MapViewGpu.qml", size, {{"navit", QVariant::fromValue(controller)}});
    if (!view) return false;
    auto *camera = view->item()->property("controller").value<MapCameraController *>();
    auto *tiles = view->item()->property("tileManager").value<MapTileManager *>();
    auto *labels = view->item()->property("labelController").value<QObject *>();
    /* streets have been labels like all others in older versions */
    const auto label_count = [&] {
        return labels->property("count").toInt() + labels->property("streetCount").toInt();
    };
    camera->setCenter(options.center);
    camera->setZoomLevel(16);
    QCoreApplication::processEvents();
    if (!QTest::qWaitFor([&] { return tiles->visibleTiles() > 0 && !tiles->pendingTiles(); }, 120000)) return false;
    view->render(OffscreenView::After::Wait);
    const qint64 first_picture = clock.elapsed();
    if (!QTest::qWaitFor([&] { return label_count() > 0; }, 5000)) std::printf("There are no labels\n");
    const qint64 first_labels = clock.elapsed();

    const QPointF start = mercator_from_geo(options.center);
    std::vector<double> work, drawing;
    double count = 0;
    int most = 0;
    QElapsedTimer timer;
    clock.restart();
    const auto process = [&] {
        timer.start();
        QCoreApplication::processEvents();
        return timer.nsecsElapsed() / 1e6;
    };
    const int frames = std::max(options.flight, 1) * 60;
    for (int i = 0; i < frames; i++) {
        const double t = i / 60.;
        timer.start();
        /* about 200 km/h over the streets, with turns, and between a view from far away and one from near by */
        camera->setCenter(geo_from_mercator(start + QPointF(1500 * std::sin(t * 0.09), 1100 * std::sin(t * 0.13))));
        camera->setYaw(60 * std::sin(t * 0.31));
        camera->setZoomLevel(15.8 + 1.2 * std::sin(t * 0.4));
        camera->changePitch(27 + 27 * std::sin(t * 0.23) - camera->currentPitch());
        double busy = timer.nsecsElapsed() / 1e6 + process();
        timer.start();
        view->render(OffscreenView::After::Wait);
        drawing.push_back(timer.nsecsElapsed() / 1e6);
        while (clock.nsecsElapsed() < (i + 1) * 1e9 / 60) {
            busy += process();
            QThread::usleep(200);
        }
        work.push_back(busy);
        count += label_count();
        most = std::max(most, label_count());
    }
    std::ranges::sort(work);
    std::ranges::sort(drawing);
    const auto part = [](const std::vector<double> &times, double p) { return times[(times.size() - 1) * p]; };
    std::printf(
        "%4d x %-4d  events %6.2f %6.2f %6.2f   drawing %6.2f %6.2f %6.2f   labels %4.0f, at most %d   first picture "
        "%lld ms, labels %lld ms   %.0f MB\n",
        size.width(), size.height(), part(work, 0.5), part(work, 0.95), work.back(), part(drawing, 0.5),
        part(drawing, 0.95), drawing.back(), count / frames, most, first_picture, first_labels,
        UsedResources::now().memory);
    std::fflush(stdout);
    return true;
}

/**
 * Everything that helps to choose a preset for a device, in one table
 *
 * Each part is another process. The memory of the others would count as well, and a device without windows can only
 * show one of them at a time. This one only starts them.
 */
static int report(const QStringList &arguments) {
    const auto run = [&](const QStringList &more) {
        QProcess process;
        process.setProcessChannelMode(QProcess::ForwardedChannels);
        process.start(QCoreApplication::applicationFilePath(), arguments + more);
        process.waitForFinished(-1);
        return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : 1;
    };
    int ret = run({});
    const DeviceInfo device = DeviceInfo::detect();
    std::printf("\n%d MB of memory, %d cores. ", device.memory_mb, device.cores);
    std::printf("Drives with the whole program, 100 %% is one core:\n");
    DriveOptions::printHead();
    std::fflush(stdout);
    for (const char *preset : {"low", "medium", "high"}) {
        for (const char *drive : {"parked", "jam", "town", "motorway"})
            ret = std::max(ret, run({"--drive", drive, "--preset", preset, "--no-head"}));
    }
    /* this one also tells the preset that Navit chooses itself */
    ret = std::max(ret, run({"--drive", "town", "--covered", "--no-head"}));
    return ret;
}

/** @return Whether Qt knows the interface */
static bool choose_api(const QString &name) {
    if (name == "gles") {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setRenderableType(QSurfaceFormat::OpenGLES);
        QSurfaceFormat::setDefaultFormat(format);
    }
    static const QHash<QString, QSGRendererInterface::GraphicsApi> names{
        {"opengl", QSGRendererInterface::OpenGL},
        {"gles", QSGRendererInterface::OpenGL},
        {"vulkan", QSGRendererInterface::Vulkan},
        {"d3d11", QSGRendererInterface::Direct3D11}};
    if (!names.contains(name)) return false;
    QQuickWindow::setGraphicsApi(names[name]);
    return true;
}

/**
 * Measures how long the graphics hardware needs for the map, for the sizes of usual screens, with and without smooth
 * edges. Nothing is shown, so that it doesn't wait for the screen.
 */
int main(int argc, char **argv) {
    /* sizes are the ones of the screen in pixels, whatever is set for the desktop */
    if (!qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
    /* only one process can use the screen if there are no windows, that is the one that measures */
    const bool is_report = std::any_of(argv, argv + argc, [](const char *text) { return !qstrcmp(text, "--report"); });
    const std::unique_ptr<QCoreApplication> app(
        is_report ? new QCoreApplication(argc, argv) : new QGuiApplication(argc, argv));
    QCommandLineParser parser;
    parser.setApplicationDescription("Measures how long the graphics hardware needs to draw the map.");
    parser.addHelpOption();
#ifdef Q_OS_WIN
    const QString default_api = "d3d11";
#else
    const QString default_api = "opengl";
#endif
    parser.addOptions({
        {"api", "The interface: opengl, gles (OpenGL ES), vulkan or d3d11.", "name", default_api},
        {"frames", "Frames to draw for each line.", "number", "300"},
        {"map", "A binfile map or the folder of a package instead of a generated town.", "path"},
        {"report", "Measure everything that helps to choose the preset, this takes about ten minutes."},
        {"flight", "Only measure a flight over the map, which takes so many seconds.", "seconds"},
        {"center", "The place on this map, for example 51.481,-3.179.", "latitude,longitude", "0,0"},
        {"drive", "Only measure a drive with the whole program: parked, jam, town or motorway.", "name"},
        {"to", "The end of the drive on this map.", "latitude,longitude"},
        {"preset", "For the drive: low, medium or high. It is chosen for the device without this.", "name"},
        {"performance", "For the drive: another value of \"performance\", for example samples=2.", "name=value"},
        {"size", "Of the window for the drive. It is always as large as the screen with eglfs.", "width,height",
         "1280,720"},
        {"seconds", "How long the drive is measured.", "seconds", "20"},
        {"no-head", "Don't print the names of the columns for the drive."},
        {"faster", "The vehicle drives so many times faster than a real one.", "factor", "1"},
        {"every", "Print the memory each time after so many seconds of the drive.", "seconds"},
        {"night", "Drive at night."},
        {"covered", "The search is in front of the map."},
        {"picture", "A file for a picture at the end of the drive.", "path"},
    });
    parser.process(*app);
    if (is_report) {
        QStringList arguments = app->arguments().mid(1);
        arguments.removeAll("--report");
        return report(arguments);
    }
    Options options{
        .api = parser.value("api").toLatin1(),
        .frames = std::max(parser.value("frames").toInt(), 1),
        .center = TownMap::center,
        .flight = parser.value("flight").toInt()};

    const auto place = [&](const char *name) {
        const QStringList center = parser.value(name).split(',');
        return GeoCoord{.lat = center.value(0).toDouble(), .lng = center.value(1).toDouble()};
    };
    if (parser.isSet("drive")) {
        const QString name = parser.value("drive");
        if (!QStringList{"parked", "jam", "town", "motorway"}.contains(name)) {
            std::fprintf(stderr, "There is no drive \"%s\"\n", qPrintable(name));
            return 1;
        }
        const QStringList size = parser.value("size").split(',');
        /* the default is right for the platform, but not each one can be used for a window */
        if (parser.isSet("api") && !choose_api(parser.value("api"))) return skipped;
        if (!parser.isSet("no-head") && !parser.isSet("every")) DriveOptions::printHead();
        DriveOptions drive{
            .name = parser.isSet("covered") ? QStringLiteral("covered") : name,
            .preset = parser.value("preset"),
            .performance = parser.values("performance"),
            .map = parser.value("map"),
            .from = place("center"),
            .to = place("to"),
            .size = {size.value(0).toInt(), size.value(1).toInt()},
            .seconds = std::max(parser.value("seconds").toInt(), 1),
            .faster = std::max(parser.value("faster").toInt(), 1),
            .parked = name == "parked",
            .jam = name == "jam",
            .motorway = name == "motorway",
            .night = parser.isSet("night"),
            .covered = parser.isSet("covered"),
            .every = parser.value("every").toInt(),
            .picture = parser.value("picture")};
        if (drive.map.isEmpty()) {
            const bool motorway = name == "motorway";
            drive.from = motorway ? TownMap::place({-1200, -1900}) : TownMap::route().front();
            drive.to = motorway ? TownMap::place({-1200, 1900}) : TownMap::route().back();
        }
        const QString error = measure_drive(drive);
        if (!error.isEmpty()) std::fprintf(stderr, "%s\n", qPrintable(error));
        return error.isEmpty() ? 0 : error == DriveOptions::no_graphics ? skipped : 1;
    }

    NavitFixture navit;
    QString error;
    if (parser.isSet("map")) {
        options.center = place("center");
        const QFileInfo map(parser.value("map"));
        error = navit.start(map.isDir() ? "package" : "binfile", map.absoluteFilePath());
    }
    else {
        error = navit.start(TownMap().data());
    }
    if (!error.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }

    int ret = 0;
    if (const std::unique_ptr<Gpu> gpu = Gpu::createForQuick(options.api)) {
        std::printf("%s, %s\n", gpu->rhi()->backendName(), gpu->rhi()->driverInfo().deviceName.constData());
        if (options.flight > 0) {
            std::printf("Milliseconds per frame: the median, 95 %% and the longest one\n");
            for (const QSize size : {QSize(800, 480), QSize(1280, 720)}) {
                if (!ret && !measure_flight(*gpu, navit, options, size)) ret = 1;
            }
            navit.stop();
            return ret;
        }
        std::printf("Milliseconds per frame. \"copy\" is the part for getting the finished map to the window.\n");
        std::printf("size         edges      view                      median      95 %%      copy\n");
        for (const QSize size : {QSize(1280, 720), QSize(1920, 1080)}) {
            for (const int samples : {1, 2, 4}) {
                if (!ret && !measure(*gpu, navit, options, size, samples)) ret = 1;
            }
        }
    }
    else {
        std::fprintf(stderr, "There is no graphics hardware for %s\n", options.api.constData());
        ret = skipped;
    }
    navit.stop();
    return ret;
}
