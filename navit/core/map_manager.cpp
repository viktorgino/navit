#include "core/map_manager.h"

#include <algorithm>
#include <numeric>
#include <ranges>
#include <set>
#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/disk_files.h"
#include "core/logging.h"
#include "core/signature.h"

using namespace std::chrono_literals;

static constexpr auto progress_interval = 500ms;

/** @return Like CatalogKind::name */
static QString kind_of(const MapStore::Found &found) {
    if (const QString kind = InstalledMaps::kindOf(QFileInfo(found.folder).fileName()); !kind.isEmpty()) return kind;
    if (!found.package->routing) return QStringLiteral("none");
    return found.package->routing->variant + (found.package->routing->joins ? QStringLiteral("-joined") : QString());
}

MapManager::MapManager(const QString &folder, MapManagerOptions options, QObject *parent)
    : QObject(parent), m_options(std::move(options)), m_settings(m_options.settings_file) {
    m_store = std::make_shared<MapStore>(folder, m_options.store);
    m_worker.setMaxThreadCount(1);
    m_worker.setThreadPriority(m_options.downloads.priority);
    m_worker.setObjectName("map manager");
    m_saver.setMaxThreadCount(1);
    m_saver.setObjectName("map list");
    m_look_thread->setMaxThreadCount(1);
    m_look_thread->setObjectName("map files");
    m_looker->manager = this;
    connect(&m_tick, &QTimer::timeout, this, &MapManager::tick);
    startUpdates();
    readLastCatalog();
    work(
        [this] {
            /* nothing is written to a folder that Navit doesn't use */
            MapFailure failure = MapFailure::Stopped;
            if (store()->isUsed())
                failure = store()->open();
            else if (!m_options.store.may_create_folder && !rememberedMaps().empty())
                failure = MapFailure::NoStorage; /* there were maps the last time */
            return std::pair(failure, store()->findAll());
        },
        [this](const std::pair<MapFailure, MapStore::Maps> &result) {
            m_is_open = result.first == MapFailure::None;
            if (!m_is_open && result.first != MapFailure::Stopped) m_problem = result.first;
            useMaps(result.second);
            m_is_loaded = true;
            emit regionsChanged();
            /* so that the user hears at once if his card is there, but empty */
            if (isStorageMissing()) lookForFiles(false);
            resumeMove();
            startNext();
            /* how much of them is there already */
            if (std::ranges::any_of(
                    store()->installed().regions, [](const auto &entry) { return entry.second.wanted.has_value(); }))
                measureSpace();
        });
}

MapManager::~MapManager() {
    if (m_job) m_job->progress->stop = true;
    if (m_check) m_check->progress->stop = true;
    m_is_ending = true;
    if (m_move) m_move->progress->stop = true;
    /* The pools wait for what is running and for what is still to be saved. The other steps go on after the next start.
     */
    m_worker.clear();
    /* A disk that hangs could do that for ever. Usually this takes no time at all. */
    constexpr int longest_wait = 3000;
    m_looker->stop = true;
    {
        const std::lock_guard lock(m_looker->mutex);
        m_looker->manager = nullptr;
    }
    if (m_look_thread->waitForDone(longest_wait)) return;
    qCWarning(lcCore) << "A drive doesn't answer, Navit doesn't wait for it any longer";
    /* the pool would wait for it, so it stays until the process ends */
    static auto *const abandoned = new std::vector<std::unique_ptr<QThreadPool>>;
    abandoned->push_back(std::move(m_look_thread));
}

template <class Work, class Done>
void MapManager::work(Work work, Done done) {
    m_worker.start([this, work = std::move(work), done = std::move(done)] {
        QMetaObject::invokeMethod(
            this,
            [this, done, result = work()] {
                done(result);
                /* most of the work also writes the list */
                tellProblem();
            },
            Qt::QueuedConnection);
    });
}

#pragma region Record

std::shared_ptr<MapStore> MapManager::store() const {
    const std::lock_guard lock(m_store_mutex);
    return m_store;
}

void MapManager::whenOpen(const QString &region, std::function<void()> function) {
    if (m_is_open) return function();
    work(
        [this] {
            const MapFailure failure = store()->open();
            /* it can be another card, or another program has changed something */
            return std::pair(failure, failure == MapFailure::None ? store()->findAll() : MapStore::Maps());
        },
        [this, region, function = std::move(function)](const std::pair<MapFailure, MapStore::Maps> &result) {
            m_is_open = result.first == MapFailure::None;
            m_problem = result.first;
            QStringList ready;
            if (m_is_open) {
                ready = useMaps(result.second);
                m_problems.erase(region);
                function();
                startNext();
            }
            else if (!region.isEmpty())
                m_problems[region] = result.first;
            announce(ready);
        });
}

MapProblem MapManager::problem() const { return m_problem ? m_problem : MapProblem(store()->saveFailure()); }

void MapManager::tellProblem() {
    if (const MapProblem now = problem(); now != m_told_problem) {
        m_told_problem = now;
        emit regionsChanged();
    }
}

QStringList MapManager::useMaps(MapStore::Maps maps) {
    QStringList ret;
    for (const auto &[region, found] : maps.found) {
        const auto last = m_found.find(region);
        const bool is_new = last == m_found.end() || last->second.folder != found.folder;
        /* not one that is only used because the active one is broken */
        if (is_new && found.is_own && QFileInfo(found.folder).fileName() == store()->region(region).active)
            ret << region;
        if (!found.damaged.isEmpty()) m_damaged[region] = found.damaged;
    }
    if (maps.knows_use) {
        std::map<QString, QString> folders;
        m_shows_installed = !maps.uses_others;
        for (const auto &[region, found] : maps.found) {
            folders[region] = found.folder;
            m_shows_installed &= found.is_used;
        }
        /* only once for each change: the program can have a reason not to open something */
        if (std::exchange(m_told_folders, folders) != folders && !m_shows_installed) emit othersInstalled();
    }
    m_found = std::move(maps.found);
    m_broken = std::move(maps.broken);
    if (m_is_open && maps.is_there) rememberMaps();
    return ret;
}

void MapManager::announce(const QStringList &ready) {
    emit regionsChanged();
    for (const QString &region : ready) {
        /* somebody could have removed it just now */
        if (const auto found = m_found.find(region); found != m_found.end()) {
            const QString folder = found->second.folder;
            emit installed(region, folder);
        }
    }
}

void MapManager::save() {
    m_saver.start([this, store = store()] {
        const MapFailure failure = store->save();
        QMetaObject::invokeMethod(
            this,
            [this, store, failure] {
                if (failure == MapFailure::NoStorage && store == this->store()) {
                    m_is_open = false;
                    m_problem = failure;
                }
                tellProblem();
            },
            Qt::QueuedConnection);
    });
}

void MapManager::changeRegion(const QString &region, const std::function<void(InstalledRegion &)> &function) {
    store()->change([&](InstalledMaps &all) { function(all.regions[region]); });
    save();
    emit regionChanged(region);
}

void MapManager::refresh() {
    /* the files of a map that was cancelled can still be written */
    if (m_job && m_job->is_ending) {
        m_cleans_later = true;
        return;
    }
    work(
        [this] {
            store()->cleanUp();
            deleteMovedMaps();
            return store()->findAll();
        },
        [this](const MapStore::Maps &maps) { announce(useMaps(maps)); });
}

void MapManager::setMapsInUse(const QStringList &folders) {
    m_worker.start([this, folders] {
        m_maps_in_use = folders;
        store()->setInUse(folders);
    });
    refresh();
}

void MapManager::setSwap(MapSwapState state) {
    if (std::exchange(m_swap, state) != state) emit swapChanged();
}

void MapManager::storageChanged() {
    work(
        [this, was_open = m_is_open] {
            /* this also notices if it isn't the same disk any more. Something else can have done that already. */
            const bool is_used = was_open || store()->isOpen() || store()->isUsed();
            const MapFailure failure = is_used ? store()->open() : MapFailure::Stopped;
            return std::pair(failure, store()->findAll());
        },
        [this](const std::pair<MapFailure, MapStore::Maps> &result) {
            if (result.first != MapFailure::Stopped) {
                m_is_open = result.first == MapFailure::None;
                m_problem = result.first;
            }
            announce(useMaps(result.second));
            resumeMove();
            startNext();
        });
}

#pragma endregion
#pragma region Regions

