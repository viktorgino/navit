#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include "NavitSpeechPlugin.h"
#include "core/downloader.h"
#include "core/network_watcher.h"
#include "core/signed_list.h"
#include "core/small_download.h"
#include "core/storage_drives.h"
#include "core/voice_catalog.h"
#include "core/voice_engine.h"
#include "core/voice_settings.h"
#include "core/voice_store.h"
#include "navit_core_export.h"

class SpeechService;

enum class NaturalVoiceState {
    Available, /**< On the server */
    Queued,    /**< Waits for others, or for Wi-Fi. One voice is loaded at a time. */
    Downloading,
    Copying, /**< From a stick or a folder */
    Paused,
    Installing, /**< It is checked */
    Installed,
    UpdateAvailable,
    Removing, /**< It is still there until the disk has time for it */
    Failed    /**< NaturalVoice::problem says why */
};

/** @brief A voice that can be installed or is installed. For the interface. */
struct NaturalVoice : VoiceDescription {
    NaturalVoiceState state = NaturalVoiceState::Available;
    MapProblem problem;        /**< Why it has failed, or why a download waits for its next try */
    qint64 installed_size = 0; /**< 0 if it isn't there. While there is a new build, the last one can still be used. */
    bool can_install = false;  /**< VoiceManager::install() would do something */
    qint64 download = 0;       /**< What it would load, in bytes. 0 if there is nothing on the server */
    bool is_wanted = false;    /**< It is being installed, or that was paused or has failed */
    bool waits_for_wifi = false;
    qint64 done = 0, total = 0; /**< While it is loaded, in bytes */
    bool is_chosen = false;     /**< For its language */
    MapProblem remove_problem;  /**< Why it is still there after VoiceManager::remove() */

    bool isInstalled() const { return installed_size > 0; }
};

/** @brief Who speaks now, and why it isn't the chosen voice */
enum class VoiceUse {
    System,   /**< None is chosen */
    Loading,  /**< The program for the voice isn't ready yet */
    Speaks,   /**< The chosen one */
    Missing,  /**< It isn't installed any more, or damaged */
    NoEngine, /**< Nobody has installed a program that can speak with it */
    NoSound,  /**< Navit was built without Qt Multimedia */
    Broken,   /**< The program has failed, VoiceManager::useProblem() says why. It is tried again. */
    Off       /**< The configuration has no voice at all */
};

struct VoiceManagerOptions {
    QUrl catalog;         /**< The address of the list of all voices. Without one nothing is ever loaded. */
    QString catalog_file; /**< Where the last list is kept, for the time without a network. Can be empty. */
    QString settings_file;
    VoiceStoreOptions store = {};
    std::vector<QByteArray> keys = {}; /**< See Signature::knownKeys() */
    DownloadOptions downloads = {};    /**< Only for tests */
    VoiceEngine engine = {};           /**< The one of the configuration */
    QString engine_folder = {};        /**< See VoiceEngine::find() */
    DriveFinder drives = {};           /**< Where the user can have voices to import */
    QStringList folders = {};          /**< The same on this device */
    std::shared_ptr<NetworkWatcher> network = {};
    QString language = {};       /**< Of the prompts, see PromptBuilder::language() */
    QString output = {};         /**< See SpeechPlayer::create(). The samples get a file beside it. */
    double rate = 0, volume = 1; /**< Of the configuration, for the samples */
    bool is_enabled = true;      /**< Whether there is any voice. No program is started otherwise. */
    /** Instead of SpeechBackends::createProcess() */
    std::function<std::unique_ptr<NavitSpeechBackend>(
        const QString &program, const QStringList &arguments, const QString &output)>
        create = {};
};

