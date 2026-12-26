#pragma once

#include <cstdint>
#include <functional>

#include <QByteArray>
#include <QString>

class QFile;

/**
 * @brief What the downloads and the installed maps need of the disk, beyond the classes of Qt
 *
 * All of this waits for the disk, flushing can take seconds with an SD card.
 */
namespace DiskFiles {

/**
 * @brief Try something several times, on Windows for up to 3 seconds
 *
 * On Windows a file can't be changed while another program has it open, like a virus scanner that checks it. So this is
 * only for a thread that can wait.
 */
bool tryOften(const std::function<bool()> &function);

/** @return Whether there is no such file any more. A link is removed, not what it leads to. */
bool remove(const QString &name);

/** @brief Give a file or a folder another name on the same disk. Another file with this name is replaced, there is
 * always one of them. */
bool rename(const QString &from, const QString &to);

/** @brief Wait until everything of a file is on the disk. QFile::flush() only gives it to the system. */
bool sync(QFile &file);

/** @brief The same for the names in a folder. Windows does this itself. */
bool syncFolder(const QString &folder);

/** @brief Write a new file until it is on the disk. It can be there with a part of the content if this fails. */
bool write(const QString &name, const QByteArray &data);

/**
 * @brief Whether a name is a link of any kind: symbolic, or a junction of Windows
 *
 * What is behind it can be anything of the user, so nothing is deleted there.
 */
bool isLink(const QString &name);

/** @brief Whether it is a folder and not a link to one */
bool isRealFolder(const QString &name);

/** @brief A second name for a file on the same disk. Not every file system can do this. */
bool addName(const QString &file, const QString &name);

/**
 * @brief Makes sure that only one program changes something in a folder
 *
 * The system gives it back when the program ends, also if that crashes. On Windows there is a file `installed.lock` as
 * long as it is held.
 */
class FolderLock {
   public:
    FolderLock() = default;
    FolderLock(const FolderLock &) = delete;
    FolderLock &operator=(const FolderLock &) = delete;
    ~FolderLock() { release(); }

    enum class Result {
        Taken,
        Held, /**< Somebody else has it, also another object of this program */
        Failed
    };
    Result take(const QString &folder);
    void release();

   private:
    std::intptr_t m_handle = -1;
};

}  // namespace DiskFiles