std::vector<MapRegion> MapManager::regions() const {
    std::set<QString> ids;
    if (m_catalog)
        for (const auto &[id, region] : m_catalog->regions) ids.insert(id);
    for (const auto &[id, found] : m_found) ids.insert(id);
    for (const auto &[id, broken] : m_broken) ids.insert(id);
    for (const auto &[id, entry] : store()->installed().regions) {
        if (entry.wanted) ids.insert(id);
    }
    if (m_job && !m_job->is_ending) ids.insert(m_job->region);
    if (isStorageMissing()) {
        for (const auto &[id, map] : rememberedMaps()) ids.insert(id);
    }
    std::vector<MapRegion> ret;
    for (const QString &id : ids) {
        if (std::optional<MapRegion> known = region(id)) ret.push_back(std::move(*known));
    }
    return ret;
}

const MapStore::Broken *MapManager::brokenBuild(const QString &region) const {
    const auto found = m_broken.find(region);
    /* another build can have become the active one since then */
    return found != m_broken.end() && found->second.folder == store()->region(region).active ? &found->second : nullptr;
}

std::optional<MapRegion> MapManager::region(const QString &id) const {
    const CatalogRegion *const offered = m_catalog ? m_catalog->region(id) : nullptr;
    const auto found = m_found.find(id);
    const InstalledRegion entry = store()->region(id);
    const MapStore::Broken *const broken = brokenBuild(id);
    const bool is_working = m_job && m_job->region == id && !m_job->is_ending;
    std::optional<MapSettings::KnownMap> missing;
    if (isStorageMissing() && found == m_found.end()) {
        const std::map<QString, MapSettings::KnownMap> maps = rememberedMaps();
        if (const auto known = maps.find(id); known != maps.end()) missing = known->second;
    }
    if (!offered && found == m_found.end() && !entry.wanted && !broken && !is_working && !missing) return std::nullopt;
    MapRegion ret;
    ret.id = id;
    if (offered) {
        ret.names = offered->names;
        ret.parent = offered->parent;
        ret.is_group = offered->isGroup();
        ret.build = offered->build;
        ret.kinds = offered->kinds;
        if (ret.is_group) return ret;
        if (const QVersionNumber &needed = offered->min_navit; m_options.store.reader.navit.normalized() < needed)
            ret.problem = {MapFailure::NotUsable, QStringLiteral("Navit ") + needed.toString()};
        const CatalogKind *const kind = offered->kind(kindFor(id, *offered));
        ret.new_download = kind->download;
        ret.new_size = kind->installed;
        ret.can_install = !ret.problem && !isStorageMissing() && hasBetter(id, *offered, kind->name);
    }
    /* At the end of an installation nothing is wanted any more, but the new map wasn't found yet */
    ret.is_wanted = entry.wanted || is_working;
    if (const auto loaded = m_loaded.find(id); entry.wanted && loaded != m_loaded.end()) ret.loaded = loaded->second;
    if (found != m_found.end()) {
        const RegionPackage &package = *found->second.package;
        if (!offered) ret.names = package.names;
        ret.build = std::max(ret.build, package.build);
        ret.installed_build = package.build;
        ret.installed_kind = kind_of(found->second);
        ret.installed_size = found->second.size;
        ret.is_by_hand = !found->second.is_own;
        ret.is_used = found->second.is_used;
        ret.is_foreign = found->second.is_foreign;
        if (ret.is_foreign) ret.maker = package.maker;
        ret.state =
            offered && !ret.problem && offered->build > package.build ? MapState::UpdateAvailable : MapState::Installed;
        if (const auto damaged = m_damaged.find(id); damaged != m_damaged.end()) ret.damaged = damaged->second;
        if (m_check && !m_check->left.isEmpty() && m_check->left.first() == id) {
            ret.is_checking = true;
            ret.done = m_check->progress->done;
            ret.total = m_check->progress->total;
        }
    }
    if (broken) {
        ret.is_broken = true;
        if (found == m_found.end()) {
            ret.state = MapState::Failed;
            ret.problem = {MapFailure::NotUsable, broken->error};
            if (ret.names.empty()) ret.names[QStringLiteral("en")] = id;
        }
    }
    const auto problem = m_problems.find(id);
    if (!entry.wanted && !is_working) {
        if (missing) {
            ret.state = MapState::Missing;
            if (!offered) ret.names = missing->names;
            ret.build = std::max(ret.build, missing->build);
            ret.installed_build = missing->build;
            ret.installed_size = missing->size;
            ret.can_install = false;
            return ret;
        }
        /* the folder couldn't even be opened */
        if (problem == m_problems.end()) return ret;
        ret.state = MapState::Failed;
        ret.problem = problem->second;
        return ret;
    }
    ret.problem = {};
    if (entry.wanted ? entry.wanted->isFromFile() : m_job->is_from_file) {
        ret.is_from_file = true;
        ret.new_download = ret.new_size = 0;
    }
    if (!offered && found == m_found.end()) ret.names = entry.wanted ? entry.wanted->names : m_job->names;
    if (entry.wanted) {
        ret.build = entry.wanted->build;
        if (entry.wanted->state == WantedState::Paused) {
            ret.state = MapState::Paused;
            return ret;
        }
        if (entry.wanted->state == WantedState::Failed) {
            ret.state = MapState::Failed;
            ret.problem =
                problem == m_problems.end() ? MapProblem(MapProblem::fromName(entry.wanted->failure)) : problem->second;
            return ret;
        }
    }
    ret.state = m_questions.contains(id) ? MapState::Asking : MapState::Queued;
    if (!is_working) {
        ret.waits_for_wifi =
            ret.state == MapState::Queued && !ret.is_from_file && !m_goes_anyway.contains(id) && mustWaitForWifi();
        return ret;
    }
    if (m_job->step == Step::Prepare || m_job->step == Step::Finish) {
        ret.state = m_job->step == Step::Prepare ? MapState::Verifying : MapState::Installing;
        ret.done = m_job->progress->done;
        ret.total = m_job->progress->total;
        return ret;
    }
    ret.state = MapState::Downloading;
    ret.total = m_job->total;
    if (m_job->step == Step::Manifest || m_job->step == Step::Files) {
        const DownloadStatus status = fileStatus();
        if (m_job->step == Step::Files) {
            ret.done = m_job->loaded + status.received;
            ret.loaded = std::max(ret.loaded, ret.done);
            ret.speed = m_job->speed.speed();
            ret.seconds_left = m_job->speed.secondsLeft(ret.total - ret.done);
        }
        if (status.state == DownloadState::Waiting) {
            ret.problem = MapFailure::Download;
            ret.problem.download = status.failure;
        }
    }
    return ret;
}

/** Whether it is worth to install what the server has */
bool MapManager::hasBetter(const QString &region, const CatalogRegion &offered, const QString &kind) const {
    if (m_damaged.contains(region)) return true;
    /* This is newer than what was found. But it doesn't help if it can't be opened. */
    const bool is_broken = brokenBuild(region) != nullptr;
    if (const QString active = store()->region(region).active;
        !is_broken && InstalledMaps::buildOf(active) == offered.build && InstalledMaps::kindOf(active) == kind)
        return false;
    const auto found = m_found.find(region);
    if (found == m_found.end()) return true;
    const qint64 build = found->second.package->build;
    return offered.build > build || (offered.build == build && (is_broken || kind != kind_of(found->second)));
}

QString MapManager::kindFor(const QString &region, const CatalogRegion &offered) const {
    if (const auto found = m_found.find(region); found != m_found.end()) {
        if (const QString kind = kind_of(found->second); offered.kind(kind)) return kind;
    }
    else if (const QString kind = InstalledMaps::kindOf(store()->region(region).active); offered.kind(kind))
        return kind;
    return offered.kind(QStringLiteral("car")) ? QStringLiteral("car") : offered.kinds.front().name;
}

void MapManager::measureSpace() {
    if (std::exchange(m_is_measuring, true)) {
        /* something can have changed since the disk was asked */
        m_measures_again = true;
        return;
    }
    struct Space {
        qint64 free = -1;
        std::map<QString, qint64> loaded = {};
    };
    work(
        [this] {
            Space ret;
            for (const auto &[region, entry] : store()->installed().regions) {
                if (entry.wanted) ret.loaded[region] = store()->loadedSize(region);
            }
            ret.free = store()->freeSpace();
            return ret;
        },
        [this](const Space &space) {
            m_is_measuring = false;
            const std::map<QString, qint64> last = std::exchange(m_loaded, space.loaded);
            const bool is_other = std::exchange(m_free_space, space.free) != space.free || last != m_loaded;
            QStringList others;
            for (const auto &[region, loaded] : m_loaded) {
                const auto before = last.find(region);
                if (before == last.end() || before->second != loaded) others << region;
            }
            for (const QString &region : std::as_const(others)) emit regionChanged(region);
            if (is_other) emit spaceChanged();
            if (std::exchange(m_measures_again, false)) measureSpace();
        });
}

