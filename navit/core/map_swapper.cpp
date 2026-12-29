#include "core/map_swapper.h"

#include <algorithm>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QRandomGenerator>

#include "core/installed_maps.h"
#include "core/logging.h"
#include "core/read_failures.h"
#include "core/region_package.h"
#include "core/shown_text.h"
#include "core/translations.h"
#include "runtime_paths.h"

using namespace std::chrono_literals;

static constexpr auto list_name = "/installed.json";

#pragma region Sources

MapCollection MapSources::open(const MapCollection &current, const std::atomic<bool> *canceled) const {
    std::vector<MapOptions> all = maps;
    if (!folder.isEmpty()) {
        const QString path = NavitPaths::expand(folder).value(0);
        if (!InstalledMaps::foldersToOpen(path).empty())
            all.push_back({.type = QStringLiteral("package"), .path = path});
    }
    return MapCollection::open(all, current, canceled);
}

std::vector<MapSources::Place> MapSources::places() const {
    std::vector<Place> ret;
    for (const MapOptions &map : maps) {
        if (!map.is_off) ret.push_back({.path = map.path, .is_package = map.type == QLatin1String("package")});
    }
    if (!folder.isEmpty()) ret.push_back({.path = folder, .is_package = true, .is_folder = true});
    return ret;
}

static bool has_finished_map(const QString &folder) {
    const QStringList regions = QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    return std::ranges::any_of(
        regions, [&](const QString &region) { return !InstalledMaps::finishedFolders(folder, region).empty(); });
}

bool MapSources::Place::look() {
    Content now = Content::Nothing;
    for (const QString &folder : NavitPaths::expand(path)) {
        if (!QFileInfo::exists(folder)) continue;
        if (!is_package || QFileInfo::exists(folder + QStringLiteral("/manifest.json")))
            now = Content::Maps;
        else if (QFileInfo::exists(folder + QLatin1String(list_name)))
            now = std::max(now, Content::List);
        else
            now = std::max(now, has_finished_map(folder) ? Content::Maps : Content::Folder);
    }
    const bool is_more = now > std::exchange(content, now);
    /* the MapManager has to know that it can write there again */
    return is_more && (is_folder || now > Content::Folder);
}

#pragma endregion
#pragma region Requests

MapSwapper::MapSwapper(MapSources sources, Program program, Times times, QObject *parent)
    : QObject(parent), m_sources(std::move(sources)), m_program(std::move(program)), m_times(times) {
    m_worker.setMaxThreadCount(1);
    m_worker.setObjectName("map swapper");
    connect(&m_timer, &QTimer::timeout, this, &MapSwapper::proceed);
    connect(&m_look_timer, &QTimer::timeout, this, &MapSwapper::look);
    connect(&m_close_timer, &QTimer::timeout, this, &MapSwapper::tellPackages);
    m_close_timer.setSingleShot(true);
    m_look_timer.start(m_times.look);
    mapsChanged();
    m_is_looking = true;
    /* somebody can use other ones before the thread starts, these aren't from the sources */
    m_worker.start([this, maps = m_program.maps()] {
        for (const Map &map : maps.all()) {
            m_watched.push_back(watch(map));
            m_watched_maps.push_back(map.id());
        }
        m_places = m_sources.places();
        for (MapSources::Place &place : m_places) place.look();
        QMetaObject::invokeMethod(this, [this] { m_is_looking = false; }, Qt::QueuedConnection);
    });
}

MapSwapper::~MapSwapper() {
    *m_canceled = true;
    m_worker.clear();
}

void MapSwapper::setState(MapSwapState state) {
    if (std::exchange(m_state, state) != state) emit stateChanged();
}

void MapSwapper::request() { ask(false); }

void MapSwapper::setFolder(const QString &folder) {
    m_worker.start([this, folder] {
        const QString last = QDir::cleanPath(NavitPaths::expand(m_sources.folder).value(0)) + u'/';
        m_sources.folder = folder;
        /* the maps on a card that was pulled out aren't expected any more */
        std::erase_if(m_watched, [&](const Watched &map) { return map.is_gone && map.options.path.startsWith(last); });
        m_places = m_sources.places();
        for (MapSources::Place &place : m_places) place.look();
    });
    request();
}

void MapSwapper::ask(bool is_urgent) {
    if (!std::exchange(m_is_requested, true)) m_since_first.start();
    m_is_urgent |= is_urgent;
    m_since_last.start();
    if (m_is_opening) return;
    if (m_is_urgent) return proceed();
    setState(MapSwapState::Settling);
    m_timer.start(std::min(m_times.settle, m_times.interval));
}

void MapSwapper::proceed() {
    if (!m_is_requested || m_is_opening) return m_timer.stop();
    const bool is_late = m_since_first.durationElapsed() >= m_times.longest;
    if (!m_is_urgent && !is_late) {
        if (m_since_last.durationElapsed() < m_times.settle) return setState(MapSwapState::Settling);
        if (const MapSwapState obstacle = m_program.obstacle(); obstacle != MapSwapState::Done) {
            m_timer.start(m_times.interval);
            return setState(obstacle);
        }
    }
    m_timer.stop();
    startOpening();
}

