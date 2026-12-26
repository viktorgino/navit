#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <tuple>
#include <vector>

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
static bool measure(const Gpu &gpu, const NavitFixture &navit, const Options &options, QSize size, bool smooth) {
    auto *controller = navit.engine().singletonInstance<NavitController *>("NavitGUI", "NavitController");
    const std::unique_ptr<OffscreenView> view = OffscreenView::create(
        gpu, navit.engine(), "qrc:/NavitGUI/MapViewGpu.qml", size,
        {{"navit", QVariant::fromValue(controller)}, {"smoothEdges", smooth}});
    if (!view) return false;
    auto *camera = view->item()->property("controller").value<MapCameraController *>();
    auto *tiles = view->item()->property("tileManager").value<MapTileManager *>();
    auto *route = view->item()->property("route").value<MapRoute *>();
    const auto measure_view = [&](const char *name, double zoom, double pitch) {
        camera->setCenter(options.center);
        camera->setZoomLevel(zoom);
        camera->changePitch(pitch - camera->currentPitch());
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
            "%4d x %-4d  %d samples  %-8s  %8.2f  %8.2f  %8.2f\n", size.width(), size.height(), smooth ? 4 : 0, name,
            map.median, map.slow, copy.median);
        std::fflush(stdout);
        return true;
    };
    /* what the driver sees, and the map from above */
    if (!measure_view("driving", 16.4, 55) || !measure_view("overview", 14, 0)) return false;

    /* before a long trip: all of it, with the route and with two others to choose */
    const QPointF start = mercator_from_geo(options.center);
    const RoutePath path = long_route(start, 0);
    if (!measure_view("no route", 7, 0)) return false;
    route->setPaths({path});
    if (!measure_view("1 route", 7, 0)) return false;
    const RouteLines current({path});
    route->setOthers({{{long_route(start, 60000)}, current}, {{long_route(start, -60000)}, current}});
    view->item()->setProperty("showOtherRoutes", true);
    if (!measure_view("3 routes", 7, 0)) return false;
    return true;
}

/**
 * Measures how long the graphics hardware needs for the map, for the sizes of usual screens, with and without smooth
 * edges. Nothing is shown, so that it doesn't wait for the screen.
 */
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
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
        {"map", "A binfile map instead of a generated town.", "file"},
        {"center", "The place on this map, for example 51.481,-3.179.", "latitude,longitude", "0,0"},
    });
    parser.process(app);
    Options options{
        .api = parser.value("api").toLatin1(),
        .frames = std::max(parser.value("frames").toInt(), 1),
        .center = TownMap::center};

    NavitFixture navit;
    QString error;
    if (parser.isSet("map")) {
        const QStringList center = parser.value("center").split(',');
        options.center = {.lat = center.value(0).toDouble(), .lng = center.value(1).toDouble()};
        error = navit.start("binfile", QFileInfo(parser.value("map")).absoluteFilePath());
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
        std::printf("Milliseconds per frame. \"copy\" is the part for getting the finished map to the window.\n");
        std::printf("size         edges      view        median      95 %%      copy\n");
        for (const QSize size : {QSize(1280, 720), QSize(1920, 1080)}) {
            for (const bool smooth : {false, true}) {
                if (!ret && !measure(*gpu, navit, options, size, smooth)) ret = 1;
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