std::optional<qint64> MapManager::availableSpace() const {
    if (m_free_space < 0) return std::nullopt;
    qint64 ret = m_free_space - store()->reserve();
    for (const auto &[id, entry] : store()->installed().regions) {
        if (!entry.wanted) continue;
        const std::optional<MapRegion> map = region(id);
        /* what is there already isn't free any more */
        if (map && !map->installed_build && map->state != MapState::Failed)
            ret -= std::max<qint64>(map->new_size - map->loaded, 0);
    }
    return ret;
}

qint64 MapManager::missingSpace(const MapRegion &region, const std::optional<qint64> &available) {
    /* nobody knows how much of an update is the same as before */
    if (!available || !region.new_size || region.installed_build || region.is_wanted) return 0;
    return std::max<qint64>(std::max(region.new_size, region.new_download) - *available, 0);
}

#pragma endregion
#pragma region Commands

bool MapManager::install(const QString &region, const QString &kind) {
    if (m_move) return false;
    const CatalogRegion *const known = m_catalog ? m_catalog->region(region) : nullptr;
    if (!known || known->isGroup() || (!kind.isEmpty() && !known->kind(kind))) return false;
    const QString chosen = kind.isEmpty() ? kindFor(region, *known) : kind;
    if (!hasBetter(region, *known, chosen)) return false;
    wantInstead(*known, chosen);
    return true;
}

/** Install a build, and not another one that may be wanted now */
void MapManager::wantInstead(const CatalogRegion &offered, const QString &chosen) {
    const QString region = offered.id;
    /* Trying again after a failure would load it from the server. The row of the file is still there. */
    whenOpen(offered.manifest.isLocalFile() ? QString() : region, [this, region, chosen, offered] {
        const std::optional<WantedMap> last = store()->region(region).wanted;
        const bool is_same = last && last->manifest_sha256 == offered.manifest_sha256 && last->kind == chosen &&
                             last->isFromFile() == offered.manifest.isLocalFile();
        if (!is_same) {
            /* the key is public, so without a signature it says nothing */
            const bool is_accepted = last && last->is_accepted && !last->key.isEmpty() && last->key == offered.key &&
                                     !offered.signature.isEmpty();
            if (last) drop(region);
            want(region, offered, chosen, is_accepted);
        }
        else if (last->state != WantedState::Queued) {
            changeRegion(region, [](InstalledRegion &entry) {
                entry.wanted->state = WantedState::Queued;
                entry.wanted->failure.clear();
            });
        }
        m_problems.erase(region);
        startNext();
    });
}

void MapManager::want(const QString &region, const CatalogRegion &offered, const QString &kind, bool is_accepted) {
    WantedMap wanted;
    wanted.build = offered.build;
    wanted.kind = kind;
    wanted.manifest = offered.manifest;
    wanted.manifest_size = offered.manifest_size;
    wanted.manifest_sha256 = offered.manifest_sha256;
    wanted.signature = offered.signature;
    wanted.key = offered.key;
    wanted.is_accepted = is_accepted;
    wanted.names = offered.names;
    for (const auto &[id, entry] : store()->installed().regions) {
        if (entry.wanted) wanted.order = std::max(wanted.order, entry.wanted->order + 1);
    }
    changeRegion(region, [&](InstalledRegion &entry) { entry.wanted = wanted; });
}

/** Forget what is wanted. Its files are deleted later. */
void MapManager::drop(const QString &region) {
    m_problems.erase(region);
    m_questions.erase(region);
    m_goes_anyway.erase(region);
    if (m_job && m_job->region == region) stopJob();
    m_loaded.erase(region);
    changeRegion(region, [](InstalledRegion &entry) {
        if (entry.wanted && !entry.wanted->folder.isEmpty()) entry.garbage << entry.wanted->folder;
        entry.wanted.reset();
    });
}

void MapManager::pause(const QString &region) {
    const InstalledRegion now = store()->region(region);
    if (!now.wanted || now.wanted->state == WantedState::Paused) return;
    whenOpen(region, [this, region] {
        m_questions.erase(region);
        m_problems.erase(region);
        if (m_job && m_job->region == region) stopJob();
        changeRegion(region, [](InstalledRegion &entry) {
            if (!entry.wanted) return;
            entry.wanted->state = WantedState::Paused;
            entry.wanted->failure.clear();
        });
        startNext();
    });
}

void MapManager::resume(const QString &region) {
    if (m_move) return;
    if (const std::optional<WantedMap> wanted = store()->region(region).wanted; wanted && wanted->isFromFile()) {
        /* never from the server instead. The stick can have another letter now. */
        const auto same = [&](const MapFile &file) { return file.region.manifest_sha256 == wanted->manifest_sha256; };
        if (const auto file = std::ranges::find_if(m_files, same); file != m_files.end()) {
            changeRegion(region, [&](InstalledRegion &entry) {
                if (entry.wanted) entry.wanted->manifest = file->region.manifest;
            });
        }
        return queue(region);
    }
    /* What was wanted may not exist on the server any more. The same build can also have been published again. */
    const CatalogRegion *const offered = m_catalog ? m_catalog->region(region) : nullptr;
    const std::optional<WantedMap> wanted = store()->region(region).wanted;
    const bool is_other = offered && !offered->isGroup() &&
                          (!wanted || offered->build > wanted->build ||
                           (offered->build == wanted->build && offered->manifest_sha256 != wanted->manifest_sha256));
    if (is_other && install(region, wanted && offered->kind(wanted->kind) ? wanted->kind : QString())) return;
    if (!wanted) return;
    queue(region);
}

/** Go on with what is wanted */
void MapManager::queue(const QString &region) {
    if (m_job && m_job->region == region && !m_job->is_ending) {
        if (!m_job->is_from_file && m_downloader && (m_job->step == Step::Manifest || m_job->step == Step::Files))
            m_downloader->resume();
        return;
    }
    whenOpen(region, [this, region] {
        m_problems.erase(region);
        /* the storage was removed before it could be written there */
        if (!store()->region(region).wanted) {
            install(region);
            return;
        }
        changeRegion(region, [](InstalledRegion &entry) {
            if (!entry.wanted) return;
            entry.wanted->state = WantedState::Queued;
            entry.wanted->failure.clear();
        });
        startNext();
    });
}

void MapManager::cancel(const QString &region) {
    if (!store()->region(region).wanted) {
        /* the one that couldn't begin */
        if (m_problems.erase(region)) emit regionChanged(region);
        return;
    }
    whenOpen(region, [this, region] {
        drop(region);
        refresh();
        measureSpace();
        startNext();
    });
}

bool MapManager::remove(const QString &region) {
    if (m_move) return false;
    const InstalledRegion now = store()->region(region);
    if (now.active.isEmpty() && now.previous.isEmpty() && !now.wanted) return false;
    /* Without the name of the region: a map that couldn't be removed is still a good one, and resume() would install
     * it. */
    whenOpen(QString(), [this, region] {
        drop(region);
        changeRegion(region, [](InstalledRegion &entry) {
            if (!entry.active.isEmpty()) entry.garbage << entry.active;
            entry.garbage << entry.previous;
            entry.garbage.removeDuplicates();
            entry.active.clear();
            entry.previous.clear();
            entry.accepted = {};
        });
        m_damaged.erase(region);
        if (const auto found = m_found.find(region); found != m_found.end() && found->second.is_own)
            m_found.erase(found);
        refresh();
        measureSpace();
        startNext();
    });
    return true;
}

std::optional<MakerQuestion> MapManager::question(const QString &region) const {
    const auto found = m_questions.find(region);
    return found == m_questions.end() ? std::nullopt : std::optional(found->second);
}

void MapManager::answer(const QString &region, bool is_accepted) {
    const auto found = m_questions.find(region);
    if (found == m_questions.end()) return;
    if (!is_accepted) return cancel(region);
    m_questions.erase(found);
    /* it is about the map that is used now only when the new one is ready */
    changeRegion(region, [](InstalledRegion &entry) {
        if (entry.wanted) entry.wanted->is_accepted = true;
    });
    startNext();
}

#pragma endregion
#pragma region Installing

MapWatcher MapManager::watcher() const {
    const std::shared_ptr<Progress> progress = m_job->progress;
    return {
        .stop = std::shared_ptr<const std::atomic<bool>>(progress, &progress->stop),
        .progress = [progress](qint64 done, qint64 total) {
            progress->done = done;
            progress->total = total;
        }};
}

