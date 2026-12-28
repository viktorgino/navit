#include "core/voice_manager.h"

#include <algorithm>
#include <utility>

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

#include "core/logging.h"
#include "core/speech.h"
#include "core/speech_backends.h"
#include "core/translations.h"

using namespace std::chrono_literals;

VoiceManager::VoiceManager(SpeechService &speech, const QString &folder, VoiceManagerOptions options, QObject *parent)
    : QObject(parent),
      m_speech(speech),
      m_options(std::move(options)),
      m_language(VoiceDescription::mainLanguage(m_options.language)),
      m_store(folder, m_options.store),
      m_settings(VoiceSettings::read(m_options.settings_file)) {
    for (VoiceSettings::Wanted &entry : m_settings.wanted) m_wanted.push_back({std::move(entry)});
    m_settings.wanted.clear();
    for (Wanted &entry : m_wanted) entry.problem = entry.failure;
    m_worker.setMaxThreadCount(1);
    m_worker.setThreadPriority(m_options.downloads.priority);
    m_worker.setObjectName("voices");
    m_saver.setMaxThreadCount(1);
    m_saver.setObjectName("voice settings");
    m_look_thread->setMaxThreadCount(1);
    m_look_thread->setObjectName("voice files");
    m_looker->manager = this;
    m_tick.setInterval(500ms);
    connect(&m_tick, &QTimer::timeout, this, [this] {
        if (m_job) emit voiceChanged(m_job->id);
    });
    connect(&m_speech, &SpeechService::speakingStarted, this, [this] {
        /* the way is more important than how a voice sounds */
        if (m_sample.backend) endSample({});
    });
    connect(&m_speech, &SpeechService::speakingEnded, this, [this] {
        if (!m_sample.id.isEmpty() && !m_sample.backend && m_sample.has_begun)
            endSample({});
        else
            saySample();
    });
    connect(&m_speech, &SpeechService::voicesChanged, this, &VoiceManager::useChanged);
    if (m_settings.speed != 0) m_speech.setSpeed(m_settings.speed);
    if (m_options.network && !m_options.catalog.isEmpty()) {
        connect(m_options.network.get(), &NetworkWatcher::changed, this, [this] { setNeedsWifi(m_needs_wifi); });
        /* asking the system can take a moment, and the program is just starting */
        QTimer::singleShot(0, this, [this] { m_options.network->start(); });
    }
    if (!m_options.catalog.isEmpty() && !m_options.catalog_file.isEmpty())
        work(
            [this] {
                const std::optional<SignedList> last = SignedList::readFile(
                    m_options.catalog_file, m_options.catalog, VoiceCatalog::maxSize, m_options.keys);
                return last ? checkCatalog(*last) : CheckedCatalog();
            },
            [this](const CheckedCatalog &checked) {
                if (!checked.catalog || m_catalog) return;
                m_catalog = checked.catalog;
                m_catalog_key = checked.list.key;
                emit catalogChanged();
                emit voicesChanged();
            });
    work(
        [this] { return std::pair(m_store.read(), VoiceEngine::find(m_options.engine, m_options.engine_folder)); },
        [this](const std::pair<VoiceStore::Content, VoiceEngine> &result) {
            m_engine = result.second;
            m_is_loaded = true;
            useContent(result.first);
            clean();
            startNext();
        });
}

VoiceManager::~VoiceManager() {
    if (m_job) m_job->progress->stop = true;
    if (m_sample.backend) disconnect(m_sample.backend.get(), nullptr, this, nullptr);
    m_sample.backend.reset();
    /* The pools wait for what is running and for what is still to be saved. The rest goes on after the next start. */
    m_worker.clear();
    constexpr int longest_wait = 3000;
    m_looker->stop = true;
    {
        const std::lock_guard lock(m_looker->mutex);
        m_looker->manager = nullptr;
    }
    if (m_look_thread->waitForDone(longest_wait)) return;
    qCWarning(lcCore) << "A drive doesn't answer, Navit doesn't wait for it any longer";
    static auto *const abandoned = new std::vector<std::unique_ptr<QThreadPool>>;
    abandoned->push_back(std::move(m_look_thread));
}

template <class Work, class Done>
void VoiceManager::work(Work work, Done done) {
    m_worker.start([this, work = std::move(work), done = std::move(done)] {
        QMetaObject::invokeMethod(this, [done, result = work()] { done(result); }, Qt::QueuedConnection);
    });
}

void VoiceManager::save() {
    VoiceSettings settings = m_settings;
    for (const Wanted &entry : m_wanted) {
        if (!entry.source) settings.wanted.push_back(entry);
    }
    m_saver.start([settings, file = m_options.settings_file] { settings.write(file); });
}