/**
 * @brief Knows the natural voices, installs and removes them, and gives the chosen one to SpeechService
 *
 * The rules are the ones of MapManager: nothing is loaded without a tap, what the user has started goes on after a
 * restart, and the list has to be signed. There is a choice for each language of the prompts, so that the right voice
 * speaks when Navit gets another language. None is ever chosen by itself.
 *
 * A new choice or an update can fail, and there may be no voice of the system. So the last natural voice that was ready
 * goes on, also after a restart, until the new one is ready for the first time. See speaker().
 *
 * A voice is only data. The program that speaks is one that the user has installed, see VoiceEngine.
 *
 * All functions return at once. The disk and the network have their own threads. The functions have to be called by the
 * thread that the object belongs to, which is also the one of the SpeechService.
 */
class NAVIT_CORE_EXPORT VoiceManager : public QObject {
    Q_OBJECT

   public:
    /** @param speech Has to exist longer
     * @param folder The one of all voices, without variables */
    VoiceManager(SpeechService &speech, const QString &folder, VoiceManagerOptions options, QObject *parent = nullptr);
    /** Waits for the current step, like MapManager */
    ~VoiceManager() override;

    /** @return All of them, by their id. The order is up to the interface. */
    std::vector<NaturalVoice> voices() const;
    /** @return Nothing if it isn't known */
    std::optional<NaturalVoice> voice(const QString &id) const;
    /** @return Whether the folder was read. Before that nothing is known. */
    bool isLoaded() const { return m_is_loaded; }
    /** @return What is wrong, for the user. The texts of MapProblem are about maps. */
    static QString textOf(const MapProblem &problem);

#pragma region Use

    /** @return The main language of the prompts, like "en" */
    const QString &language() const { return m_language; }
    /** @return The id of the voice for this language, also if it isn't there. Empty for the one of the system. */
    QString chosen() const { return chosenFor(m_language); }
    QString chosenFor(const QString &language) const;
    /** @brief Let an installed voice speak from now on, if it has the #language(). Otherwise when Navit has its one. */
    bool choose(const QString &id);
    void chooseSystemVoice();
    /** @return Whether the system has a voice for the prompts at all */
    bool hasSystemVoice() const;
    VoiceUse use() const;
    /** @return The natural voice that would say a prompt now, also if it isn't the chosen one. Empty if there is none,
     * then it is the voice of the system. */
    QString speaker() const;
    /** @return The voice that is chosen again if this one is removed, because this one has never worked. Usually empty,
     * then it is the voice of the system. */
    QString choiceWithout(const QString &id) const;
    /** @return For VoiceUse::Broken and VoiceUse::Missing, from the program and not for all users. Can be empty. */
    QString useProblem() const { return m_used.problem; }
    /** @return Empty if there is none, or if nobody has looked yet */
    const VoiceEngine &engine() const { return m_engine; }
    /** @brief Look whether there is a program now */
    void lookForEngine();
    /** @return Whether nothing of the configuration keeps a voice from speaking */
    bool isEnabled() const { return m_options.is_enabled; }
    /** From -1 to 1, 0 is the usual one. For all voices, also the one of the system. */
    double speed() const { return m_settings.speed; }
    void setSpeed(double speed);

#pragma endregion
#pragma region Installing

    /** @return `false` if the server doesn't have it, or nothing newer than what is there */
    bool install(const QString &id);
    void pause(const QString &id);
    /** Go on after pause() or a failure */
    void resume(const QString &id);
    /** Stop an installation and delete what was loaded for it. The build before stays. */
    void cancel(const QString &id);
    /** @brief Delete a voice, also what is being loaded of it. If it speaks, it finishes its sentence and then
     * choiceWithout() goes on. Nothing changes if it can't be deleted, see NaturalVoice::remove_problem. */
    void remove(const QString &id);
    /** @brief Load it now, see NaturalVoice::waits_for_wifi */
    void downloadAnyway(const QString &id);
    /** @brief Whether downloads wait while the network could cost something. The setting is the one for maps. */
    void setNeedsWifi(bool needs_wifi);