void MapManager::startNext() {
    if (m_job || m_move || !m_is_open || !m_is_loaded) return;
    const bool must_wait = mustWaitForWifi();
    QString next;
    qint64 first = 0;
    for (const auto &[id, entry] : store()->installed().regions) {
        if (!entry.wanted || entry.wanted->state != WantedState::Queued || m_questions.contains(id)) continue;
        if (must_wait && !entry.wanted->isFromFile() && !m_goes_anyway.contains(id)) continue;
        if (!next.isEmpty() && entry.wanted->order >= first) continue;
        next = id;
        first = entry.wanted->order;
    }
    if (next.isEmpty()) return;
    m_job = Job();
    m_job->number = ++m_last_job;
    m_job->region = next;
    const WantedMap wanted = store()->region(next).wanted.value_or(WantedMap());
    m_job->names = wanted.names;
    m_job->is_from_file = wanted.isFromFile();
    updateTick();
    emit regionChanged(next);
    work(
        [this, next, watcher = watcher()] { return store()->begin(next, watcher); },
        [this, number = m_job->number](const MapStore::Begun &begun) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            if (begun.problem) return fail(begun.problem);
            if (begun.is_done) return finished();
            m_job->step = Step::Manifest;
            download(begun.manifest);
        });
}

/** Whoever uses the files is told to stop. The answer of the last step then ends the job. */
void MapManager::stopJob() {
    if (m_job->is_ending) return;
    if (m_job->step == Step::Files)
        m_loaded[m_job->region] = std::max(m_loaded[m_job->region], m_job->loaded + fileStatus().received);
    m_job->is_ending = true;
    m_job->progress->stop = true;
    if (!m_job->is_from_file && (m_job->step == Step::Manifest || m_job->step == Step::Files)) m_downloader->pause();
}

void MapManager::endJob() {
    const QString region = m_job->region;
    m_job.reset();
    updateTick();
    emit regionChanged(region);
    if (std::exchange(m_cleans_later, false)) refresh();
    measureSpace();
    startNext();
}

void MapManager::fail(const MapProblem &reason) {
    const QString region = m_job->region;
    MapProblem problem = reason;
    if (problem.failure == MapFailure::Damaged && m_job->is_from_file) problem.failure = MapFailure::DamagedFile;
    qCWarning(lcCore).noquote() << "Can't install the map" << region + ":" << problem.text();
    if (problem.failure == MapFailure::NoStorage || problem.failure == MapFailure::InUse ||
        problem.failure == MapFailure::NewerVersion) {
        m_is_open = false;
        m_problem = problem;
    }
    m_problems[region] = problem.failure == MapFailure::Stopped ? MapProblem(MapFailure::Unknown) : problem;
    changeRegion(region, [&](InstalledRegion &entry) {
        if (!entry.wanted) return;
        entry.wanted->state = WantedState::Failed;
        entry.wanted->failure = MapProblem::nameOf(problem.failure);
    });
    endJob();
}

DownloadStatus MapManager::fileStatus() const {
    if (!m_job->is_from_file) return m_downloader ? m_downloader->status() : DownloadStatus();
    DownloadStatus ret;
    ret.state = DownloadState::Downloading;
    ret.received = m_job->progress->done;
    return ret;
}

void MapManager::copyFile(const DownloadRequest &request) {
    m_job->progress->done = m_job->progress->total = 0;
    work(
        [this, request, watcher = watcher()] { return store()->copyFile(request, watcher); },
        [this, number = m_job->number, size = request.size](const MapProblem &problem) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            if (problem) return fail(problem);
            fileIsThere(size);
        });
}

void MapManager::fileIsThere(qint64 size) {
    if (m_job->step == Step::Manifest) return prepare();
    m_job->loaded += size;
    m_job->next++;
    loadNextFile();
}

void MapManager::download(const DownloadRequest &request) {
    m_job->last_received = -1;
    if (m_job->is_from_file) return copyFile(request);
    if (!m_downloader) {
        m_downloader = std::make_unique<Downloader>(m_options.downloads);
        connect(m_downloader.get(), &Downloader::statusChanged, this, &MapManager::downloadChanged);
    }
    m_downloader->start(request);
}

void MapManager::downloadChanged(const DownloadStatus &status) {
    if (!m_job || m_job->is_from_file || (m_job->step != Step::Manifest && m_job->step != Step::Files)) return;
    const bool has_ended = status.state == DownloadState::Finished || status.state == DownloadState::Failed ||
                           status.state == DownloadState::Paused || status.state == DownloadState::Idle;
    if (m_job->is_ending) {
        if (has_ended) endJob();
        return;
    }
    if (status.state == DownloadState::Finished) return fileIsThere(status.size);
    if (status.state != DownloadState::Failed) {
        emit regionChanged(m_job->region);
        return;
    }
    MapProblem problem(status.failure == DownloadFailure::DiskFull ? MapFailure::NoSpace : MapFailure::Download);
    problem.download = status.failure;
    problem.missing = status.missing;
    if (status.failure != DownloadFailure::WriteError) return fail(problem);
    /* the disk may be gone, that is something else for the user */
    m_job->step = Step::Prepare;
    work(
        [this] { return store()->open(); },
        [this, number = m_job->number, problem](MapFailure failure) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            fail(failure == MapFailure::None ? problem : MapProblem(failure));
        });
}

void MapManager::prepare() {
    m_job->step = Step::Prepare;
    m_job->progress->done = m_job->progress->total = 0;
    emit regionChanged(m_job->region);
    work(
        [this, region = m_job->region, key = m_catalog_key, watcher = watcher()] {
            return store()->prepare(region, key, watcher);
        },
        [this, number = m_job->number](const MapStore::Prepared &prepared) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            if (prepared.problem) return fail(prepared.problem);
            if (prepared.question) {
                /* the others don't have to wait for the answer */
                const QString region = m_job->region;
                m_questions[region] = *prepared.question;
                endJob();
                emit questionAsked(region);
                return;
            }
            m_job->files = prepared.files;
            for (const DownloadRequest &file : m_job->files) m_job->total += file.size;
            loadNextFile();
        });
}

void MapManager::loadNextFile() {
    if (m_job->next == m_job->files.size()) return finish();
    m_job->step = Step::Files;
    download(m_job->files[m_job->next]);
    emit regionChanged(m_job->region);
}

void MapManager::finish() {
    m_job->step = Step::Finish;
    m_job->progress->done = m_job->progress->total = 0;
    emit regionChanged(m_job->region);
    work(
        [this, region = m_job->region, watcher = watcher()] { return store()->finish(region, watcher); },
        [this, number = m_job->number](const MapProblem &problem) {
            if (!isCurrent(number)) return;
            /* even if the user has just stopped it: this was faster */
            if (!problem) return finished();
            if (m_job->is_ending) return endJob();
            fail(problem);
        });
}

void MapManager::finished() {
    m_problems.erase(m_job->region);
    m_damaged.erase(m_job->region);
    m_goes_anyway.erase(m_job->region);
    m_job->step = Step::Finish;
    /* it is only shown as installed when it was found there */
    work(
        [this] { return store()->findAll(); },
        [this, number = m_job->number](const MapStore::Maps &maps) {
            if (!isCurrent(number)) return;
            /* If it was removed or cancelled meanwhile, the end of the job looks again. A pause was just too late. */
            const bool looks_again = m_cleans_later;
            const QStringList ready = looks_again ? QStringList() : useMaps(maps);
            endJob();
            if (!looks_again) announce(ready);
        });
}

void MapManager::updateTick() {
    if ((m_job || m_check || m_move) == m_tick.isActive()) return;
    if (m_tick.isActive()) return m_tick.stop();
    m_since_tick.start();
    m_tick.start(progress_interval);
}

void MapManager::tick() {
    const double seconds = static_cast<double>(m_since_tick.restart()) / 1000;
    if (m_check && !m_check->left.isEmpty()) {
        const QString region = m_check->left.first();
        emit regionChanged(region);
    }
    if (m_move) emit moveChanged();
    if (!m_job) return;
    if (m_job->step == Step::Files) {
        /* What was there already isn't a part of the speed. While it waits for the network, nothing comes. */
        const DownloadStatus status = fileStatus();
        const bool is_waiting = status.state == DownloadState::Waiting;
        if (status.state == DownloadState::Downloading || is_waiting) {
            if (m_job->last_received >= 0)
                m_job->speed.add(is_waiting ? 0 : std::max<qint64>(status.received - m_job->last_received, 0), seconds);
            m_job->last_received = status.received;
        }
        else
            m_job->last_received = -1;
    }
    emit regionChanged(m_job->region);
}

#pragma endregion
#pragma region Files

