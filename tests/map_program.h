#pragma once

#include <chrono>
#include <memory>
#include <mutex>

#include <QFileInfo>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QUrl>

#include "core/map_manager.h"
#include "core/map_set.h"
#include "core/map_swapper.h"
#include "published_package.h"
#include "sanitizers.h"

/**
 * In ms, for what has to happen. It is only that long if something is wrong.
 *
 * An installation writes and renames many files. A virus scanner looks at each of them, and on a PC whose processor is
 * busy it was seen that this took 5 seconds and more for every file.
 */
inline constexpr int long_time = 120000 * slower;

inline constexpr qint64 first_build = 2026110101, second_build = 2026120101;

/** Navit knows the key number 1 here, which it never does otherwise */
inline MapManagerOptions options_for(const QUrl &catalog, const QString &catalog_file = {}) {
    MapManagerOptions ret;
    ret.catalog = catalog;
    ret.catalog_file = catalog_file;
    ret.store.may_create_folder = true;
    ret.store.keys = {Publishing::Key::example(1).open};
    ret.store.reserve = 0;
    ret.downloads.allow_local_http = true;
    /* the other tests that run at the same time would take all of the processor */
    ret.downloads.priority = QThread::NormalPriority;
    ret.downloads.first_delay = std::chrono::milliseconds(10);
    ret.downloads.longest_delay = std::chrono::milliseconds(50);
    ret.downloads.longest_silence = std::chrono::milliseconds(long_time);
    return ret;
}

/** @brief Without a server, but with a folder that plays the USB stick */
inline MapManagerOptions options_for_drive(const QString &folder) {
    MapManagerOptions ret = options_for(QUrl());
    ret.drives = [folder] {
        std::vector<StorageDrive> drives;
        if (QFileInfo(folder).isDir()) drives.push_back({.folder = folder, .name = "STICK", .size = 1});
        return drives;
    };
    return ret;
}

/** @brief What Navit does at its start: it opens the maps, and tells the manager which ones */
struct Program {
    MapCollection maps;
    std::unique_ptr<MapManager> manager;

    Program(const QString &folder, const MapManagerOptions &options)
        : maps(MapCollection::open({{.type = "package", .path = folder}})),
          manager(std::make_unique<MapManager>(folder, options)) {
        manager->setMapsInUse(used());
    }

    QStringList used() const {
        QStringList ret;
        for (const Map &map : maps.all()) ret << map.options().path;
        return ret;
    }
    MapRegion region(const QString &id = "xx-one") const {
        return manager->region(id).value_or(MapRegion{.state = MapState::Available});
    }
    MapState state(const QString &id = "xx-one") const { return region(id).state; }
    MapFailure failure(const QString &id = "xx-one") const { return region(id).problem.failure; }
};

/** @brief A program that also uses what changes while it runs, with the same connections as in Navit */
struct LiveProgram : Program {
    MapSwapState obstacle = MapSwapState::Done;
    QStringList notices;
    std::mutex mutex; /**< For the maps, the thread of the swapper also asks for them */
    std::unique_ptr<MapSwapper> swapper;

    LiveProgram(const QString &folder, const MapManagerOptions &options) : Program(folder, options) {
        const auto use = [this](const MapCollection &next, const std::function<void()> &done) {
            {
                const std::lock_guard lock(mutex);
                maps = next;
            }
            done();
        };
        swapper = std::make_unique<MapSwapper>(
            MapSources{.folder = folder},
            MapSwapper::Program{
                .maps = [this] { return current(); }, .use = use, .obstacle = [this] { return obstacle; }},
            MapSwapper::Times{
                .settle = std::chrono::milliseconds(50),
                .interval = std::chrono::milliseconds(20),
                .longest = std::chrono::hours(1),
                .look = std::chrono::milliseconds(50)});
        QObject::connect(manager.get(), &MapManager::folderChanged, swapper.get(), &MapSwapper::setFolder);
        QObject::connect(manager.get(), &MapManager::othersInstalled, swapper.get(), &MapSwapper::request);
        QObject::connect(swapper.get(), &MapSwapper::packagesChanged, manager.get(), &MapManager::setMapsInUse);
        QObject::connect(swapper.get(), &MapSwapper::storageChanged, manager.get(), &MapManager::storageChanged);
        QObject::connect(
            swapper.get(), &MapSwapper::stateChanged, manager.get(), [this] { manager->setSwap(swapper->state()); });
        QObject::connect(
            swapper.get(), &MapSwapper::noticed, manager.get(), [this](const QString &text) { notices << text; });
    }

    /** The builds of the maps that are open */
    QStringList builds() const {
        QStringList ret;
        for (const Map &map : maps.all()) ret << map.package()->region + ' ' + QString::number(map.package()->build);
        return ret;
    }
    bool isReady() const { return manager->showsInstalledMaps() && manager->swap() == MapSwapState::Done; }
    MapCollection current() {
        const std::lock_guard lock(mutex);
        return maps;
    }
};
