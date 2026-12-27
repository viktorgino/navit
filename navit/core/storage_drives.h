#pragma once

#include <functional>
#include <vector>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include "navit_core_export.h"

/** @brief A USB stick, a card or another disk that is there now. Not the one with the system. */
struct StorageDrive {
    QString folder; /**< Where its files begin, without a slash at the end unless it is only that */
    QString name;   /**< For the user, like "KINGSTON (E:)" */
    qint64 free = -1, size = -1;
    bool is_read_only = false;

    /** Whether it is still the same one, the free space changes all the time */
    bool isSame(const StorageDrive &other) const {
        return folder == other.folder && name == other.name && size == other.size;
    }
};

/** Tests have their own ones, they never look at the real drives */
using DriveFinder = std::function<std::vector<StorageDrive>()>;

/**
 * @brief Ask the system for the drives where the user can have maps
 *
 * Disks of the network and the ones that belong to the system are left out. This can take seconds, or even hang if a
 * disk is broken: only for a thread that may wait.
 *
 * If the variable NAVIT_DRIVES is set, these are the folders in it instead, separated like the ones in PATH.
 */
NAVIT_CORE_EXPORT std::vector<StorageDrive> find_drives();

/**
 * @brief The folders of the disks that a user can have plugged in, without asking any of the disks
 * @param mounts The content of `/proc/self/mounts`
 */
NAVIT_CORE_EXPORT QStringList mounted_drives(const QByteArray &mounts);

/** @brief Windows doesn't open a window with "There is no disk in the drive" for this thread, as long as this exists */
class NoDiskDialogs {
   public:
    NoDiskDialogs();
    ~NoDiskDialogs();
    NoDiskDialogs(const NoDiskDialogs &) = delete;
    NoDiskDialogs &operator=(const NoDiskDialogs &) = delete;

   private:
    unsigned long m_last = 0;
};