/** Runs in a thread that can outlive the manager, so it only uses what it gets */
MapManager::Look MapManager::look(
    const MapManagerOptions &options, const QString &used, const std::vector<Drive> &last, bool reads_all,
    const std::atomic<bool> &stop) {
    const NoDiskDialogs quiet;
    const std::vector<StorageDrive> drives = options.drives();
    Look ret;
    ret.has_read = !stop && (reads_all || !std::ranges::equal(last, drives, &StorageDrive::isSame));
    if (ret.has_read) ret.files = find_map_files(drives, options.store.reader, stop);
    const auto has_maps = [](const QString &folder) { return MapStore(folder).isUsed(); };
    bool is_there = (options.inner_folder.isEmpty() || used == options.inner_folder) && QFileInfo(used).isDir();
    for (const StorageDrive &drive : drives) {
        Drive found{drive};
        const QString place = placeOn(drive);
        is_there = is_there || place == used;
        if (!options.inner_folder.isEmpty() && !stop) {
            const QFileInfo folder(QFileInfo::exists(place) ? place : drive.folder);
            found.can_write = !drive.is_read_only && folder.isWritable();
            found.has_maps = has_maps(place);
            const auto before = std::ranges::find(last, drive.folder, &StorageDrive::folder);
            if (ret.has_read || before == last.end() || before->has_maps != found.has_maps)
                found.maps = MapStore(place, options.store).finishedMaps();
            else
                found.maps = before->maps;
        }
        ret.drives.push_back(std::move(found));
    }
    ret.is_folder_empty = is_there && !has_maps(used);
    if (options.inner_folder.isEmpty() || stop) return ret;
    if (ret.has_read) {
        for (const PlacedMap &map : MapStore(used, options.store).finishedMaps()) ret.known_manifests << map.manifest;
    }
    MapStoreOptions inside = options.store;
    inside.may_create_folder = true;
    ret.inner_space = MapStore(options.inner_folder, inside).freeSpace();
    ret.inner_has_maps = has_maps(options.inner_folder);
    return ret;
}

void MapManager::lookForFiles(bool reads_all) {
    if (!m_options.drives || (m_is_looking && (m_reads_all || !reads_all))) return;
    m_reads_all = reads_all;
    if (reads_all) emit filesChanged();
    /* it only looks at the names of the drives now, and then it begins again */
    if (std::exchange(m_is_looking, true)) return;
    /* the rest of the options can belong to somebody who is gone then */
    MapManagerOptions options;
    options.store = m_options.store;
    options.drives = m_options.drives;
    options.inner_folder = m_options.inner_folder;
    m_look_thread->start([looker = m_looker, options, used = folder(), last = m_drives, reads_all] {
        const Look found = look(options, used, last, reads_all, looker->stop);
        const std::lock_guard lock(looker->mutex);
        if (MapManager *const manager = looker->manager)
            QMetaObject::invokeMethod(
                manager, [manager, found, reads_all] { manager->useLook(found, reads_all); }, Qt::QueuedConnection);
    });
}

void MapManager::useLook(const Look &look, bool reads_all) {
    const std::vector<MapPlace> last = places();
    const bool was_empty = isStorageEmpty();
    m_is_looking = false;
    m_drives = look.drives;
    m_inner_space = look.inner_space;
    m_inner_has_maps = look.inner_has_maps;
    m_is_folder_empty = look.is_folder_empty;
    if (look.has_read) m_known_manifests = look.known_manifests;
    if (m_reads_all && !reads_all) {
        m_reads_all = false;
        return lookForFiles(true);
    }
    m_reads_all = false;
    if (look.has_read) {
        m_has_looked = true;
        m_files = look.files;
        emit filesChanged();
    }
    else if (last != places() || was_empty != isStorageEmpty())
        emit placesChanged();
}

MapFileUse MapManager::useOf(const MapFile &file) const {
    if (file.region.id.isEmpty()) return MapFileUse::None;
    const QString &id = file.region.id;
    const InstalledRegion entry = store()->region(id);
    /* a download would be lost without a question */
    if (entry.wanted &&
        (entry.wanted->state != WantedState::Failed || entry.wanted->manifest_sha256 == file.region.manifest_sha256))
        return MapFileUse::Running;
    /* there is no place for it, and it isn't known what is on the card */
    if (isStorageMissing() || problemOf(file)) return MapFileUse::None;
    const auto found = m_found.find(id);
    const qint64 build = found == m_found.end() ? 0 : found->second.package->build;
    if (!hasBetter(id, file.region, kindFor(id, file.region)))
        return build > file.region.build ? MapFileUse::Older : MapFileUse::Installed;
    if (!build && !brokenBuild(id)) return MapFileUse::New;
    if (build > file.region.build) return MapFileUse::Older;
    return build == file.region.build || !build ? MapFileUse::Repair : MapFileUse::Update;
}

MapProblem MapManager::problemOf(const MapFile &file) const {
    if (file.problem) return file.problem;
    /* A file can have other routes than the installed map. None at all would be less than before. */
    const auto found = m_found.find(file.region.id);
    const bool has_routes = found != m_found.end() && found->second.package->routing;
    if (has_routes && kindFor(file.region.id, file.region) == QLatin1String("none")) return MapFailure::LessThanNow;
    return {};
}

bool MapManager::installFile(const QString &path) {
    if (m_move) return false;
    const auto file = std::ranges::find(m_files, path, &MapFile::path);
    if (file == m_files.end()) return false;
    const MapFileUse use = useOf(*file);
    if (use != MapFileUse::New && use != MapFileUse::Update && use != MapFileUse::Repair) return false;
    wantInstead(file->region, kindFor(file->region.id, file->region));
    return true;
}

#pragma endregion
#pragma region Place

/** Not the drive itself: there can be anything else on it */
QString MapManager::placeOn(const StorageDrive &drive) { return QDir(drive.folder).filePath("navit-maps"); }

std::vector<MapPlace> MapManager::places() const {
    /* a smaller one couldn't have any country with its routes and the search */
    constexpr qint64 min_size = 1'000'000'000;
    std::vector<MapPlace> ret;
    if (m_options.inner_folder.isEmpty()) return ret;
    const QString used = folder();
    const qint64 needed = std::accumulate(m_found.begin(), m_found.end(), qint64(0), [](qint64 sum, const auto &entry) {
        return sum + entry.second.size;
    });
    const auto missing = [&](qint64 free, bool has_maps) {
        /* some of them can be there already */
        if (free < 0 || has_maps) return qint64(0);
        return std::max<qint64>(needed + m_options.store.reserve - free, 0);
    };
    ret.push_back(
        {.folder = m_options.inner_folder,
         .name = {},
         .is_inside = true,
         .free = m_inner_space,
         .missing = missing(m_inner_space, m_inner_has_maps),
         .is_used = used == m_options.inner_folder,
         .is_there = true});
    for (const Drive &drive : m_drives) {
        const QString place = placeOn(drive);
        const bool is_used = place == used;
        if (!is_used && (!drive.can_write || (drive.size >= 0 && drive.size < min_size))) continue;
        ret.push_back(
            {.folder = place,
             .name = drive.name,
             .free = drive.free,
             .missing = is_used ? 0 : missing(drive.free, drive.has_maps),
             .is_used = is_used,
             .is_there = true});
    }
    /* before the first look nobody knows what is there */
    if (std::ranges::none_of(ret, &MapPlace::is_used))
        ret.push_back(
            {.folder = used,
             .name = m_settings.get().drive,
             .is_used = true,
             .is_there = m_is_open && !isStorageMissing()});
    return ret;
}

bool MapManager::canMove() const {
    if (m_options.inner_folder.isEmpty() || m_move || m_job || !m_is_loaded) return false;
    /* what can't be written any more should still be saved */
    if (m_problem && m_problem.failure != MapFailure::NoStorage && m_problem.failure != MapFailure::WriteError)
        return false;
    return isStorageMissing() || std::ranges::none_of(store()->installed().regions, [](const auto &entry) {
               return entry.second.wanted.has_value();
           });
}

bool MapManager::moveTo(const QString &folder, const QByteArrayList &accepted) {
    if (!canMove()) return false;
    const std::vector<MapPlace> all = places();
    const auto place = std::ranges::find(all, folder, &MapPlace::folder);
    if (place == all.end() || place->is_used || !place->is_there) return false;
    startMove(place->folder, place->name, false, accepted);
    return true;
}

bool MapManager::useEmptyStorage() {
    if (!isStorageEmpty() || m_move || m_job || !m_is_loaded) return false;
    startMove(folder(), m_settings.get().drive, false, {});
    return true;
}

std::vector<PlacedMap> MapManager::mapsAt(const QString &folder) const {
    const auto found =
        std::ranges::find_if(m_drives, [&](const StorageDrive &drive) { return placeOn(drive) == folder; });
    return found == m_drives.end() ? std::vector<PlacedMap>() : found->maps;
}

/** @return The makers whose maps are installed, and the one of the list */
static QByteArrayList accepted_keys(const InstalledMaps &installed, const QByteArray &catalog_key) {
    QByteArrayList ret;
    if (!catalog_key.isEmpty()) ret << catalog_key;
    for (const auto &[region, entry] : installed.regions) {
        if (!entry.accepted.key.isEmpty()) ret << entry.accepted.key;
    }
    return ret;
}

