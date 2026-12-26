#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <unordered_set>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>

#include <psapi.h>
#endif

#include "core/cached_file.h"
#include "core/coordinates.h"
#include "navit_fixture.h"
#include "renderer3d/map_tile_manager.h"
#include "renderer3d/tile_builder.h"
#include "renderer3d/tile_selection.h"

/** Memory that only this process uses, now and at its highest, in MB. Only known on Windows. */
static std::optional<std::pair<double, double>> memory() {
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX info{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&info), sizeof(info));
    return std::pair(info.PrivateUsage / 1e6, info.PeakPagefileUsage / 1e6);
#else
    return std::nullopt;
#endif
}

struct Job {
    TileKey key;
    int detail = 0;
};

class TileTimes {
   public:
    TileTimes(std::vector<Map> maps, std::shared_ptr<const MapStyle> style, int threads)
        : m_builder(std::move(maps)), m_style(std::move(style)) {
        m_pool.setMaxThreadCount(threads);
    }

    void run(const char *name, const std::vector<Job> &jobs) {
        std::vector<Result> results(jobs.size());
        QElapsedTimer total;
        total.start();
        for (size_t i = 0; i < jobs.size(); i++) {
            m_pool.start([this, &job = jobs[i], &result = results[i]] {
                const std::atomic<bool> canceled = false;
                QElapsedTimer timer;
                timer.start();
                const auto tile = m_builder.build(job.key, m_style, canceled, job.detail);
                result = {timer.nsecsElapsed() / 1e6, tile->items, tile->bytes(), qsizetype(tile->labels.size())};
            });
        }
        m_pool.waitForDone();
        const double seconds = total.nsecsElapsed() / 1e9;
        Result sum;
        for (const Result &result : results) {
            sum.time += result.time;
            sum.items += result.items;
            sum.bytes += result.bytes;
            sum.labels += result.labels;
        }
        std::ranges::sort(results, {}, &Result::time);
        const auto at = [&](size_t percent) {
            return results[std::min(results.size() * percent / 100, results.size() - 1)];
        };
        std::printf(
            "%-14s %5zu  %7.2f  %7.2f  %7.2f  %7.2f  %6.2f  %8d  %7.1f  %6d\n", name, results.size(), at(50).time,
            at(95).time, results.back().time, sum.time / results.size(), seconds, sum.items, sum.bytes / 1e6,
            int(sum.labels));
        std::fflush(stdout);
    }

   private:
    struct Result {
        double time = 0; /**< In milliseconds */
        int items = 0;
        qsizetype bytes = 0;
        qsizetype labels = 0;
    };
    TileBuilder m_builder;
    std::shared_ptr<const MapStyle> m_style;
    QThreadPool m_pool;
};

/** The square of tiles around a place, row by row */
static std::vector<Job> square(QPointF center, int lod, int count) {
    const TileKey middle = TileKey::at(center, lod);
    std::vector<Job> ret;
    for (int y = 0; y < count; y++) {
        for (int x = 0; x < count; x++) ret.push_back({{lod, middle.x + x - count / 2, middle.y + y - count / 2}, lod});
    }
    return ret;
}

/** What the view of a driver needs on the way, in the order in which it comes into view. Each tile is built once. */
static std::vector<Job> drive(QPointF from, QPointF to, int laps) {
    MapCamera camera{.zoom = 16.4, .pitch = 55, .viewport = {1280, 720}};
    camera.yaw = std::atan2(to.x() - from.x(), to.y() - from.y()) * 180 / 3.14159265358979;
    const int detail = MapTileManager::detailForZoom(camera.zoom, -1);
    std::vector<Job> ret;
    for (int lap = 0; lap < laps; lap++) {
        std::unordered_set<TileKey> known;
        const int steps = std::hypot(to.x() - from.x(), to.y() - from.y()) / 50 + 1;
        for (int i = 0; i <= steps; i++) {
            camera.center = from + (to - from) * i / steps;
            for (const TileKey &key : select_tiles(camera)) {
                if (known.insert(key).second) ret.push_back({key, detail});
            }
        }
    }
    return ret;
}

/**
 * Measures how long it takes to build the tiles of the renderer from a map, and the memory it needs. Each run is a new
 * process, so that nothing is left from another map.
 */
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription("Measures how long it takes to build the tiles of the renderer from a map.");
    parser.addHelpOption();
    parser.addOptions({
        {"map", "The map: a .bin or .pmtiles file, or the folder of a package. Several ones are drawn together.",
         "path"},
        {"center", "The place on this map, for example 51.481,-3.179.", "latitude,longitude"},
        {"to", "Where the drive from there ends.", "latitude,longitude"},
        {"cache", "Capacity of the cache for the data of the files in MB, otherwise the default.", "MB"},
        {"threads", "How many tiles are built at the same time.", "number", "1"},
        {"laps", "How often to do the drive.", "number", "1"},
    });
    parser.process(app);
    const auto position = [](const QString &text) {
        const QStringList parts = text.split(',');
        return mercator_from_geo({.lat = parts.value(0).toDouble(), .lng = parts.value(1).toDouble()});
    };
    if (!parser.isSet("map") || !parser.isSet("center")) parser.showHelp(1);

    NavitFixture navit;
    std::vector<MapOptions> options;
    for (const QString &path : parser.values("map")) {
        const QFileInfo file(path);
        options.push_back(
            {.type = file.isDir()                 ? "package"
                     : file.suffix() == "pmtiles" ? "pmtiles"
                                                  : "binfile",
             .path = file.absoluteFilePath()});
    }
    if (const QString error = navit.start(options[0].type, options[0].path); !error.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(error));
        return 1;
    }
    if (parser.isSet("cache")) FileCache::instance()->setCapacity(parser.value("cache").toULongLong() << 20);
    const std::shared_ptr<const MapStyle> style = MapStyle::fromLayout(*navit.navit().getCurrentLayout());

    std::vector<double> open_times;
    for (int i = 0; i < 20; i++) {
        QElapsedTimer timer;
        timer.start();
        const MapCollection maps = MapCollection::open(options);
        if (maps.all().size() != options.size()) return 1;
        open_times.push_back(timer.nsecsElapsed() / 1e6);
    }
    std::printf(
        "open again: first %.2f ms, median %.2f ms\n", open_times[0], (std::ranges::sort(open_times), open_times[10]));

    const QPointF center = position(parser.value("center"));
    TileTimes times(
        MapCollection::open(options, navit.navit().getMaps()).maps(), style,
        std::max(parser.value("threads").toInt(), 1));
    const auto before = memory();
    std::printf("milliseconds   tiles   median     95 %%    worst     mean  total s   items       MB  labels\n");
    if (parser.isSet("to")) {
        times.run("drive", drive(center, position(parser.value("to")), std::max(parser.value("laps").toInt(), 1)));
    }
    else {
        for (const auto &[lod, count] :
             {std::pair(18, 24), {16, 12}, {14, 8}, {12, 6}, {11, 5}, {10, 4}, {8, 3}, {6, 2}})
            times.run(qPrintable(QString("lod %1").arg(lod)), square(center, lod, count));
    }
    if (const auto after = memory())
        std::printf(
            "private memory: %.0f MB before, %.0f MB after, %.0f MB at most\n", before->first, after->first,
            after->second);
    navit.stop();
    return 0;
}