    /** @brief Look for voices of the user, foundChanged() tells when that is done */
    void lookForVoices();
    bool isLooking() const { return m_is_looking; }
    /** @return Whether there was a look at all */
    bool hasLooked() const { return m_has_looked; }
    const std::vector<FoundVoice> &found() const { return m_found; }
    /** @return Whether the same voice seems to be installed. For one of Piper only the sizes tell that, so the user can
     * still want it. */
    bool isInstalled(const FoundVoice &found) const;
    /** @return `false` while the same voice is being installed or removed. A download that was paused or has failed is
     * no reason, it is given up for this one. */
    bool canImport(const FoundVoice &found) const;
    /** @brief Copy one of the found(). Nobody has checked who has made it, so the user has to be asked before.
     * @param path Like FoundVoice::path */
    bool import(const QString &path);

#pragma endregion
#pragma region List

    /** @param accepts_older See MapManager::loadCatalog() */
    void loadCatalog(bool accepts_older = false);
    bool isLoadingCatalog() const { return m_is_loading_catalog; }
    const QUrl &catalogAddress() const { return m_options.catalog; }
    /** @return The last one that was all right, can be `nullptr` */
    const VoiceCatalog *catalog() const { return m_catalog.get(); }
    MapProblem catalogProblem() const { return m_catalog_problem; }
    /** @return If the list isn't from Navit */
    std::optional<MakerQuestion> catalogQuestion() const;
    void answerCatalog(bool is_accepted);

#pragma endregion
#pragma region Sample

    /** @return The sentence that is the sample of a voice: in its language, or in the one of the prompts */
    static QString sampleText(const QString &language);
    bool canListen(const QString &id) const;
    /**
     * @brief Let a voice say sampleText(). Nothing is stopped for it: it waits until the driver has heard a prompt.
     *
     * An installed one does it itself if there is a program for it, or with the sound that it has. For the others the
     * sound is loaded, that is a small file.
     */
    void listen(const QString &id);
    void stopListening();
    /** @return The voice that speaks or will do it soon, empty if there is none */
    const QString &listeningTo() const { return m_sample.id; }

#pragma endregion

   signals:
    /** At most a few times per second for each voice */
    void voiceChanged(const QString &id);
    /** Other voices(), or several have changed */
    void voicesChanged();
    /** Something about use(), engine() or speed() */
    void useChanged();
    void installed(const QString &id);
    void foundChanged();
    /** Also catalogProblem(), catalogQuestion() and isLoadingCatalog() */
    void catalogChanged();
    /** See listeningTo(). @param problem For the user, empty if it was spoken or stopped */
    void listeningChanged(const QString &problem);

   private:
    struct Progress {
        std::atomic<bool> stop = false;
        std::atomic<qint64> done = 0;
    };
    enum class Step { Begin, Manifest, Files, Finish };
    struct Job {
        int number = 0;
        QString id;
        VoiceDescription voice;
        Step step = Step::Begin;
        bool is_copy = false;
        std::shared_ptr<Progress> progress = std::make_shared<Progress>();
        std::vector<DownloadRequest> files;
        std::size_t next = 0;
        qint64 loaded = 0, total = 0; /**< Bytes, without the current file */
        bool is_ending = false;       /**< Waits until nobody uses its files any more */
    };
    using Wish = VoiceSettings::Wish;
    struct Wanted : VoiceSettings::Wanted {
        std::optional<FoundVoice> source =
            {};                   /**< Isn't remembered for the next start, the stick could be another one */
        MapProblem problem = {};  /**< With the details */
        bool goes_anyway = false; /**< It doesn't have to wait for Wi-Fi */
        const QString &id() const { return offer.id; }
    };
    /** The voice that SpeechService has got */
    struct Used {
        QString folder; /**< Empty if there is none */
        VoiceEngine engine;
        VoiceSettings::Build voice;
        QPointer<NavitSpeechBackend> backend;
        bool has_no_sound = false;
        QString problem;
    };
    struct Open {
        VoiceSettings::Build voice;
        QString folder;
    };
    struct Sample {
        QString id;
        std::unique_ptr<NavitSpeechBackend> backend;
        bool has_begun = false;
    };
    struct CheckedCatalog {
        std::shared_ptr<const VoiceCatalog> catalog;
        SignedList list;
        MapProblem problem;
    };
    /** See MapManager::Looker */
    struct Looker {
        std::mutex mutex;
        VoiceManager *manager = nullptr;
        std::atomic<bool> stop = false;
    };