std::vector<PlacedMap> MapManager::unknownMapsAt(const QString &folder) const {
    const AcceptedMaps accepted{
        .keys = accepted_keys(store()->installed(), m_catalog_key), .manifests = m_known_manifests};
    std::vector<PlacedMap> ret = mapsAt(folder);
    std::erase_if(ret, [&](const PlacedMap &map) { return accepted.has(map); });
    return ret;
}

void MapManager::cancelMove() {
    if (!m_move || m_move->is_ending) return;
    m_move->is_ending = true;
    m_move->progress->is_cancelled = true;
    m_move->progress->stop = true;
    /* The program can end before the worker notices it, and then it must not go on with the next start */
    m_settings.change([](MapSettings &settings) {
        settings.moving_to.clear();
        settings.moving_name.clear();
        settings.moving_accepted.clear();
    });
    m_saver.start([this] { m_settings.save(); });
    emit moveChanged();
}

std::optional<MapMove> MapManager::move() const {
    if (!m_move) return std::nullopt;
    return MapMove{
        .name = m_move->name,
        .done = m_move->progress->done,
        .total = m_move->progress->total,
        .is_ending = m_move->is_ending};
}

void MapManager::resumeMove() {
    /* It is off if the configuration has got another folder. Without the maps there is nothing to move now. */
    const MapSettings settings = m_settings.get();
    if (m_options.inner_folder.isEmpty() || settings.moving_to.isEmpty() || !m_is_loaded || m_move ||
        isStorageMissing())
        return;
    startMove(settings.moving_to, settings.moving_name, true, settings.moving_accepted);
}

void MapManager::startMove(const QString &folder, const QString &name, bool goes_on, const QByteArrayList &accepted) {
    stopChecking();
    m_move_problem = {};
    m_move = Move{.folder = folder, .name = name};
    updateTick();
    const MoveOrder order{
        .folder = folder,
        .name = name,
        .goes_on = goes_on,
        .leaves_maps = isStorageMissing(),
        .accepted = {.keys = accepted_keys(store()->installed(), m_catalog_key), .manifests = accepted}};
    struct Result {
        MapProblem problem;
        MapStore::Maps maps;
        bool is_open = false;
    };
    work(
        [this, order, progress = m_move->progress] {
            Result ret;
            ret.problem = moveNow(order, progress);
            ret.maps = store()->findAll();
            ret.is_open = store()->isOpen();
            return ret;
        },
        [this](const Result &result) {
            m_move.reset();
            updateTick();
            const MapProblem &problem = result.problem;
            if (problem) {
                if (problem.failure != MapFailure::Stopped) {
                    m_move_problem = problem;
                    qCWarning(lcCore).noquote() << "The maps can't be moved:" << problem.text();
                }
            }
            else {
                m_is_open = result.is_open;
                m_problem = {};
                m_is_folder_empty = false;
                /* these were about the other disk */
                m_problems.clear();
                m_questions.clear();
                emit folderChanged(this->folder());
            }
            /* they are the same ones as before, so nobody has to know that they are ready */
            useMaps(result.maps);
            emit moveChanged();
            emit regionsChanged();
            refresh();
            measureSpace();
            /* the user has to know which ones, before he tries it again */
            if (hasLookedForFiles()) lookForFiles(problem.failure == MapFailure::OtherMaps);
            startNext();
        });
    emit moveChanged();
    emit regionsChanged();
}

/** Whether one of the places() can be used. The folder of a card that was pulled out can still be there. */
bool MapManager::isDriveThere(const QString &folder) const {
    if (folder == m_options.inner_folder) return true;
    const std::vector<StorageDrive> drives = m_options.drives ? m_options.drives() : std::vector<StorageDrive>();
    return std::ranges::any_of(drives, [&](const StorageDrive &drive) { return placeOn(drive) == folder; });
}

/** @return Why there can't be maps. Only on a drive that is there: otherwise it would be a folder on the disk below. */
MapProblem MapManager::makeFolder(const QString &folder) const {
    /* the one of the configuration, which isn't on any of the drives */
    if (m_options.inner_folder.isEmpty()) return QFileInfo(folder).isDir() ? MapProblem() : MapFailure::NoStorage;
    if (folder == m_options.inner_folder) return QDir().mkpath(folder) ? MapProblem() : MapFailure::WriteError;
    if (!isDriveThere(folder)) return MapFailure::NoStorage;
    return QFileInfo(folder).isDir() || QDir().mkdir(folder) ? MapProblem() : MapFailure::WriteError;
}

/**
 * The settings on the disk decide where the maps are, so this is the order:
 *
 * 1. They say that the maps are being moved. After a restart it goes on.
 * 2. All maps are copied. They only count there when they are complete.
 * 3. The settings say that the maps are there, and that the other ones aren't needed any more.
 * 4. The other ones are deleted as soon as the program has closed them.
 */
MapProblem MapManager::moveNow(const MoveOrder &order, const std::shared_ptr<Progress> &progress) {
    const QString &folder = order.folder;
    const bool leaves_maps = order.leaves_maps;
    const std::shared_ptr<MapStore> old = store();
    const MapSettings before = m_settings.get();
    const auto at = [this](const char *step) {
        if (m_options.store.at_step) m_options.store.at_step(step);
    };
    const auto forgetTarget = [](MapSettings &settings) {
        settings.moving_to.clear();
        settings.moving_name.clear();
        settings.moving_accepted.clear();
    };
    const auto giveUp = [&](const MapProblem &problem) {
        at("forget the other place");
        m_settings.change(forgetTarget);
        m_settings.save();
        return problem;
    };
    const bool is_same = folder == old->folder();
    if (is_same && old->isUsed()) old->open(); /* the right card is back */
    if (is_same && (!leaves_maps || old->isUsed())) return giveUp({});
    if (progress->is_cancelled) return giveUp(MapFailure::Stopped);
    if (!leaves_maps && !rememberedMaps().empty() && !old->isUsed() && !m_options.store.may_create_folder)
        return giveUp(MapFailure::NoStorage);
    /* what was changed just now */
    if (!leaves_maps && old->isOpen()) old->save();
    if (const MapProblem problem = makeFolder(folder)) return giveUp(problem);
    /* its last maps can still be there, and only one can have the right to change something */
    m_last_stores.erase(folder);
    if (!is_same) {
        m_settings.change([&](MapSettings &settings) {
            if (progress->is_cancelled) return;
            settings.moving_to = folder;
            settings.moving_name = order.name;
            settings.moving_accepted = order.accepted.manifests;
        });
        at("remember the other place");
        if (!m_settings.save()) return giveUp({MapFailure::WriteError, "map_settings.json"});
    }

    MapStoreOptions options = m_options.store;
    options.may_create_folder = folder == m_options.inner_folder;
    const auto next = std::make_shared<MapStore>(folder, options);
    next->setInUse(m_maps_in_use.value_or(QStringList()));
    MapProblem problem = next->open();
    if (!problem && folder != m_options.inner_folder) {
        AcceptedMaps accepted = order.accepted;
        if (!leaves_maps) {
            for (const PlacedMap &map : old->finishedMaps()) accepted.manifests << map.manifest;
        }
        /* nothing at all is done with the maps of somebody else */
        if (const MapProblem others = next->adopt(accepted)) return giveUp(others);
    }
    if (!problem && leaves_maps) next->cleanUp();
    if (!problem && !leaves_maps) {
        const MapWatcher watcher{
            .stop = std::shared_ptr<const std::atomic<bool>>(progress, &progress->stop),
            .progress = [progress](qint64 done, qint64 total) {
                progress->done = done;
                progress->total = total;
            }};
        problem = next->takeMapsFrom(*old, order.goes_on, watcher);
    }
    /* the end of the program isn't the end of this */
    if (problem.failure == MapFailure::Stopped && m_is_ending && !progress->is_cancelled) return problem;
    if (problem) {
        next->undoTaking();
        return giveUp(problem);
    }

    m_settings.change([&](MapSettings &settings) {
        forgetTarget(settings);
        if (!m_options.inner_folder.isEmpty()) {
            settings.folder = folder == m_options.inner_folder ? QString() : folder;
            settings.drive = order.name;
        }
        settings.maps_folder = folder;
        settings.moved_from.removeAll(folder);
        if (leaves_maps)
            settings.maps.clear();
        else if (!settings.moved_from.contains(old->folder()))
            settings.moved_from << old->folder();
    });
    at("use the other place");
    if (!m_settings.save()) {
        m_settings.change([&](MapSettings &settings) {
            settings.folder = before.folder;
            settings.drive = before.drive;
            settings.moved_from = before.moved_from;
            settings.maps = before.maps;
            settings.maps_folder = before.maps_folder;
        });
        next->undoTaking();
        return giveUp({MapFailure::WriteError, "map_settings.json"});
    }
    at("after the other place");
    {
        const std::lock_guard lock(m_store_mutex);
        m_store = next;
    }
    if (!leaves_maps) m_last_stores[old->folder()] = old;
    deleteMovedMaps();
    return {};
}