void MapSwapper::startOpening() {
    m_is_requested = m_is_urgent = false;
    m_is_opening = true;
    setState(MapSwapState::Opening);
    m_worker.start([this] {
        QMetaObject::invokeMethod(this, [this, result = openMaps()] { opened(result); }, Qt::QueuedConnection);
    });
}

void MapSwapper::opened(const Opened &opened) {
    if (opened.is_gone) emit storageChanged();
    if (!opened.gone.isEmpty()) {
        const QString names = opened.gone.size() == 1 ? ShownText::isolated(opened.gone.front())
                                                      : ShownText::joined(opened.gone, QStringLiteral(", "));
        emit noticed(
            opened.gone.size() == 1 ? Translations::translate("The map '%1' isn't there any more.").arg(names)
                                    : Translations::translate("These maps aren't there any more: %1").arg(names));
    }
    const MapCollection last = m_program.maps();
    if (last == opened.maps && last.problems() == opened.maps.problems()) return finished();
    m_program.use(
        opened.maps, [this] { QMetaObject::invokeMethod(this, &MapSwapper::finished, Qt::QueuedConnection); });
}

void MapSwapper::mapsChanged() {
    const MapCollection maps = m_program.maps();
    std::vector<Package> now;
    for (const Map &map : maps.all()) {
        if (map.package()) now.push_back({map.options().path, map.openCheck()});
    }
    std::ranges::move(std::exchange(m_now, std::move(now)), std::back_inserter(m_last));
    m_close_delay = m_times.interval;
    tellPackages();
}

void MapSwapper::finished() {
    mapsChanged();
    m_is_opening = false;
    if (!m_is_requested) return setState(MapSwapState::Done);
    if (m_is_urgent) return proceed();
    setState(MapSwapState::Settling);
    m_timer.start(std::min(m_times.settle, m_times.interval));
}

/** The files of the last maps are closed when the last thread has finished with them, and when there is a new route */
void MapSwapper::tellPackages() {
    std::erase_if(m_last, [this](const Package &package) {
        return !package.isOpen() || std::ranges::find(m_now, package) != m_now.end();
    });
    QStringList folders;
    for (const std::vector<Package> *packages : {&m_now, &m_last}) {
        for (const Package &package : *packages) folders << package.folder;
    }
    folders.removeDuplicates();
    if (folders != m_told_packages) {
        m_told_packages = folders;
        emit packagesChanged(folders);
    }
    /* usually it only takes a moment, but an old route can be used for hours */
    if (m_last.empty()) return m_close_timer.stop();
    m_close_timer.start(m_close_delay);
    m_close_delay = std::min(m_close_delay * 2, m_times.look);
}

#pragma endregion
#pragma region Files

void MapSwapper::look() {
    if (m_is_looking || m_is_opening) return;
    m_is_looking = true;
    m_worker.start([this] {
        const Look found = lookAtFiles();
        QMetaObject::invokeMethod(
            this,
            [this, found] {
                m_is_looking = false;
                if (found.is_gone || found.is_back) emit storageChanged();
                if (found.is_gone || found.reopens) return ask(true);
                if (found.is_back) ask(false);
            },
            Qt::QueuedConnection);
    });
}

/** Whether anything of a file can be read. Most of it isn't in the memory of the system, so this asks the disk. */
static bool is_readable(const QString &name) {
    QFile file(name);
    if (!file.open(QFile::ReadOnly | QFile::Unbuffered)) return false;
    constexpr int size = 4096, tries = 4;
    for (int i = 0; i < tries; i++) {
        const qint64 last = std::max<qint64>(file.size() - size, 0);
        if (file.seek(QRandomGenerator::global()->bounded(last + 1)) && !file.read(size).isEmpty()) return true;
    }
    return false;
}

static bool all_exist(const QStringList &files) {
    return std::ranges::all_of(files, [](const QString &file) { return QFileInfo::exists(file); });
}

MapSwapper::Watched MapSwapper::watch(const Map &map) {
    Watched ret{.options = map.options()};
    ret.enabled = map.enabled();
    if (const RegionPackage *package = map.package()) {
        ret.name = package->name();
        ret.region = package->region;
        ret.files = {ret.options.path + QStringLiteral("/manifest.json"), package->tiles.path};
        if (package->search) ret.files << package->search->path;
        if (package->routing) ret.files << package->routing->path;
    }
    else {
        const QString file = NavitPaths::expand(ret.options.path).value(0);
        ret.name = QFileInfo(file).completeBaseName();
        /* a map doesn't have to be a file */
        if (QFileInfo::exists(file)) ret.files << file;
    }
    return ret;
}