QString VoiceManager::textOf(const MapProblem &problem) {
    using Translations::translate;
    QString ret;
    switch (problem.failure) {
        case MapFailure::None:
        case MapFailure::Stopped:
            return {};
        case MapFailure::Download: {
            DownloadStatus status;
            status.failure = problem.download;
            status.missing = problem.missing;
            ret = status.text();
            break;
        }
        case MapFailure::NoSpace:
            ret = translate("There isn't enough space for the voice, %1 MB more are needed.")
                      .arg((std::max<qint64>(problem.missing, 1) + 999'999) / 1'000'000);
            break;
        case MapFailure::NoStorage:
            ret = translate("The storage with the voices isn't there.");
            break;
        case MapFailure::InUse:
            ret = translate("Another Navit is changing the voices.");
            break;
        case MapFailure::WriteError:
            ret = translate("The voice can't be written to the storage.");
            break;
        case MapFailure::UnsafeFolder:
            ret = translate("There is something else where the voice should be.");
            break;
        case MapFailure::Damaged:
        case MapFailure::DamagedFile:
        case MapFailure::DamagedCopy:
            ret = translate("The voice is damaged.");
            break;
        case MapFailure::WrongSignature:
            ret = translate("The signature is wrong. Somebody may have changed the list.");
            break;
        case MapFailure::Unsigned:
            ret = translate("The list of voices has no signature.");
            break;
        case MapFailure::Older:
            ret = translate("The server has an older list of voices than the last one.");
            break;
        case MapFailure::NotUsable:
            ret = translate("The voice needs a newer version of Navit.");
            break;
        case MapFailure::NoFile:
            ret = translate("The files of the voice can't be read any more.");
            break;
        case MapFailure::Unknown:
            /* a list tells it itself in a complete sentence */
            if (!problem.detail.isEmpty()) return problem.detail;
            break;
        default:
            break;
    }
    if (ret.isEmpty()) ret = translate("The voice couldn't be installed.");
    return problem.detail.isEmpty() ? ret : ret + QStringLiteral(" (") + problem.detail + u')';
}

#pragma region Voices

std::vector<NaturalVoice> VoiceManager::voices() const {
    std::set<QString> ids;
    if (m_catalog)
        for (const auto &entry : m_catalog->voices) ids.insert(entry.first);
    for (const auto &entry : m_installed) ids.insert(entry.first);
    for (const auto &entry : m_damaged) ids.insert(entry.first);
    for (const Wanted &entry : m_wanted) ids.insert(entry.id());
    std::vector<NaturalVoice> ret;
    for (const QString &id : ids) {
        if (std::optional<NaturalVoice> entry = voice(id)) ret.push_back(*std::move(entry));
    }
    return ret;
}

std::optional<NaturalVoice> VoiceManager::voice(const QString &id) const {
    const auto installed = m_installed.find(id);
    const auto damaged = m_damaged.find(id);
    const OfferedVoice *const offer = offered(id);
    const Wanted *const wish = wanted(id);
    NaturalVoice ret;
    if (installed != m_installed.end()) {
        static_cast<VoiceDescription &>(ret) = installed->second;
        ret.installed_size = installed->second.size();
        ret.state = NaturalVoiceState::Installed;
    }
    else if (wish)
        static_cast<VoiceDescription &>(ret) = wish->offer;
    else if (offer)
        static_cast<VoiceDescription &>(ret) = *offer;
    else if (damaged != m_damaged.end()) {
        ret.id = id;
        ret.language = id.section(u'-', 0, 0);
        ret.name = id;
    }
    else
        return std::nullopt;
    if (damaged != m_damaged.end()) {
        ret.state = NaturalVoiceState::Failed;
        ret.problem = MapProblem(MapFailure::Damaged, damaged->second);
    }
    if (offer) {
        const bool is_newer = !ret.isInstalled() || offer->build > ret.build;
        ret.can_install = is_newer && offer->isUsable();
        if (ret.isInstalled() && ret.can_install) ret.state = NaturalVoiceState::UpdateAvailable;
        if (is_newer) ret.download = offer->download;
        if (!offer->isUsable() && !ret.isInstalled()) ret.problem = MapFailure::NotUsable;
    }
    ret.is_chosen = chosenFor(NaturalVoice::mainLanguage(ret.language)) == id;
    if (const auto problem = m_remove_problems.find(id); problem != m_remove_problems.end())
        ret.remove_problem = problem->second;
    if (m_removing.contains(id) && !wish) {
        ret.state = NaturalVoiceState::Removing;
        ret.problem = {};
        ret.can_install = false;
    }
    if (!wish) return ret;

    ret.is_wanted = true;
    ret.can_install = false;
    ret.problem = wish->problem;
    if (!wish->source) ret.download = wish->offer.download;
    ret.total = wish->offer.download;
    if (isRunning(id)) {
        ret.state = m_job->is_copy                ? NaturalVoiceState::Copying
                    : m_job->step == Step::Finish ? NaturalVoiceState::Installing
                                                  : NaturalVoiceState::Downloading;
        ret.done = m_job->loaded + m_job->progress->done;
        if ((m_job->step == Step::Manifest || m_job->step == Step::Files) && m_downloader) {
            const DownloadStatus &status = m_downloader->status();
            ret.done += status.received;
            if (status.state == DownloadState::Waiting) {
                ret.problem = MapFailure::Download;
                ret.problem.download = status.failure;
            }
        }
        return ret;
    }
    ret.state = wish->wish == Wish::Paused   ? NaturalVoiceState::Paused
                : wish->wish == Wish::Failed ? NaturalVoiceState::Failed
                                             : NaturalVoiceState::Queued;
    ret.waits_for_wifi = ret.state == NaturalVoiceState::Queued && mustWait(*wish);
    return ret;
}

void VoiceManager::useContent(VoiceStore::Content content) {
    m_installed = std::move(content.voices);
    m_damaged = std::move(content.damaged);
    m_older = std::move(content.older);
    /* Navit can have ended after the last step of a download, before it was written down that nothing is left to do */
    const auto is_there = [this](const Wanted &entry) {
        const auto installed = m_installed.find(entry.id());
        const bool is_running = m_job && m_job->id == entry.id();
        return !entry.source && !is_running && installed != m_installed.end() &&
               installed->second.build >= entry.offer.build;
    };
    if (std::erase_if(m_wanted, is_there)) save();
    useChosen();
    emit voicesChanged();
}

/** @brief Delete what nobody needs any more */
void VoiceManager::clean() {
    QStringList in_use, wanted;
    for (const auto &entry : m_open) in_use << entry.second.folder;
    for (const auto &[language, last] : m_settings.last_ready) in_use << m_store.folderOf(last.id, last.build);
    for (const Wanted &entry : m_wanted) wanted << m_store.partFolder(entry.offer);
    if (m_job) wanted << m_store.partFolder(m_job->voice);
    work(
        [this, in_use, wanted] {
            m_store.clean(in_use, wanted);
            return true;
        },
        [](bool) {});
}

#pragma endregion
#pragma region Use

QString VoiceManager::chosenFor(const QString &language) const {
    const auto found = m_settings.chosen.find(language);
    return found == m_settings.chosen.end() ? QString() : found->second;
}

bool VoiceManager::choose(const QString &id) {
    const auto found = m_installed.find(id);
    if (found == m_installed.end() || m_removing.contains(id)) return false;
    m_settings.chosen[VoiceDescription::mainLanguage(found->second.language)] = id;
    m_remove_problems.erase(id);
    save();
    useChosen();
    emit voicesChanged();
    return true;
}

void VoiceManager::chooseSystemVoice() {
    if (!m_settings.chosen.erase(m_language)) return;
    m_settings.last_ready.erase(m_language);
    save();
    useChosen();
    clean();
    emit voicesChanged();
}

bool VoiceManager::hasSystemVoice() const { return m_speech.hasOtherVoice(); }

QString VoiceManager::speaker() const {
    const auto found = m_open.find(m_speech.naturalVoice());
    return found == m_open.end() ? QString() : found->second.voice.id;
}

QString VoiceManager::choiceWithout(const QString &id) const {
    for (const auto &[language, chosen] : m_settings.chosen) {
        if (chosen != id) continue;
        const auto last = m_settings.last_ready.find(language);
        const bool is_other = last != m_settings.last_ready.end() && last->second.id != id;
        return is_other && m_installed.contains(last->second.id) ? last->second.id : QString();
    }
    return {};
}

/** @return `nullptr` if it isn't there any more */
const VoicePackage *VoiceManager::build(const VoiceSettings::Build &wanted) const {
    if (const auto active = m_installed.find(wanted.id);
        active != m_installed.end() && active->second.build == wanted.build)
        return &active->second;
    const auto older = std::ranges::find_if(
        m_older, [&](const VoicePackage &voice) { return voice.id == wanted.id && voice.build == wanted.build; });
    return older == m_older.end() ? nullptr : &*older;
}

std::unique_ptr<NavitSpeechBackend> VoiceManager::create(const VoicePackage &voice, const QString &output) {
    const auto &function = m_options.create ? m_options.create : SpeechBackends::createProcess;
    std::unique_ptr<NavitSpeechBackend> ret = function(m_engine.program, m_engine.argumentsFor(voice), output);
    if (!ret) return ret;
    m_open[ret.get()] = {.voice = {.id = voice.id, .build = voice.build}, .folder = voice.folder};
    connect(ret.get(), &QObject::destroyed, this, [this](QObject *backend) {
        m_open.erase(backend);
        clean();
    });
    return ret;
}

/** @brief Give SpeechService the chosen voice, if it doesn't have it already */
void VoiceManager::useChosen() {
    if (!m_is_loaded || !m_options.is_enabled) return;
    const auto found = m_installed.find(chosen());
    const bool can_speak = found != m_installed.end() && !m_engine.isEmpty();
    const QString folder = can_speak ? found->second.folder : QString();
    if (folder == m_used.folder && (folder.isEmpty() || m_engine == m_used.engine)) {
        emit useChanged(); /* it can be missing for another reason now */
        return;
    }
    m_used = Used();
    m_used.folder = folder;
    m_used.engine = m_engine;
    if (can_speak) m_used.voice = {.id = found->second.id, .build = found->second.build};
    std::unique_ptr<NavitSpeechBackend> backend = can_speak ? create(found->second, m_options.output) : nullptr;
    m_used.has_no_sound = can_speak && !backend;
    if (NavitSpeechBackend *const voice = backend.get()) {
        m_used.backend = voice;
        connect(voice, &NavitSpeechBackend::broken, this, [this, voice](const QString &reason) {
            voiceBroken(voice, reason);
        });
        connect(voice, &NavitSpeechBackend::availabilityChanged, this, [this, voice] { voiceReady(voice); });
    }
    m_speech.setNaturalVoice(std::move(backend));
    if (m_used.backend) voiceReady(m_used.backend);
    emit useChanged();
}

/** @brief The program with a natural voice is ready, or not any more */
void VoiceManager::voiceReady(const NavitSpeechBackend *backend) {
    const bool is_chosen = backend == m_used.backend;
    if (is_chosen && backend->isAvailable()) m_used.problem.clear();
    const auto last = m_settings.last_ready.find(m_language);
    const bool was_ready = last != m_settings.last_ready.end() && last->second == m_used.voice;
    /* the user can have chosen another one before the last one was ready, that one is still better than none */
    const bool counts = is_chosen ? backend->isAvailable() : m_used.backend && backend == m_speech.naturalVoice();
    if (const auto open = m_open.find(backend); counts && !was_ready && open != m_open.end()) {
        if (std::exchange(m_settings.last_ready[m_language], open->second.voice) != open->second.voice) {
            save();
            clean(); /* nobody needs the build before it any more */
        }
    }
    emit useChanged();
}

void VoiceManager::voiceBroken(const NavitSpeechBackend *backend, const QString &problem) {
    if (backend == m_used.backend && !backend->isAvailable()) {
        m_used.problem = problem;
        /* The last one isn't loaded right at the start: there may only be enough memory for one of them. */
        const auto last = m_settings.last_ready.find(m_language);
        if (last != m_settings.last_ready.end() && last->second != m_used.voice) useReserve(last->second);
    }
    emit useChanged();
}

/** @brief Let the last voice speak that was ready, if there is no other natural one that does it */
void VoiceManager::useReserve(const VoiceSettings::Build &last) {
    const VoicePackage *const voice = build(last);
    if (!voice || !m_speech.needsNaturalReserve()) return;
    std::unique_ptr<NavitSpeechBackend> backend = create(*voice, m_options.output);
    if (!backend) return;
    connect(backend.get(), &NavitSpeechBackend::availabilityChanged, this, &VoiceManager::useChanged);
    m_speech.setNaturalReserve(std::move(backend));
}

VoiceUse VoiceManager::use() const {
    if (!m_options.is_enabled) return VoiceUse::Off;
    if (chosen().isEmpty()) return VoiceUse::System;
    if (!m_is_loaded) return VoiceUse::Loading;
    if (!m_installed.contains(chosen())) return VoiceUse::Missing;
    if (m_engine.isEmpty()) return VoiceUse::NoEngine;
    if (m_used.has_no_sound) return VoiceUse::NoSound;
    if (m_used.backend && m_used.backend->isAvailable()) return VoiceUse::Speaks;
    return m_used.problem.isEmpty() ? VoiceUse::Loading : VoiceUse::Broken;
}

void VoiceManager::lookForEngine() {
    work(
        [this] { return VoiceEngine::find(m_options.engine, m_options.engine_folder); },
        [this](const VoiceEngine &engine) {
            if (engine == m_engine) return;
            m_engine = engine;
            useChosen();
        });
}

void VoiceManager::setSpeed(double speed) {
    speed = std::clamp(speed, -1.0, 1.0);
    if (speed == m_settings.speed) return;
    m_settings.speed = speed;
    save();
    m_speech.setSpeed(speed);
    emit useChanged();
}

#pragma endregion
#pragma region Wishes

VoiceManager::Wanted *VoiceManager::wanted(const QString &id) {
    const auto found = std::ranges::find(m_wanted, id, &Wanted::id);
    return found == m_wanted.end() ? nullptr : &*found;
}
const VoiceManager::Wanted *VoiceManager::wanted(const QString &id) const {
    const auto found = std::ranges::find(m_wanted, id, &Wanted::id);
    return found == m_wanted.end() ? nullptr : &*found;
}

void VoiceManager::want(Wanted entry) {
    const QString id = entry.id();
    m_remove_problems.erase(id);
    m_wanted.push_back(std::move(entry));
    save();
    startNext();
    emit voiceChanged(id);
}

bool VoiceManager::install(const QString &id) {
    const std::optional<NaturalVoice> known = voice(id);
    if (!known || !known->can_install) return false;
    want({{.offer = *offered(id)}});
    return true;
}

void VoiceManager::pause(const QString &id) {
    Wanted *const entry = wanted(id);
    if (!entry || entry->wish != Wish::Queued) return;
    entry->wish = Wish::Paused;
    if (isRunning(id)) stopJob();
    save();
    emit voiceChanged(id);
}

void VoiceManager::resume(const QString &id) {
    Wanted *const entry = wanted(id);
    if (!entry || entry->wish == Wish::Queued) return;
    entry->wish = Wish::Queued;
    entry->failure = MapFailure::None;
    entry->problem = {};
    save();
    startNext();
    emit voiceChanged(id);
}

void VoiceManager::cancel(const QString &id) {
    if (!wanted(id)) return;
    std::erase_if(m_wanted, [&](const Wanted &entry) { return entry.id() == id; });
    save();
    if (isRunning(id))
        stopJob(); /* its end cleans up */
    else
        clean();
    emit voicesChanged();
}

void VoiceManager::remove(const QString &id) {
    if (!m_removing.insert(id).second) return;
    cancel(id);
    m_remove_problems.erase(id);
    if (m_sample.id == id) stopListening();
    work(
        [this, id] {
            const MapProblem problem = m_store.remove(id);
            return std::pair(problem, m_store.read());
        },
        [this, id](const std::pair<MapProblem, VoiceStore::Content> &result) {
            m_removing.erase(id);
            if (result.first) {
                qCWarning(lcCore).noquote() << "Can't remove the voice" << id << textOf(result.first);
                m_remove_problems[id] = result.first;
            }
            else {
                const QString other = choiceWithout(id);
                std::erase_if(m_settings.chosen, [&](const auto &entry) { return entry.second == id; });
                std::erase_if(m_settings.last_ready, [&](const auto &entry) { return entry.second.id == id; });
                if (!other.isEmpty())
                    m_settings.chosen[VoiceDescription::mainLanguage(m_installed.at(other).language)] = other;
                save();
            }
            useContent(result.second);
            if (!result.first) {
                /* it may only speak until the chosen one is ready */
                std::vector<const QObject *> speakers;
                for (const auto &[backend, voice] : m_open)
                    if (voice.voice.id == id) speakers.push_back(backend);
                for (const QObject *backend : speakers) m_speech.dropNaturalVoice(backend);
            }
            clean();
        });
    emit voicesChanged();
}

void VoiceManager::downloadAnyway(const QString &id) {
    Wanted *const entry = wanted(id);
    if (!entry) return;
    entry->goes_anyway = true;
    startNext();
    emit voiceChanged(id);
}

bool VoiceManager::mustWait(const Wanted &entry) const {
    return m_needs_wifi && !entry.source && !entry.goes_anyway && m_options.network &&
           m_options.network->isCostly().value_or(false);
}

void VoiceManager::setNeedsWifi(bool needs_wifi) {
    m_needs_wifi = needs_wifi;
    if (m_job && !m_job->is_ending && m_job->step != Step::Finish) {
        if (const Wanted *const entry = wanted(m_job->id); entry && mustWait(*entry)) stopJob();
    }
    startNext();
    emit voicesChanged();
}

void VoiceManager::lookForVoices() {
    if ((!m_options.drives && m_options.folders.isEmpty()) || std::exchange(m_is_looking, true)) return;
    m_look_thread->start([looker = m_looker, drives = m_options.drives, folders = m_options.folders] {
        const NoDiskDialogs no_dialogs;
        const auto stop = [&] { return looker->stop.load(); };
        std::vector<FoundVoice> found;
        const auto look = [&](const QString &folder, const QString &name) {
            if (!stop()) std::ranges::move(VoiceStore::find(folder, name, stop), std::back_inserter(found));
        };
        for (const StorageDrive &drive : drives ? drives() : std::vector<StorageDrive>())
            look(drive.folder, drive.name);
        for (const QString &folder : folders) look(folder, {});
        /* the folder for downloads can be on one of the drives */
        std::set<QString> known;
        std::erase_if(found, [&](const FoundVoice &voice) {
            QString real = QFileInfo(voice.path).canonicalFilePath();
#ifdef Q_OS_WIN
            real = real.toCaseFolded();
#endif
            return !real.isEmpty() && !known.insert(real).second;
        });
        const std::lock_guard lock(looker->mutex);
        VoiceManager *const manager = looker->manager;
        if (!manager) return;
        QMetaObject::invokeMethod(
            manager,
            [manager, found = std::move(found)] {
                manager->m_found = found;
                manager->m_is_looking = false;
                manager->m_has_looked = true;
                emit manager->foundChanged();
            },
            Qt::QueuedConnection);
    });
    emit foundChanged();
}

bool VoiceManager::isInstalled(const FoundVoice &found) const {
    const auto installed = m_installed.find(found.voice.id);
    if (installed == m_installed.end()) return false;
    if (!found.is_piper) return installed->second.build >= found.voice.build;
    return std::ranges::all_of(
        QStringList{VoicePackage::modelFile, VoicePackage::settingsFile}, [&](const QString &name) {
            const VoiceFile *const mine = installed->second.file(name), *const other = found.voice.file(name);
            return mine && other && mine->size == other->size;
        });
}

bool VoiceManager::canImport(const FoundVoice &found) const {
    const QString &id = found.voice.id;
    if (!found.error.isEmpty() || !found.voice.isUsable() || m_removing.contains(id)) return false;
    const Wanted *const wish = wanted(id);
    return (!wish || wish->wish != Wish::Queued) && !(m_job && m_job->id == id);
}

bool VoiceManager::import(const QString &path) {
    const auto found = std::ranges::find(m_found, path, &FoundVoice::path);
    if (found == m_found.end() || !canImport(*found)) return false;
    std::erase_if(m_wanted, [&](const Wanted &entry) { return entry.id() == found->voice.id; });
    Wanted entry;
    static_cast<VoiceDescription &>(entry.offer) = found->voice;
    entry.offer.download = found->voice.size();
    entry.source = *found;
    want(std::move(entry));
    return true;
}

#pragma endregion
#pragma region Installing

void VoiceManager::startNext() {
    if (m_job || !m_is_loaded) return;
    const auto next = std::ranges::find_if(
        m_wanted, [this](const Wanted &entry) { return entry.wish == Wish::Queued && !mustWait(entry); });
    if (next == m_wanted.end()) return;
    /* the server may not have the files of the old one any more */
    if (const OfferedVoice *const newer = offered(next->id());
        !next->source && newer && newer->build > next->offer.build)
        next->offer = *newer;
    m_job = Job();
    m_job->number = ++m_last_job;
    m_job->id = next->id();
    m_job->voice = next->offer;
    m_job->total = next->offer.download;
    m_job->is_copy = next->source.has_value();
    emit voiceChanged(m_job->id);
    if (m_job->is_copy) {
        m_job->step = Step::Finish; /* there is nothing that somebody else does */
        m_tick.start();
        work(
            [this, found = *next->source, progress = m_job->progress] {
                const MapProblem problem = m_store.import(
                    found, {.stop = [progress] { return progress->stop.load(); },
                            .progress = [progress](qint64 done) { progress->done = done; }});
                return std::pair(problem, m_store.read());
            },
            [this, id = m_job->id](const std::pair<MapProblem, VoiceStore::Content> &result) {
                finished(id, result.first, result.second);
            });
        return;
    }
    work(
        [this, voice = m_job->voice, size = m_job->total] { return m_store.begin(voice, size); },
        [this, number = m_job->number](const MapProblem &problem) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            if (problem) return fail(problem);
            m_job->step = Step::Manifest;
            const OfferedFile &manifest = wanted(m_job->id)->offer.manifest;
            download(
                {.url = manifest.url,
                 .size = manifest.size,
                 .sha256 = manifest.sha256,
                 .file = m_store.partFolder(m_job->voice) + u'/' + QLatin1String(VoicePackage::manifestFile)});
        });
}

/** Whoever uses the files is told to stop. The answer of the last step then ends the job. */
void VoiceManager::stopJob() {
    if (m_job->is_ending) return;
    m_job->is_ending = true;
    m_job->progress->stop = true;
    if (m_downloader && (m_job->step == Step::Manifest || m_job->step == Step::Files)) m_downloader->pause();
}

void VoiceManager::endJob() {
    m_job.reset();
    m_tick.stop();
    clean();
    startNext();
    emit voicesChanged();
}

void VoiceManager::fail(const MapProblem &problem) {
    qCWarning(lcCore).noquote() << "Can't install the voice" << m_job->id + ":" << textOf(problem);
    if (Wanted *const entry = wanted(m_job->id)) {
        entry->wish = Wish::Failed;
        entry->failure = problem.failure;
        entry->problem = problem;
        save();
    }
    endJob();
}

void VoiceManager::download(const DownloadRequest &request) {
    if (!m_downloader) {
        m_downloader = std::make_unique<Downloader>(m_options.downloads);
        connect(m_downloader.get(), &Downloader::statusChanged, this, &VoiceManager::downloadChanged);
    }
    m_downloader->start(request);
}

void VoiceManager::downloadChanged(const DownloadStatus &status) {
    if (!m_job || (m_job->step != Step::Manifest && m_job->step != Step::Files)) return;
    const bool has_ended = status.state == DownloadState::Finished || status.state == DownloadState::Failed ||
                           status.state == DownloadState::Paused || status.state == DownloadState::Idle;
    if (m_job->is_ending) {
        if (has_ended) endJob();
        return;
    }
    if (status.state == DownloadState::Failed) {
        MapProblem problem(MapFailure::Download);
        problem.download = status.failure;
        problem.missing = status.missing;
        return fail(problem);
    }
    if (status.state != DownloadState::Finished) return emit voiceChanged(m_job->id);
    if (m_job->step == Step::Manifest) return describe();
    m_job->loaded += status.size;
    m_job->next++;
    loadNextFile();
}

/** @brief The manifest is there, it says what else is needed */
void VoiceManager::describe() {
    const OfferedVoice offer = wanted(m_job->id)->offer;
    m_job->step = Step::Begin; /* the downloader has nothing to do */
    work(
        [this, offer] {
            VoicePackage package;
            const MapProblem problem = m_store.readManifest(offer, package);
            return std::pair(problem, package);
        },
        [this, number = m_job->number, offer](const std::pair<MapProblem, VoicePackage> &result) {
            if (!isCurrent(number)) return;
            if (m_job->is_ending) return endJob();
            if (result.first) return fail(result.first);
            for (const VoiceFile &file : result.second.files)
                m_job->files.push_back(
                    {.url = offer.manifest.url.resolved(QUrl(file.name)),
                     .size = file.size,
                     .sha256 = file.sha256,
                     .file = result.second.folder + u'/' + file.name});
            m_job->step = Step::Files;
            loadNextFile();
        });
}

void VoiceManager::loadNextFile() {
    if (m_job->next < m_job->files.size()) return download(m_job->files[m_job->next]);
    finish();
}

void VoiceManager::finish() {
    m_job->step = Step::Finish;
    emit voiceChanged(m_job->id);
    work(
        [this, voice = m_job->voice] {
            const MapProblem problem = m_store.finish(voice);
            return std::pair(problem, m_store.read());
        },
        [this, id = m_job->id](const std::pair<MapProblem, VoiceStore::Content> &result) {
            finished(id, result.first, result.second);
        });
}

/** @brief The last step has ended. It isn't interrupted, so the voice can be there although nobody wants it now. */
void VoiceManager::finished(const QString &id, const MapProblem &problem, const VoiceStore::Content &content) {
    if (problem.failure == MapFailure::Stopped) return endJob();
    if (problem) return fail(problem);
    const bool is_wanted = wanted(id) != nullptr;
    std::erase_if(m_wanted, [&](const Wanted &entry) { return entry.id() == id; });
    save();
    useContent(content);
    endJob();
    if (is_wanted) emit installed(id);
}

#pragma endregion
#pragma region List

VoiceManager::CheckedCatalog VoiceManager::checkCatalog(const SignedList &list) const {
    CheckedCatalog ret{.catalog = {}, .list = list, .problem = {}};
    QString error;
    if (std::optional<VoiceCatalog> catalog = VoiceCatalog::read(list.json, m_options.catalog, error))
        ret.catalog = std::make_shared<const VoiceCatalog>(*std::move(catalog));
    else
        ret.problem = MapProblem(MapFailure::Unknown, error);
    return ret;
}

void VoiceManager::loadCatalog(bool accepts_older) {
    if (m_options.catalog.isEmpty()) return;
    m_accepts_older = accepts_older;
    if (std::exchange(m_is_loading_catalog, true)) return;
    m_catalog_problem = {};
    m_asked_catalog.reset();
    if (!m_list_loader) {
        m_list_loader = std::make_unique<SignedListLoader>(m_options.downloads, m_options.keys);
        connect(m_list_loader.get(), &SignedListLoader::finished, this, &VoiceManager::catalogLoaded);
    }
    m_list_loader->start(m_options.catalog, VoiceCatalog::maxSize);
    emit catalogChanged();
}

void VoiceManager::catalogLoaded(const MapProblem &problem, const SignedList &list) {
    if (!m_is_loading_catalog) return;
    if (problem) return endCatalog(problem);
    work(
        [this, list] { return checkCatalog(list); },
        [this](const CheckedCatalog &checked) {
            if (checked.problem) return endCatalog(checked.problem);
            const bool is_same_maker = m_catalog && checked.list.key == m_catalog_key;
            if (is_same_maker && checked.catalog->number < m_catalog->number && !m_accepts_older)
                return endCatalog(MapFailure::Older);
            if (!checked.list.key.isEmpty() && !is_same_maker)
                m_asked_catalog = checked;
            else
                useCatalog(checked);
            endCatalog({});
        });
}

void VoiceManager::endCatalog(const MapProblem &problem) {
    m_is_loading_catalog = false;
    m_catalog_problem = problem;
    emit catalogChanged();
}

void VoiceManager::useCatalog(const CheckedCatalog &checked) {
    m_catalog = checked.catalog;
    m_catalog_key = checked.list.key;
    if (!m_options.catalog_file.isEmpty())
        m_saver.start([list = checked.list, file = m_options.catalog_file, url = m_options.catalog] {
            if (!list.writeFile(file, url)) qCWarning(lcCore) << "Can't save the list of voices" << file;
        });
    emit voicesChanged();
}

std::optional<MakerQuestion> VoiceManager::catalogQuestion() const {
    if (!m_asked_catalog) return std::nullopt;
    return MakerQuestion{
        .maker = m_asked_catalog->catalog->maker,
        .key = m_asked_catalog->list.key,
        .was_other = m_catalog != nullptr,
        .is_catalog = true};
}

void VoiceManager::answerCatalog(bool is_accepted) {
    if (!m_asked_catalog) return;
    const CheckedCatalog checked = *std::exchange(m_asked_catalog, std::nullopt);
    if (is_accepted) useCatalog(checked);
    emit catalogChanged();
}

#pragma endregion
#pragma region Sample

QString VoiceManager::sampleText(const QString &language) {
    static const std::map<QString, QString> texts{
        {QStringLiteral("en"), QStringLiteral("In 300 meters, turn left onto Station Road")},
        {QStringLiteral("de"), QStringLiteral("In 300 Metern links auf Bahnhofstraße abbiegen")},
        {QStringLiteral("fr"), QStringLiteral("Dans 300 mètres, tournez à gauche sur Rue de la Gare")},
        {QStringLiteral("hu"), QStringLiteral("300 méter múlva forduljon balra, erre: Állomás utca")}};
    const auto found = texts.find(VoiceDescription::mainLanguage(language));
    return found == texts.end() ? QString() : found->second;
}

/** Beside the file with the prompts, both can be open */
QString VoiceManager::sampleOutput() const {
    const QFileInfo file(m_options.output);
    return m_options.output.isEmpty() ? QString()
                                      : file.path() + u'/' + file.completeBaseName() + QStringLiteral("-sample.wav");
}

bool VoiceManager::canListen(const QString &id) const {
    if (!m_options.is_enabled) return false;
    if (const auto found = m_installed.find(id); found != m_installed.end())
        return found->second.file(QLatin1String(VoicePackage::sampleFile)) ||
               (!m_engine.isEmpty() && !sampleText(found->second.language).isEmpty());
    const OfferedVoice *const offer = offered(id);
    return offer && offer->sample;
}

void VoiceManager::listen(const QString &id) {
    stopListening();
    if (!m_sample.id.isEmpty() || !canListen(id)) return;
    m_sample.id = id;
    /* before anything can go wrong, that is told by the same signal */
    emit listeningChanged({});
    const auto play = [this, id](const std::optional<WaveSound> &sound) {
        if (m_sample.id != id || m_sample.backend) return;
        if (!sound) return endSample(Translations::translate("The sample is damaged."));
        playSample(SpeechBackends::createSound(
            {.rate = sound->rate, .channels = sound->channels}, sound->samples, sampleOutput()));
    };
    const auto installed = m_installed.find(id);
    if (installed == m_installed.end()) {
        m_sample_download = std::make_unique<SmallDownload>(m_options.downloads);
        connect(
            m_sample_download.get(), &SmallDownload::finished, this,
            [this, play, file = *offered(id)->sample](DownloadFailure failure, const QByteArray &data) {
                if (failure != DownloadFailure::None) {
                    DownloadStatus status;
                    status.failure = failure;
                    return endSample(status.text());
                }
                const bool is_right = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() == file.sha256;
                play(is_right ? WaveSound::read(data) : std::nullopt);
            });
        m_sample_download->start(offered(id)->sample->url, offered(id)->sample->size);
    }
    else if (speaker() == id && m_speech.speak(sampleText(m_language)))
        m_sample.has_begun = true;
    else if (const VoicePackage &voice = installed->second; voice.file(QLatin1String(VoicePackage::sampleFile)))
        work(
            [path = voice.pathOf(VoicePackage::sampleFile)] {
                QFile file(path);
                return file.open(QIODevice::ReadOnly) ? WaveSound::read(file.read(WaveSound::maxSize + 1))
                                                      : std::nullopt;
            },
            play);
    else
        playSample(create(voice, sampleOutput()));
}

void VoiceManager::playSample(std::unique_ptr<NavitSpeechBackend> backend) {
    if (!backend) return endSample(Translations::translate("Navit can't play a sound here."));
    m_sample.backend = std::move(backend);
    const NavitSpeechBackend *const voice = m_sample.backend.get();
    /* queued, because the backend is destroyed by them */
    connect(voice, &NavitSpeechBackend::availabilityChanged, this, &VoiceManager::saySample, Qt::QueuedConnection);
    const auto end = [this, voice](const QString &problem) {
        if (m_sample.backend.get() == voice) endSample(problem);
    };
    const auto fail = [end] { end(Translations::translate("The voice doesn't work.")); };
    connect(voice, &NavitSpeechBackend::finished, this, [end] { end({}); }, Qt::QueuedConnection);
    connect(voice, &NavitSpeechBackend::failed, this, fail, Qt::QueuedConnection);
    connect(voice, &NavitSpeechBackend::broken, this, fail, Qt::QueuedConnection);
    m_sample.backend->setRate(m_options.rate + m_settings.speed);
    m_sample.backend->setVolume(m_options.volume);
    saySample();
}

/** @brief Speak if everybody else is quiet and the voice is loaded */
void VoiceManager::saySample() {
    if (!m_sample.backend || m_sample.has_begun || m_speech.isSpeaking() || !m_sample.backend->isAvailable()) return;
    m_sample.has_begun = true;
    const auto installed = m_installed.find(m_sample.id);
    m_sample.backend->say(1, sampleText(installed == m_installed.end() ? m_language : installed->second.language));
}

void VoiceManager::endSample(const QString &problem) {
    if (m_sample.id.isEmpty()) return;
    m_sample.id.clear();
    m_sample.has_begun = false;
    if (m_sample_download) m_sample_download.release()->deleteLater();
    if (NavitSpeechBackend *const voice = m_sample.backend.release()) {
        /* it destroys itself when that takes no time */
        disconnect(voice, nullptr, this, nullptr);
        connect(voice, &QObject::destroyed, this, [this](QObject *backend) {
            if (m_open.erase(backend)) clean();
        });
        voice->setParent(this);
        connect(voice, &NavitSpeechBackend::ended, voice, &QObject::deleteLater, Qt::QueuedConnection);
        voice->stop();
        voice->end();
    }
    emit listeningChanged(problem);
}

void VoiceManager::stopListening() {
    /* the one that shows the way says it like a prompt, and goes on with the real ones */
    const bool is_prompt = !m_sample.id.isEmpty() && !m_sample.backend && m_sample.has_begun;
    endSample({});
    if (is_prompt) m_speech.withdraw(sampleText(m_language));
}

#pragma endregion