void MapManager::deleteMovedMaps() {
    if (!m_maps_in_use || !store()->isOpen()) return;
    QStringList done;
    for (const QString &folder : m_settings.get().moved_from) {
        if (deleteMovedMaps(folder)) done << folder;
    }
    if (done.isEmpty()) return;
    if (m_options.store.at_step) m_options.store.at_step("forget the last place");
    m_settings.change([&](MapSettings &settings) {
        for (const QString &folder : std::as_const(done)) settings.moved_from.removeAll(folder);
    });
    m_settings.save();
}

/** @return Whether nothing is left there. Otherwise it is tried again later. */
bool MapManager::deleteMovedMaps(const QString &folder) {
    /* somebody could have changed the configuration */
    if (QFileInfo(folder).canonicalFilePath() == QFileInfo(store()->folder()).canonicalFilePath()) return false;
    std::shared_ptr<MapStore> &last = m_last_stores[folder];
    if (!last) {
        MapStoreOptions options = m_options.store;
        options.may_create_folder = false;
        last = std::make_shared<MapStore>(folder, options);
    }
    if (last->isUsed()) {
        if (last->open() != MapFailure::None) return false;
        last->setInUse(*m_maps_in_use);
        if (!last->deleteMoved(*store())) return false;
    }
    else if (!isDriveThere(folder))
        return false;
    m_last_stores.erase(folder);
    return true;
}

std::map<QString, MapSettings::KnownMap> MapManager::rememberedMaps() const {
    const MapSettings settings = m_settings.get();
    return settings.maps_folder == folder() ? settings.maps : std::map<QString, MapSettings::KnownMap>();
}

/** So that the user can see later what is on a card that isn't there */
void MapManager::rememberMaps() {
    std::map<QString, MapSettings::KnownMap> maps;
    for (const auto &[id, found] : m_found)
        maps[id] = {.names = found.package->names, .build = found.package->build, .size = found.size};
    const QString folder = this->folder();
    if (const MapSettings last = m_settings.get(); last.maps == maps && last.maps_folder == folder) return;
    m_settings.change([&](MapSettings &settings) {
        settings.maps = std::move(maps);
        settings.maps_folder = folder;
    });
    m_saver.start([this] { m_settings.save(); });
}

#pragma endregion
#pragma region Check

void MapManager::checkMaps() {
    if (m_check || m_move) return;
    m_check = Check();
    for (const auto &[id, found] : m_found) m_check->left << id;
    updateTick();
    checkNext();
}

void MapManager::stopChecking() {
    if (!m_check) return;
    m_check->progress->stop = true;
    m_check.reset();
    updateTick();
    emit regionsChanged();
    emit checked();
}

void MapManager::checkNext() {
    while (!m_check->left.isEmpty() && !m_found.contains(m_check->left.first())) m_check->left.removeFirst();
    if (m_check->left.isEmpty()) return stopChecking();
    const QString region = m_check->left.first();
    const std::shared_ptr<Progress> progress = m_check->progress;
    progress->done = progress->total = 0;
    MapWatcher watcher{
        .stop = std::shared_ptr<const std::atomic<bool>>(progress, &progress->stop),
        .progress = [progress](qint64 done, qint64 total) {
            progress->done = done;
            progress->total = total;
        }};
    work(
        [this, folder = m_found.at(region).folder, watcher] {
            return std::pair(folder, store()->check(folder, watcher));
        },
        [this, region, progress](const std::pair<QString, QStringList> &result) {
            if (!m_check || m_check->progress != progress) return;
            /* it can have been replaced since then */
            const auto found = m_found.find(region);
            if (found != m_found.end() && found->second.folder == result.first) {
                m_damaged.erase(region);
                if (!result.second.isEmpty()) {
                    m_damaged[region] = result.second;
                    qCWarning(lcCore) << "The map" << region << "is damaged:" << result.second;
                }
            }
            m_check->left.removeFirst();
            emit regionChanged(region);
            /* somebody could have stopped it because of that */
            if (m_check && m_check->progress == progress) checkNext();
        });
    /* the last thing here, because whoever gets this can stop the check or remove the map */
    emit regionChanged(region);
}

#pragma endregion
#pragma region Catalog

MapManager::CheckedCatalog MapManager::checkCatalog(
    const QByteArray &json, const QByteArray &signature, const QByteArray &key) const {
    CheckedCatalog ret{.json = json, .signature = signature};
    const auto fits = [&](const QByteArray &known) { return Signature::fits(json, signature, known); };
    const bool is_known =
        std::ranges::any_of(Signature::knownKeys(), fits) || std::ranges::any_of(m_options.store.keys, fits);
    if (!is_known && !fits(key)) {
        ret.problem = MapFailure::WrongSignature;
        return ret;
    }
    if (!is_known) ret.key = key.toHex();
    QString error;
    std::optional<MapCatalog> catalog = MapCatalog::read(json, m_options.catalog, error);
    if (catalog)
        ret.catalog = std::make_shared<const MapCatalog>(std::move(*catalog));
    else
        ret.problem = {MapFailure::NotUsable, error};
    return ret;
}

void MapManager::readLastCatalog() {
    if (m_options.catalog.isEmpty() || m_options.catalog_file.isEmpty()) return;
    work(
        [this] {
            QFile file(m_options.catalog_file);
            CheckedCatalog ret;
            if (!file.open(QIODevice::ReadOnly) || file.size() > 2 * MapCatalog::max_size) return ret;
            const QJsonObject last = QJsonDocument::fromJson(file.readAll()).object();
            const auto bytes = [&](const char *name) {
                return QByteArray::fromBase64(last[QLatin1String(name)].toString().toLatin1());
            };
            if (last["url"].toString() != m_options.catalog.toString(QUrl::FullyEncoded)) return ret;
            ret = checkCatalog(bytes("catalog"), bytes("signature"), bytes("key"));
            return ret;
        },
        [this](const CheckedCatalog &checked) {
            if (!checked.catalog || m_catalog) return;
            m_catalog = checked.catalog;
            m_catalog_key = checked.key;
            emit regionsChanged();
            emit catalogChanged();
        });
}

void MapManager::loadCatalog(bool accepts_older) {
    if (m_catalog_load) {
        /* now somebody waits for it */
        m_catalog_load->is_automatic = false;
        m_catalog_load->accepts_older |= accepts_older;
        return;
    }
    startCatalog(accepts_older, false);
}

void MapManager::startCatalog(bool accepts_older, bool is_automatic) {
    if (m_options.catalog.isEmpty() || m_catalog_load) return;
    m_since_try.start();
    m_catalog_load = CatalogLoad();
    m_catalog_load->accepts_older = accepts_older;
    m_catalog_load->is_automatic = is_automatic;
    m_catalog_problem = {};
    m_asked_catalog.reset();
    loadCatalogFile(CatalogLoad::File::Catalog);
    emit catalogChanged();
}

void MapManager::loadCatalogFile(CatalogLoad::File file) {
    if (!m_small_download) {
        m_small_download = std::make_unique<SmallDownload>(m_options.downloads);
        connect(m_small_download.get(), &SmallDownload::finished, this, &MapManager::catalogLoaded);
    }
    m_catalog_load->file = file;
    QUrl url = m_options.catalog;
    if (file != CatalogLoad::File::Catalog)
        url.setPath(url.path() + QLatin1String(file == CatalogLoad::File::Signature ? ".sig" : ".pub"));
    m_small_download->start(url, file == CatalogLoad::File::Catalog ? MapCatalog::max_size : 1000);
}

void MapManager::catalogLoaded(DownloadFailure failure, const QByteArray &data) {
    if (!m_catalog_load) return;
    const CatalogLoad::File file = m_catalog_load->file;
    if (failure != DownloadFailure::None) {
        MapProblem problem = MapFailure::Download;
        problem.download = failure;
        if (failure == DownloadFailure::NotFound && file == CatalogLoad::File::Signature)
            problem = MapFailure::Unsigned;
        if (failure == DownloadFailure::NotFound && file == CatalogLoad::File::Key)
            problem = MapFailure::WrongSignature;
        return endCatalog(problem);
    }
    switch (file) {
        case CatalogLoad::File::Catalog:
            m_catalog_load->json = data;
            return loadCatalogFile(CatalogLoad::File::Signature);
        case CatalogLoad::File::Signature:
            m_catalog_load->signature = data;
            break;
        case CatalogLoad::File::Key:
            m_catalog_load->key = data;
            break;
    }
    checkLoadedCatalog();
}