/** Whether somebody has removed an installed map, so that it doesn't matter that it is gone */
bool MapSwapper::isRemoved(const Watched &map) const {
    if (m_sources.folder.isEmpty() || map.region.isEmpty()) return false;
    const QString region = QFileInfo(map.options.path).path(), root = QFileInfo(region).path();
    if (!QFileInfo::exists(root + QLatin1String(list_name))) return false;
    const InstalledMaps installed = InstalledMaps::read(root);
    const auto entry = installed.regions.find(QFileInfo(region).fileName());
    return entry == installed.regions.end() || entry->second.active.isEmpty();
}

void MapSwapper::delay(Watched &map) const {
    map.delay = std::clamp(map.delay * 2, m_times.look, std::max(m_times.look, m_times.try_again));
    map.next_try.setRemainingTime(map.delay);
}

MapSwapper::Look MapSwapper::lookAtFiles() {
    const MapCollection maps = m_program.maps();
    /* somebody else has set other ones */
    if (!std::ranges::equal(maps.all(), m_watched_maps, {}, &Map::id)) return {};
    const QStringList failures = ReadFailures::take();
    Look ret;
    for (Watched &map : m_watched) {
        if (map.is_gone) {
            if (!all_exist(map.files)) {
                map.is_back = false;
                continue;
            }
            if (map.is_back || !map.next_try.hasExpired()) continue;
            /* the card can be there again without being readable */
            if (map.delay > 0ms && !std::ranges::all_of(map.files, is_readable))
                delay(map);
            else
                map.is_back = ret.is_back = true;
            continue;
        }
        if (!all_exist(map.files)) {
            map.is_gone = ret.is_gone = true;
            continue;
        }
        for (const QString &file : std::as_const(map.files)) {
            if (!failures.contains(file)) continue;
            if (!is_readable(file)) {
                map.is_gone = ret.is_gone = true;
                delay(map);
                break;
            }
            /* It can be the same card that was out for a moment, then only a new file can be read. If that doesn't
             * help, it is a bad place in the file. The rest of the map is still useful. */
            if (map.next_reopen.hasExpired()) {
                map.next_reopen.setRemainingTime(m_times.try_again);
                map.is_gone = ret.reopens = true;
                break;
            }
        }
    }
    for (MapSources::Place &place : m_places) ret.is_back |= place.look();
    return ret;
}

MapSwapper::Opened MapSwapper::openMaps() {
    Opened ret;
    /* somebody else can notice it first, the driver has to know it then, too */
    for (Watched &map : m_watched) {
        if (!map.is_gone && !all_exist(map.files)) map.is_gone = ret.is_gone = true;
    }
    const MapCollection current = m_program.maps();
    const auto known = [this](const Map &map) {
        return std::ranges::find(m_watched, map.options(), &Watched::options);
    };
    /* what is gone isn't taken over, so it is opened again if that is possible */
    std::vector<Map> kept;
    for (const Map &map : current.all()) {
        if (const auto watched = known(map); watched != m_watched.end() && watched->is_gone)
            watched->enabled = map.enabled();
        else
            kept.push_back(map);
    }
    const MapCollection found = m_sources.open(MapCollection(std::move(kept)), m_canceled.get());

    std::vector<Map> maps;
    std::vector<Watched> watched;
    for (Map map : found.all()) {
        Watched next = watch(map);
        if (const auto last = known(map); last != m_watched.end()) {
            /* the system can still have the beginning of a file in its memory */
            if (last->is_gone && last->delay > 0ms && !std::ranges::all_of(next.files, is_readable)) continue;
            if (last->is_gone) map.setEnabled(last->enabled);
            next.enabled = map.enabled();
            next.next_reopen = last->next_reopen;
            next.next_notice = last->next_notice;
        }
        watched.push_back(std::move(next));
        maps.push_back(std::move(map));
    }

    QStringList problems = found.problems();
    m_watched_maps.clear();
    for (const Map &map : maps) m_watched_maps.push_back(map.id());
    const auto is_replaced = [&](const Watched &map) {
        return std::ranges::any_of(watched, [&](const Watched &other) {
            return other.options == map.options || (!map.region.isEmpty() && other.region == map.region);
        });
    };
    for (Watched &map : m_watched) {
        if (!map.is_gone || is_replaced(map) || isRemoved(map)) continue;
        map.is_back = false;
        if (all_exist(map.files)) delay(map);
        if (!std::exchange(map.is_told, true)) {
            qCWarning(lcMap) << "Going on without the map" << map.options.path;
            /* a bad contact shouldn't distract him all the time */
            if (map.next_notice.hasExpired()) ret.gone << map.name;
            map.next_notice.setRemainingTime(m_times.try_again);
        }
        problems << Translations::translate("The map '%1' isn't there any more.").arg(ShownText::isolated(map.name));
        watched.push_back(std::move(map));
    }
    m_watched = std::move(watched);
    ret.maps = MapCollection(std::move(maps), std::move(problems));
    return ret;
}

#pragma endregion
