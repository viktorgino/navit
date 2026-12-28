#pragma once

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include <QString>
#include <QStringList>

#include "core/disk_files.h"
#include "core/map_store.h"
#include "core/voice_catalog.h"
#include "core/voice_package.h"
#include "navit_core_export.h"

/** @brief A voice on a USB stick or in a folder of the user, before it is copied */
struct FoundVoice {
    QString path = {};       /**< The folder of a package, or the model of a voice of Piper */
    QString place = {};      /**< The name of the drive, empty for a folder of this device */
    VoicePackage voice = {}; /**< What it says about itself, nothing of it was compared with its files yet */
    QString error = {};      /**< Why it can't be used, the #voice only has a name then */
    bool is_piper = false;   /**< It isn't a package, so nobody has said what its files should be */
};

/** @brief What only tests change */
struct VoiceStoreOptions {
    /** Create the folder of all voices. Not if it could be on a disk that is missing now. */
    bool may_create_folder = false;
    qint64 reserve = 100'000'000;            /**< Stays free, for the rest of the system */
    std::function<qint64()> free_space = {}; /**< Instead of the one of the disk */
    /** Before each step after which the disk is different. The name is only for messages. */
    std::function<void(const char *step)> at_step = {};
};

/**
 * @brief The installed voices on the disk, and each step to get another one there. docs/voice_package.rst has the
 * names.
 *
 * A build is loaded into a folder of its own and gets its name when it is complete, so a voice can be used at every
 * moment. There is no other record of what is installed. Only files with the names of a package are deleted, only in
 * folders that have the name of a voice, and never behind a link.
 *
 * Belongs to a single thread which may wait for the disk. VoiceManager decides what is done and loads the files.
 */
class NAVIT_CORE_EXPORT VoiceStore {
   public:
    /** @param folder The one of all voices, without variables */
    explicit VoiceStore(QString folder, VoiceStoreOptions options = {});

    struct Content {
        std::map<QString, VoicePackage> voices; /**< The active build of each one */
        std::map<QString, QString> damaged;     /**< Voices that can't be used, and why */
        std::vector<VoicePackage> older;        /**< Good builds that aren't the active ones */
    };
    /** @brief Look what is there, without changing anything */
    Content read() const;

    QString folderOf(const QString &id, qint64 build) const;
    /** The folder of a build while it isn't complete */
    QString partFolder(const VoiceDescription &voice) const {
        return folderOf(voice.id, voice.build) + QStringLiteral(".part");
    }

    struct Watcher {
        std::function<bool()> stop = [] { return false; };
        std::function<void(qint64 done)> progress = [](qint64) {}; /**< In bytes */
    };
    /** @brief Make the folder for a new build, and look whether there is enough space
     * @param size Of all of its files, in bytes */
    MapProblem begin(const VoiceDescription &voice, qint64 size);
    /** @brief Read the manifest that was loaded into partFolder(), it has to say the same as the list */
    MapProblem readManifest(const OfferedVoice &offered, VoicePackage &package) const;
    /** @brief Look into the files in partFolder(), whose hashes were compared already, and make them the active build
     */
    MapProblem finish(const VoiceDescription &voice);
    /**
     * @brief Copy a voice from somewhere else, with all steps
     * @param found A voice of Piper gets a build that is higher than the one that is there.
     */
    MapProblem import(FoundVoice found, const Watcher &watcher);

    /** @brief Nobody finds this voice any more after that. clean() deletes the rest of it. */
    MapProblem remove(const QString &id);
    /**
     * @brief Delete old builds, removed voices and what is left of downloads
     *
     * @param in_use Folders of builds that a program has opened, or may need again. They stay for now.
     * @param wanted Like partFolder(), for downloads that go on later
     */
    void clean(const QStringList &in_use, const QStringList &wanted);

    /** @brief Look for voices of the user that could be copied
     * @param place See FoundVoice::place */
    static std::vector<FoundVoice> find(
        const QString &folder, const QString &place, const std::function<bool()> &stop = [] { return false; });

   private:
    const QString m_folder;
    const VoiceStoreOptions m_options;
    DiskFiles::FolderLock m_lock;
    bool m_is_open = false;

    void step(const char *name) const {
        if (m_options.at_step) m_options.at_step(name);
    }
    MapFailure open();
    MapProblem checkSpace(const QString &part, qint64 size) const;
    bool removeFiles(const QString &path) const;
    bool removeFolder(const QString &path) const;
};