void MapManager::checkLoadedCatalog() {
    work(
        [this, load = *m_catalog_load] { return checkCatalog(load.json, load.signature, load.key); },
        [this](CheckedCatalog checked) {
            if (!m_catalog_load) return;
            if (checked.problem.failure == MapFailure::WrongSignature) {
                /* The one of Navit has no key there. A new list could also have been published just now, between the
                 * files. */
                if (m_catalog_load->file == CatalogLoad::File::Signature)
                    return loadCatalogFile(CatalogLoad::File::Key);
                if (!std::exchange(m_catalog_load->is_second, true)) {
                    m_catalog_load->key.clear();
                    return loadCatalogFile(CatalogLoad::File::Catalog);
                }
            }
            if (checked.problem) return endCatalog(checked.problem);
            const bool is_same_maker = m_catalog && checked.key == m_catalog_key;
            if (is_same_maker && checked.catalog->number < m_catalog->number && !m_catalog_load->accepts_older)
                return endCatalog(MapFailure::Older);
            if (!checked.key.isEmpty() && !is_same_maker) {
                m_asked_catalog = std::move(checked);
                return endCatalog({});
            }
            useCatalog(checked);
            endCatalog({});
        });
}

void MapManager::endCatalog(const MapProblem &problem) {
    const bool is_download = problem.failure == MapFailure::Download;
    /* there is another try later, nobody has to know it */
    const bool is_quiet = is_download && m_catalog_load->is_automatic;
    m_catalog_load.reset();
    m_catalog_problem = is_quiet ? MapProblem() : problem;
    /* A wrong certificate is usually the page of a hotel or a café, where somebody has to accept something first. Every
     * other answer is one, so that a server that doesn't work isn't asked all the time. */
    if (!is_download ||
        (problem.download != DownloadFailure::NoConnection && problem.download != DownloadFailure::Untrusted))
        serverHasAnswered();
    if (problem) qCWarning(lcCore).noquote() << "Can't use the list of maps:" << problem.text();
    emit catalogChanged();
}

void MapManager::useCatalog(const CheckedCatalog &checked) {
    m_catalog = checked.catalog;
    m_catalog_key = checked.key;
    emit regionsChanged();
    if (m_options.catalog_file.isEmpty()) return;
    const QJsonObject json{
        {"version", 1},
        {"url", m_options.catalog.toString(QUrl::FullyEncoded)},
        {"catalog", QString::fromLatin1(checked.json.toBase64())},
        {"signature", QString::fromLatin1(checked.signature.toBase64())},
        {"key", QString::fromLatin1(QByteArray::fromHex(checked.key).toBase64())}};
    m_saver.start([file = m_options.catalog_file, data = QJsonDocument(json).toJson(QJsonDocument::Compact)] {
        const QString next = file + QStringLiteral(".new");
        if (!QDir().mkpath(QFileInfo(file).path()) || !DiskFiles::write(next, data) || !DiskFiles::rename(next, file))
            qCWarning(lcCore) << "Can't save the list of maps" << file;
    });
}

std::optional<MakerQuestion> MapManager::catalogQuestion() const {
    if (!m_asked_catalog) return std::nullopt;
    return MakerQuestion{
        .maker = m_asked_catalog->catalog->maker,
        .key = m_asked_catalog->key,
        .was_other = m_catalog != nullptr,
        .is_catalog = true};
}

void MapManager::answerCatalog(bool is_accepted) {
    if (!m_asked_catalog) return;
    const CheckedCatalog checked = *std::exchange(m_asked_catalog, std::nullopt);
    if (is_accepted) useCatalog(checked);
    emit catalogChanged();
}

#pragma endregion
#pragma region Updates

void MapManager::startUpdates() {
    m_since_answer.start();
    if (m_options.catalog.isEmpty()) return;
    if (m_options.network) {
        connect(m_options.network.get(), &NetworkWatcher::changed, this, &MapManager::networkChanged);
        /* asking the system can take a moment, and the program is just starting */
        QTimer::singleShot(0, this, [this] { m_options.network->start(); });
    }
    m_update_timer.setInterval(m_options.updates.look);
    connect(&m_update_timer, &QTimer::timeout, this, &MapManager::lookForUpdates);
    m_update_timer.start();
    QTimer::singleShot(m_options.updates.first, this, &MapManager::lookForUpdates);
}

void MapManager::saveSettings() {
    m_saver.start([this] { m_settings.save(); });
    emit settingsChanged();
}

bool MapManager::mustWaitForWifi() const {
    return needsWifi() && m_options.network && m_options.network->isCostly().value_or(false);
}

void MapManager::networkChanged() {
    /* What is unpacked or opened doesn't need the network any more. The rest goes on later where it was. */
    if (m_job && !m_job->is_from_file && m_job->step != Step::Finish && mustWaitForWifi() &&
        !m_goes_anyway.contains(m_job->region))
        stopJob();
    startNext();
    emit settingsChanged();
    emit regionsChanged();
}

void MapManager::setNeedsWifi(bool needs_wifi) {
    if (m_settings.get().needs_wifi == needs_wifi) return;
    m_settings.change([&](MapSettings &settings) { settings.needs_wifi = needs_wifi; });
    saveSettings();
    networkChanged();
}

void MapManager::downloadAnyway(const QString &region) {
    if (!store()->region(region).wanted) return;
    m_goes_anyway.insert(region);
    startNext();
    emit regionChanged(region);
}

void MapManager::setChecksUpdates(bool checks) {
    if (m_settings.get().checks_updates == checks) return;
    m_settings.change([&](MapSettings &settings) { settings.checks_updates = checks; });
    saveSettings();
    lookForUpdates();
}

bool MapManager::offersUpdateCheck() const {
    return !m_settings.get().checks_updates && !m_options.check_updates && m_catalog && hasMapWithUpdates();
}

/** Whether the list can tell anything new about the maps that are here */
bool MapManager::hasMapWithUpdates() const {
    return std::ranges::any_of(m_found, [](const auto &entry) { return entry.second.is_own; });
}

void MapManager::lookForUpdates() {
    /* A question of the last time is still there, and the answer to it comes first */
    if (!checksUpdates() || !m_is_loaded || m_move || m_catalog_load || m_asked_catalog || !hasMapWithUpdates()) return;
    if (!isCheckDue() || mustWaitForWifi()) return;
    qCDebug(lcCore) << "Asking for newer maps, the last time was" << lastCheck();
    startCatalog(false, true);
}

/**
 * @brief Whether a day has gone by since a server has answered
 *
 * The clock of a device can be wrong: without a battery it begins in 1970 at each start, and it can be corrected at any
 * moment. That must not become a check each time.
 */
bool MapManager::isCheckDue() {
    constexpr int tolerance = 3600, a_day = 24 * 3600; /* s */
    const UpdateTimes &times = m_options.updates;
    if (m_since_try.isValid() && m_since_try.durationElapsed() < times.try_again) return false;
    if (m_since_answer.durationElapsed() >= times.interval) return true;
    const QDateTime now = times.now();
    /* it was set by a day of the list, which can't be in the future by much */
    if (!now.isValid() || (m_catalog && m_catalog->created.isValid() && now.secsTo(m_catalog->created) > a_day))
        return false;
    if (m_last_look.isValid() && now.secsTo(m_last_look) > tolerance) m_is_clock_strange = true;
    m_last_look = now;
    const QDateTime last = lastCheck();
    if (last.isValid() && now.secsTo(last) > tolerance) {
        /* It was wrong then, or it is wrong now. In both cases a day from now is early enough. */
        m_settings.change([&](MapSettings &settings) { settings.checked = now; });
        saveSettings();
        return false;
    }
    if (m_is_clock_strange) return false;
    return !last.isValid() || last.msecsTo(now) >= std::chrono::milliseconds(times.interval).count();
}

void MapManager::serverHasAnswered() {
    m_since_answer.start();
    m_settings.change([now = m_options.updates.now()](MapSettings &settings) { settings.checked = now; });
    saveSettings();
}

bool MapManager::hasNewUpdates() const {
    if (!m_catalog || m_catalog->number == m_settings.get().seen_list) return false;
    return std::ranges::any_of(m_found, [this](const auto &entry) {
        const std::optional<MapRegion> known = region(entry.first);
        return known && known->state == MapState::UpdateAvailable;
    });
}

void MapManager::markUpdatesSeen() {
    if (!m_catalog || m_catalog->number == m_settings.get().seen_list) return;
    m_settings.change([number = m_catalog->number](MapSettings &settings) { settings.seen_list = number; });
    saveSettings();
}

#pragma endregion