    SpeechService &m_speech;
    const VoiceManagerOptions m_options;
    const QString m_language;
    VoiceStore m_store; /**< Only for the worker, except its names of folders */
    bool m_is_loaded = false;
    std::map<QString, VoicePackage> m_installed;
    std::map<QString, QString> m_damaged;
    std::vector<VoicePackage> m_older; /**< See VoiceStore::Content */
    std::set<QString> m_removing;      /**< The worker will do it */
    std::map<QString, MapProblem> m_remove_problems;

    VoiceSettings m_settings; /**< Without what is wanted */
    std::vector<Wanted> m_wanted;
    std::optional<Job> m_job;
    int m_last_job = 0;
    std::unique_ptr<Downloader> m_downloader; /**< Only made when it is needed, it has a thread */
    QTimer m_tick;                            /**< While something is copied */
    bool m_needs_wifi = false;

    VoiceEngine m_engine;
    Used m_used;
    std::map<const QObject *, Open> m_open; /**< The voices that a program may still read */
    Sample m_sample;
    std::unique_ptr<SmallDownload> m_sample_download;

    std::shared_ptr<const VoiceCatalog> m_catalog;
    QByteArray m_catalog_key; /**< Of another maker who was accepted, in hexadecimal */
    MapProblem m_catalog_problem;
    std::optional<CheckedCatalog> m_asked_catalog;
    std::unique_ptr<SignedListLoader> m_list_loader;
    bool m_is_loading_catalog = false, m_accepts_older = false;

    std::vector<FoundVoice> m_found;
    bool m_is_looking = false, m_has_looked = false;
    const std::shared_ptr<Looker> m_looker = std::make_shared<Looker>();
    /** One thread. Only a pointer, so that it can be left behind if a drive hangs. */
    std::unique_ptr<QThreadPool> m_look_thread = std::make_unique<QThreadPool>();
    /* They use everything above, and end before it. One thread each. */
    QThreadPool m_worker, m_saver;

    /** @brief Do something with the disk, and then something with its result here */
    template <class Work, class Done>
    void work(Work work, Done done);
    void save();
    Wanted *wanted(const QString &id);
    const Wanted *wanted(const QString &id) const;
    void want(Wanted entry);
    const OfferedVoice *offered(const QString &id) const { return m_catalog ? m_catalog->voice(id) : nullptr; }
    bool mustWait(const Wanted &entry) const;
    bool isRunning(const QString &id) const { return m_job && m_job->id == id && !m_job->is_ending; }

    std::unique_ptr<NavitSpeechBackend> create(const VoicePackage &voice, const QString &output);
    void useChosen();
    void voiceReady(const NavitSpeechBackend *backend);
    void voiceBroken(const NavitSpeechBackend *backend, const QString &problem);
    void useReserve(const VoiceSettings::Build &last);
    const VoicePackage *build(const VoiceSettings::Build &wanted) const;
    void useContent(VoiceStore::Content content);
    void clean();

    void startNext();
    bool isCurrent(int number) const { return m_job && m_job->number == number; }
    void stopJob();
    void endJob();
    void fail(const MapProblem &problem);
    void download(const DownloadRequest &request);
    void downloadChanged(const DownloadStatus &status);
    void describe();
    void loadNextFile();
    void finish();
    void finished(const QString &id, const MapProblem &problem, const VoiceStore::Content &content);

    CheckedCatalog checkCatalog(const SignedList &list) const;
    void catalogLoaded(const MapProblem &problem, const SignedList &list);
    void endCatalog(const MapProblem &problem);
    void useCatalog(const CheckedCatalog &checked);

    QString sampleOutput() const;
    void playSample(std::unique_ptr<NavitSpeechBackend> backend);
    void saySample();
    void endSample(const QString &problem);
};
