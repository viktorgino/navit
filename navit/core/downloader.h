#pragma once

#include <chrono>
#include <functional>
#include <memory>

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QThread>
#include <QUrl>

#include "navit_core_export.h"

/** @brief A file on a server. What it has to be is known before, for example from the manifest of a map package. */
struct DownloadRequest {
    QUrl url; /**< Only `https` */
    qint64 size = 0;
    QByteArray sha256; /**< Hexadecimal */
    /** Where to write it, in a folder that exists. It only gets this name when all of it is there and has been checked,
     * until then there are `<file>.partial`, `<file>.partial.json` and sometimes `<file>.partial.json.new`. */
    QString file;
};

enum class DownloadState {
    Idle,        /**< Nothing to do, also after Downloader::cancel() */
    Checking,    /**< Reads what is there from an earlier time */
    Downloading, /**< Also while it connects to the server */
    Waiting,     /**< For the next try, DownloadStatus::failure says why */
    Paused,
    Failed, /**< DownloadStatus::failure says why. Downloader::resume() tries it again */
    Finished
};

enum class DownloadFailure {
    None,
    InvalidRequest, /**< No `https` address, or no usable hash */
    NoEncryption,   /**< Qt has no library for TLS here */
    NoConnection,   /**< No network, it broke off, or the server is silent. Only while it waits, it never gives up */
    ServerBusy,     /**< The server has a problem or too much to do */
    NotFound,
    Refused,        /**< The server doesn't want to, or its answer makes no sense */
    Untrusted,      /**< Wrong certificate. Also if the clock of the device is wrong */
    UnsafeRedirect, /**< To an address without encryption, or too many of them */
    /** Another size or hash. What was loaded of it is deleted. A part from before is kept if only the last answers had
     * another size. */
    WrongFile,
    NotContinued, /**< It broke off several times, and the server only sends the file from its beginning */
    DiskFull,
    WriteError /**< Also if the storage was removed */
};

struct DownloadStatus {
    DownloadState state = DownloadState::Idle;
    DownloadFailure failure = DownloadFailure::None;
    qint64 received =
        0; /**< Bytes, with the ones of earlier times. Smaller again if it has to start from the beginning */
    qint64 size = 0;
    double speed = 0;      /**< Bytes per second in the last time, 0 if it isn't known yet */
    int seconds_left = -1; /**< -1 if it isn't known */
    qint64 missing = -1;   /**< DownloadFailure::DiskFull: bytes that have to be freed, -1 if it isn't known */

    /** @return Why it waits or has failed, for the user. Empty if there is no reason */
    NAVIT_CORE_EXPORT QString text() const;

    bool operator==(const DownloadStatus &) const = default;
};
Q_DECLARE_METATYPE(DownloadStatus)

/** @brief The speed and the time that is left, without the jumps of a mobile network */
class NAVIT_CORE_EXPORT DownloadSpeed {
   public:
    void add(qint64 bytes, double seconds);
    /** @return Bytes per second, 0 for the first seconds */
    double speed() const;
    /** @return -1 if it isn't known */
    int secondsLeft(qint64 bytes) const;

   private:
    double m_bytes = 0; /**< Both count less the longer ago they are */
    double m_seconds = 0;
    double m_measured = 0;
};

/** @brief What only tests change */
struct DownloadOptions {
    /** The delay after a break. It is doubled each time until something arrives again, and has some randomness. */
    std::chrono::milliseconds first_delay{1000};
    std::chrono::milliseconds longest_delay{60000};
    /** A server that is busy can ask for a longer one */
    std::chrono::milliseconds longest_retry_after{std::chrono::minutes(30)};
    /** The connection counts as broken after that time without any data */
    std::chrono::milliseconds longest_silence{30000};
    /** After a power loss at most this much is loaded again */
    qint64 flush_size = 16 * 1024 * 1024;
    /**
     * The map and the guidance are more important. On Windows such a thread gets almost no time while other programs
     * need all of the processor.
     */
    QThread::Priority priority = QThread::LowPriority;
    /** `http` for a server on this computer, never for another one */
    bool allow_local_http = false;
    /** Called before each write, by the thread of the downloader. A slow disk for tests. */
    std::function<void()> before_write;
    /** Called before the data is flushed to the disk, which fails if it returns `false` */
    std::function<bool()> before_sync;
};

class DownloadWorker;

/**
 * @brief Loads a file over HTTPS and continues after interruptions, also after a restart or a power loss
 *
 * One file at a time: with several the same network would be shared, and an SD card is slower with two files. The next
 * one can be started as soon as the state is DownloadState::Finished.
 *
 * It has a thread of its own for the network, the disk and the hash. The functions return at once, and what has
 * happened comes with statusChanged(). They have to be called by the thread that the object belongs to, which needs an
 * event loop.
 *
 * An interrupted download is only continued if the server confirms that it still has the same file. The hash of the
 * whole file is compared before the file gets its name.
 *
 * Nothing in the requests tells who or where the user is, or which device it is.
 */
class NAVIT_CORE_EXPORT Downloader : public QObject {
    Q_OBJECT

   public:
    explicit Downloader(DownloadOptions options = {}, QObject *parent = nullptr);
    /**
     * In any state, what is there of the file is kept. While it loads, this waits until one block of 256 kB is written
     * and at most DownloadOptions::flush_size is flushed, which can be some seconds with a slow SD card. So a program
     * with a window should call pause() first and wait for DownloadState::Paused, or do this only at its end.
     */
    ~Downloader() override;

    /**
     * @brief Load a file, or continue with it if a part of it is there
     *
     * Nothing is loaded if the right file is there already. Another file that isn't finished is paused, but only the
     * last one can be resumed or cancelled.
     */
    void start(const DownloadRequest &request);
    /** Everything is kept, also for another run of the program */
    void pause();
    /** Go on after pause() or a failure. Doesn't wait any longer if it is waiting for the next try. */
    void resume();
    /** Deletes what is there of the file, the state is DownloadState::Idle then. Does nothing if it is finished. */
    void cancel();

    const DownloadStatus &status() const { return m_status; }

   signals:
    /** At most a few times per second */
    void statusChanged(const DownloadStatus &status);

   private:
    QThread m_thread;
    DownloadWorker *m_worker; /**< Belongs to the thread, which destroys it */
    /** Increased by start() and cancel(). The worker may have sent something about the last file before that. */
    int m_job = 0;
    DownloadStatus m_status;

    void setStatus(int job, const DownloadStatus &status);
};
