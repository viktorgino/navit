#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include <QByteArray>
#include <QByteArrayView>
#include <QFile>
#include <QString>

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

/**
 * @brief Reads a file from the disk itself, to find out whether it was really written well
 *
 * The system keeps in its memory what was just written, and gives that back otherwise: a broken card looks fine then.
 * Windows reads past its memory if a file is opened for that. Linux and Android are asked to forget the file, which has
 * to be on the disk already, see sync(). They do that unless somebody else uses it at the moment. On other systems it
 * is an ordinary file. The memory that is built into a drive can't be avoided anywhere.
 */
class MediumReader {
   public:
    MediumReader() = default;
    MediumReader(const MediumReader &) = delete;
    MediumReader &operator=(const MediumReader &) = delete;
    ~MediumReader() { close(); }

    bool open(const QString &name);
    void close();
    /** @return The next part, which exists until the next call. It is empty at the end, and nothing if there was an
     * error. */
    std::optional<QByteArrayView> next();
    /** @return All of a small file, nothing if it can't be read */
    static std::optional<QByteArray> readAll(const QString &name);

   private:
    struct Free {
        void operator()(char *block) const;
    };
    std::unique_ptr<char, Free> m_block;
#ifdef Q_OS_WIN
    std::intptr_t m_handle = -1;
#else
    QFile m_file;
#endif
};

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
